import {registerHooks} from 'node:module';
import {DatabaseSync} from 'node:sqlite';
import test from 'node:test';
import assert from 'node:assert/strict';
import {DAY,LIMITS,LOBBY,MONTH,RACE,ROOM_MAX,SHARE,WIDE,admit,current,monthOf,nextDay,nextMonth} from '../src/budget.js';
import {grid,addDriver} from '../src/grid.js';
import {Recent,makeCode,network,plausible,wider} from '../src/codes.js';
import {center} from '../src/track.js';

const stub='data:text/javascript,'+encodeURIComponent(
  'export class DurableObject {constructor(ctx,env) {this.ctx=ctx;this.env=env;}}');
const hooks=registerHooks({resolve(id,ctx,next){
  return id==='cloudflare:workers'?{shortCircuit:true,url:stub}:next(id,ctx);
}});
const {default:worker,Queue,Room}=await import('../src/index.js');
hooks.deregister();

const T=Date.UTC(2027,0,2,12);
test('a month of full days stays inside the plan with room for other projects',()=>{
  assert.ok(DAY.units*31<MONTH.units);
  // Worst case at the monthly stop: every room then open runs to its hard limit.
  // Staging may use 40,000. Other projects used about 30,000 in December 2026.
  assert.ok(MONTH.units+LIMITS.rooms*ROOM_MAX+40000+30000<1e6);
  // One network alone can never close the day for everyone else.
  assert.ok(SHARE.units+SHARE.open*ROOM_MAX+RACE.units<DAY.units);
  assert.ok(SHARE.gbs+SHARE.open*900*.128<DAY.gbs);
  assert.ok(DAY.gbs*31<=MONTH.gbs && MONTH.gbs+LIMITS.rooms*900*.128<400000);
  assert.equal(monthOf(T),Date.UTC(2026,11,4));
  assert.equal(nextMonth(T),Date.UTC(2027,0,4));
  assert.equal(monthOf(Date.UTC(2027,0,4)),Date.UTC(2027,0,4));
  assert.equal(nextMonth(Date.UTC(2026,11,20)),Date.UTC(2027,0,4));
});
test('a spent day says when it returns, a rush only says busy',()=>{
  const none={rooms:0,units:0,gbs:0},b=current(undefined,T);
  assert.equal(admit(b,none,T),undefined);
  b.day.units=b.month.units=DAY.units-RACE.units;
  assert.equal(admit(b,none,T),undefined);
  assert.deepEqual(admit(b,{rooms:1,units:60,gbs:16},T),{full:true});      // held by open rooms only
  b.day.units++;
  assert.deepEqual(admit(b,none,T),{opensAt:nextDay(T)});
  const next=T+86400000,tomorrow=current(b,next);
  assert.equal(admit(tomorrow,none,next),undefined);
  assert.equal(tomorrow.month.units,DAY.units-RACE.units);
  tomorrow.month.units=MONTH.units;
  assert.deepEqual(admit(tomorrow,none,next),{opensAt:nextMonth(next)});
  assert.equal(current(tomorrow,Date.UTC(2027,0,4)).month.units,0);
  const idle=current(undefined,T);idle.day.gbs=DAY.gbs;
  assert.deepEqual(admit(idle,none,T),{opensAt:nextDay(T)});               // waiting uses time, not messages
  assert.deepEqual(admit(current(undefined,T),{rooms:LIMITS.rooms,units:0,gbs:0},T),{full:true});
  assert.deepEqual(admit(current(undefined,T),none,T,0),{opensAt:nextDay(T)}); // DAY_UNITS "0" really stops
  // Staging's smaller share covers time and rooms too.
  const stage=current(undefined,T);stage.day.gbs=DAY.gbs*.25;
  assert.deepEqual(admit(stage,none,T,6000,40000),{opensAt:nextDay(T)});
  assert.deepEqual(admit(current(undefined,T),{rooms:13,units:0,gbs:0},T,6000,40000),{full:true});
});

function broker(env={}){
  const db=new DatabaseSync(':memory:'),kv=new Map();
  const ctx={storage:{sql:{exec(q,...a){const r=db.prepare(q).all(...a);r.toArray=()=>[...r];return r;}},
    kv:{get:k=>structuredClone(kv.get(k)),put:(k,v)=>kv.set(k,structuredClone(v)),delete:k=>kv.delete(k)},
    getAlarm:async()=>null,setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil(){}};
  const queue=new Queue(ctx,env);
  return {queue,kv,db,day:()=>kv.get('spend').day.units,month:()=>kv.get('spend').month.units,
    book:(mode='create',code=null,from='10.0.0.1',wide='')=>queue.book(mode,code,mode==='quick'?'auto:apac':'auto','global',false,true,[],from,wide)};
}
test('the broker counts measured use once and only refuses new rooms',async()=>{
  const {queue,kv,db,day,month,book}=broker();
  const t=await book();
  assert.equal(queue.pending().units,LOBBY.units);
  await queue.report(t.id,10,3,true,false);          // the grid locks
  assert.equal(queue.pending().units,RACE.units-10);
  await queue.report(t.id,300,5,true,false);
  await queue.report(t.id,300,5,true,false);         // repeated total
  assert.equal(day(),300);
  assert.equal(month(),304);                          // plus one booking and three reports
  await queue.report(t.id,NaN,NaN,true,false);
  await queue.report(t.id,520,20,true,true);
  assert.equal(queue.pending().units,0);
  await queue.report(t.id,9999,20,true,false);       // a delayed earlier report
  assert.equal(day(),520);
  await queue.report(t.id,530,20,true,true);         // late traffic after closing
  await queue.report(t.id,530,20,true,true);
  assert.equal(day(),530);
  const open=await book('quick',null,'10.0.0.2');
  const b=kv.get('spend');b.day.units=DAY.units;kv.set('spend',b);
  assert.ok((await book()).opensAt>Date.now());
  assert.equal((await book('join',t.code)).id,t.id);
  assert.equal((await book('resume',t.code)).id,t.id);
  assert.equal((await book('quick')).id,open.id);
  db.close();
});
test('invented codes never use up the day, and stop entirely only with no room open',async()=>{
  const {queue,kv,db,day,month,book}=broker();
  const t=await book();
  for(let i=0;i<500;i++)assert.equal(await book('join',String(i).padStart(8,'0'),'10.1.0.'+(i%5)),null);
  assert.equal(day(),0);
  assert.equal(month(),501);
  const b=kv.get('spend');b.month.units=MONTH.hard+1;kv.set('spend',b);
  assert.equal((await book('resume',t.code)).id,t.id); // a room is open
  await queue.report(t.id,5,1,false,true);
  assert.ok((await book('resume',t.code)).shut>Date.now());
  db.close();
});
test('one network cannot hold every room, and abandoned bookings free themselves',async()=>{
  const {queue,db,day,book}=broker();
  for(let i=0;i<SHARE.open;i++)assert.ok((await book()).id);
  assert.deepEqual(await book(),{many:'open'});
  assert.ok((await book('create',null,'10.0.0.9')).id);
  // Booked, but the player cancelled before the room was ever reached.
  db.exec('UPDATE races SET created=created-'+(LIMITS.lobbyMs+1000));
  assert.equal(queue.pending().rooms,0);
  assert.ok((await book()).id);
  db.exec('UPDATE races SET created=0');
  await queue.alarm();
  assert.equal(day(),0);
  db.exec('UPDATE shares SET rooms='+SHARE.rooms);
  assert.deepEqual(await book(),{many:'rooms',wide:false});
  // Joining and leaving over and over is limited too, and resumes separately.
  const host=await book('create',null,'10.0.0.11');
  assert.equal((await book('join',host.code,'10.0.0.12')).id,host.id);
  db.exec('UPDATE shares SET entries='+SHARE.entries);
  assert.deepEqual(await book('join',host.code,'10.0.0.12'),{many:'day',wide:false});
  assert.equal((await book('resume',host.code,'10.0.0.12')).id,host.id);
  db.exec('UPDATE shares SET resumes='+SHARE.resumes);
  assert.deepEqual(await book('resume',host.code,'10.0.0.12'),{many:'day',wide:false});
  assert.equal((await book('resume',host.code,'10.0.0.13')).id,host.id);
  // A race that vanished without closing is charged its full estimate.
  const t=await book('create',null,'10.0.0.10');
  await queue.report(t.id,20,2,true,false);
  db.exec('UPDATE races SET created=0');
  await queue.alarm();
  assert.equal(day(),RACE.units);
  db.close();
});
test('a network that used its share opens no more rooms, and everyone else still can',async()=>{
  const {queue,kv,db,book}=broker();
  const t=await book();
  await queue.report(t.id,SHARE.units,5,true,true);
  assert.deepEqual(await book(),{many:'rooms',wide:false});
  const other=await book('quick',null,'10.0.0.2');
  assert.ok(other.id);
  assert.equal((await book('quick')).id,other.id);  // it may still join a stranger's
  kv.delete('spend'); // look at the shares alone
  // Hopping between the /64s of one /48 shares a looser limit.
  for(let i=0;i<WIDE;i++){
    const r=await book('create',null,'2001:db8:1:'+i,'2001:db8:1::');
    await queue.report(r.id,SHARE.units,5,true,true);
  }
  assert.deepEqual(await book('create',null,'2001:db8:1:99','2001:db8:1::'),{many:'rooms',wide:true});
  assert.ok((await book('create',null,'2001:db8:2:1','2001:db8:2::')).id);
  db.close();
});
test('an IPv6 home counts as one visitor',()=>{
  assert.equal(wider('2001:db8:1:2'),'2001:db8:1::');
  assert.equal(wider('203.0.113.7'),'');
  assert.equal(network('203.0.113.7'),'203.0.113.7');
  const a=network('2001:db8:1:2:aaaa::1');
  assert.equal(a,'2001:db8:1:2');
  assert.equal(network('2001:0DB8:0001:0002:ffff:1:2:3'),a);
  assert.notEqual(network('2001:db8:1:3::1'),a);
  assert.equal(network('2001:db8::1'),'2001:db8:0:0');
  assert.equal(network('::1'),'0:0:0:0');
});
test('a room reports what its race used when it locks and when it closes',()=>{
  const reports=[],kv=new Map();
  const room=new Room({storage:{kv:{get:k=>kv.get(k),put(){},delete(){}},setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil(){}},
    {QUEUE:{getByName:()=>({listing:async()=>{},report:async(...a)=>{reports.push(a);}})}});
  const r=room.r=Object.assign(grid('12345678','auto',Date.now(),false),{ticket:'room',opened:Date.now()-100000,messages:20,calls:4});
  addDriver(r,'a','t',Date.now());addDriver(r,'b','u',Date.now());
  r.lockAt=1;room.sync(Date.now());
  assert.equal(r.phase,'loading');
  Object.assign(r,{messages:9840,calls:30});
  room.dispose('timeout');
  assert.deepEqual(reports.map(a=>[a[0],a[1],a[3],a[4]]),[['room',5,true,false],['room',524,true,true]]);
  assert.ok(Math.abs(reports[1][2]-12.8)<.1);
});

// The platform's upgrade response cannot be built in Node, so record it.
function game(env,path,headers={}){
  const sent=[];
  const pair={0:{},1:{accept(){},send:d=>sent.push(JSON.parse(d)),close:(c,r)=>sent.push([c,r])}};
  const realPair=globalThis.WebSocketPair,realResponse=globalThis.Response;
  globalThis.WebSocketPair=function(){return pair;};
  globalThis.Response=class extends realResponse{constructor(b,o={}){super(b,{...o,status:o.status===101?200:o.status});this.upgraded=o.status===101;}};
  const req=new Request('https://play.example'+path,{headers:{Upgrade:'websocket','Sec-WebSocket-Protocol':'nitrorift.v2',...headers}});
  return worker.fetch(req,env).then(r=>({status:r.upgraded?101:r.status,sent}))
    .finally(()=>{globalThis.WebSocketPair=realPair;globalThis.Response=realResponse;});
}
const live=o=>({STAGING:'0',CODE_KEY:'k'.repeat(32),ONLINE:'1',MIN_CLIENT:'1',LIMITER:{limit:async()=>({success:true})},...o});
// Runs first: a daily limit reported below stays remembered by this instance.
test('a network at its limit is refused without asking the broker again',async()=>{
  let calls=0;
  const env=live({QUEUE:{getByName:()=>({book:async()=>{calls++;return {many:'rooms'};}})}});
  for(let i=0;i<24;i++)assert.equal((await game(env,'/v2/create',{'CF-Connecting-IP':'198.51.100.20'})).sent[0].reason,'daily_limit');
  for(let i=0;i<24;i++)assert.equal((await game(env,'/v2/quick',{'CF-Connecting-IP':'198.51.100.20'})).sent[0].reason,'rate_limit');
  assert.equal(calls,2);
  await game(env,'/v2/create',{'CF-Connecting-IP':'198.51.100.21'});
  assert.equal(calls,3);
});
test('the live service states why it refuses, and never opens v1 or test features',async()=>{
  const why=async(env,path,h)=>(await game(env,path,h)).sent[0]?.reason;
  assert.equal(await why(live({ONLINE:'0'}),'/v2/quick'),'closed');
  assert.equal(await why(live({CODE_KEY:undefined}),'/v2/quick'),'closed');
  assert.equal(await why(live({MIN_CLIENT:'2'}),'/v2/quick',{'X-Nitro-Client':'1'}),'update');
  assert.equal(await why(live({LIMITER:{limit:async()=>({success:false})}}),'/v2/create'),'rate_limit');
  const queue=ticket=>({QUEUE:{getByName:()=>({book:async()=>ticket})}});
  assert.equal(await why(live(queue(null)),'/v2/join',{'X-Nitro-Room':'12345678'}),'room_unavailable');
  assert.equal(await why(live(queue({full:true})),'/v2/quick'),'busy');
  assert.equal(await why(live(queue({many:'open'})),'/v2/create'),'rate_limit');
  // Pausing cannot be skipped by leaving out the protocol name.
  const bare=new Request('https://play.example/v2/create',{headers:{Upgrade:'websocket'}});
  assert.equal((await worker.fetch(bare,live({ONLINE:'0'}))).status,400);
  // Staging's test aids do nothing here.
  let who;
  const seen={QUEUE:{getByName:()=>({spend:()=>assert.fail('public'),book:async(...a)=>{who=a[7];return null;}})}};
  assert.equal((await worker.fetch(new Request('https://play.example/spend'),live(seen))).status,404);
  const nets=[];
  for(const h of [{},{'X-Nitro-Test-Net':'a'}])for(const STAGING of ['0','1']){
    await game(live({...seen,STAGING}),'/v2/create',{'CF-Connecting-IP':'198.51.100.70',...h});nets.push(who);
  }
  assert.equal(nets[2],nets[0]);
  assert.notEqual(nets[3],nets[1]);
  // And on staging neither gets around the rate limit of the real address.
  const keys=[],LIMITER={limit:async({key})=>{keys.push(key);return {success:false};}};
  const stage=live({...seen,STAGING:'1',LIMITER}),from={'CF-Connecting-IP':'198.51.100.71'};
  assert.equal((await worker.fetch(new Request('https://play.example/spend',{headers:from}),stage)).status,429);
  assert.equal(await why(stage,'/v2/create',{...from,'X-Nitro-Test-Net':'b'}),'rate_limit');
  assert.deepEqual(keys,['198.51.100.71','198.51.100.71']);
  // Resume and v1 keep plain statuses.
  assert.equal((await game(live({...queue(null),ONLINE:'0'}),'/v2/resume',{'X-Nitro-Room':'12345678'})).status,404);
  assert.equal((await game(live(),'/v1/quick',{'Sec-WebSocket-Protocol':'nitrorift.v1'})).status,404);
  assert.equal((await game(live(),'/v2/create?probe=geo')).status,400);
  const full=await game(live(queue({opensAt:Date.now()+3600000})),'/v2/create',{'CF-Connecting-IP':'198.51.100.40'});
  assert.equal(full.status,101);
  assert.equal(full.sent[0].reason,'daily_limit');
  assert.ok(full.sent[0].retryIn>3500&&full.sent[0].retryIn<=3600);
  assert.deepEqual(full.sent[1],[4000,'daily_limit']);
});
test('the edge refuses invented codes for free and never blocks a real seat',async()=>{
  const CODE_KEY='k'.repeat(32);
  const good=await makeCode(CODE_KEY);
  assert.match(good,/^\d{8}$/);
  assert.ok(await plausible(CODE_KEY,good));
  let pass=0;
  for(let i=0;i<5000;i++)pass+=await plausible(CODE_KEY,String(i*19997%100000000).padStart(8,'0'));
  assert.ok(pass<25,String(pass));
  let calls=0,ticket=null;
  const env=live({CODE_KEY,QUEUE:{getByName:()=>({book:async()=>{calls++;return ticket;}})},
    ROOMS:{getByName:()=>({fetch:async()=>new Response(null,{status:409})})}});
  const at=(code,ip='198.51.100.7')=>({'X-Nitro-Room':code,'CF-Connecting-IP':ip});
  const bad=String((Number(good)+1)%100000000).padStart(8,'0');
  for(let i=0;i<30;i++)await game(env,'/v2/resume',at(bad));
  assert.equal((await game(env,'/v2/join',at(bad))).sent[0].reason,'room_unavailable');
  assert.equal(calls,0);
  // One player retrying a dead room costs one call, and blocks nobody else.
  const dead=await makeCode(CODE_KEY);
  for(let i=0;i<20;i++)assert.equal((await game(env,'/v2/resume',at(dead))).status,404);
  assert.equal((await game(env,'/v2/resume',at(dead,'198.51.100.8'))).status,404); // nor does anyone else ask
  assert.equal(calls,1);
  ticket={id:'r',code:good,region:'auto',created:Date.now()};
  assert.equal((await game(env,'/v2/resume',at(good))).status,409); // reached its room
  assert.equal(calls,2);
});
test('a driver who outlasts a long stall is placed at once and can still finish',t=>{
  t.mock.timers.enable({apis:['Date'],now:1e12});
  const LAP=5650;
  for(const [stall,finish] of [[3,false],[8,false],[12,false],[18,false],[12,true]]){
    const room=new Room({storage:{kv:{get(){},put(){},delete(){}},setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil(){}},{});
    const r=room.r=grid('12345678','auto',Date.now(),false);
    addDriver(r,'a','t',Date.now());addDriver(r,'b','u',Date.now());
    const go=Date.now();Object.assign(r,{phase:'racing',startAt:go,lockAt:0,deadline:go+600000});
    let a={slot:0,id:'a',allow:10,seen:go},seq=0,why;
    const ws={readyState:1,deserializeAttachment:()=>structuredClone(a),serializeAttachment:v=>{a=structuredClone(v);},send(){},close(c,x){why=x;this.readyState=3;}};
    const line=80000; // ms for the lap at about 70 m/s
    const frame=at=>{const p=Math.min(1,(at-go)/line),[x,y,z]=p===1?[0,0,250]:center(p);
      return JSON.stringify({type:'pose',seq:++seq,at,vx:7000,vy:0,vz:0,x,y,z,pitch:0,yaw:0,roll:0,progress:p});};
    const before=finish?line-stall*1000:40000;
    for(let at=100;at<=before;at+=100){t.mock.timers.tick(100);room.webSocketMessage(ws,frame(Date.now()));}
    const last=r.players[0].sample.seq,backlog=[];
    for(let i=0;i<stall*10;i++){t.mock.timers.tick(100);backlog.push(frame(Date.now()));if(i%5===0)backlog.push('{"type":"ping","id":1}');}
    for(const f of backlog)room.webSocketMessage(ws,f);
    assert.equal(why,undefined,stall+' s');
    if(finish){assert.ok(r.times[0]>=line&&r.times[0]<=line,String(r.times[0]));continue;}
    for(let i=0;i<3;i++){t.mock.timers.tick(100);room.webSocketMessage(ws,frame(Date.now()));}
    assert.equal(r.players[0].sample.seq,seq,'the current position is accepted after '+stall+' s');
    assert.ok(r.players[0].sample.seq>last);
  }
});
test('short memories expire and stay bounded',()=>{
  const m=new Recent(3);
  m.set('a',true,100);
  assert.equal(m.get('a',99),true);
  assert.equal(m.get('a',100),undefined);
  for(const k of 'bcde')m.set(k,true,100);
  assert.equal(m.get('e',1),true);
  assert.equal(m.get('b',1),undefined);
});
function flooded(){
  const kv=new Map(),log=[],sockets=[];
  const ctx={abort(){log.push('abort');},waitUntil(p){ctx.last=p;},getWebSockets:()=>sockets,
    storage:{sync:async()=>{log.push('sync');},setAlarm:async at=>{ctx.alarm=at;},
      kv:{get:k=>structuredClone(kv.get(k)),put:(k,v)=>kv.set(k,structuredClone(v)),delete:k=>kv.delete(k)}}};
  const env={QUEUE:{getByName:()=>({report:async(...a)=>{log.push(a);},listing:async()=>{}})}};
  const room=new Room(ctx,env);
  const r=room.r=Object.assign(grid('12345678','auto',Date.now(),false),{ticket:'t',opened:Date.now(),messages:0,calls:2});
  addDriver(r,'a','t',Date.now());addDriver(r,'b','u',Date.now());
  const socket=(a,readyState=1)=>{const ws={readyState,deserializeAttachment:()=>structuredClone(a),serializeAttachment:v=>{a=v;},send(){},
    close(c,why){ws.why=why;ws.readyState=2;}};sockets.push(ws);return ws;};
  return {ctx,env,kv,log,room,r,socket,sockets};
}
test('a closed socket cannot end a live race, and its network is cut off',async t=>{
  t.mock.timers.enable({apis:['Date'],now:1e12});
  const {ctx,env,kv,log,room,r,socket}=flooded(),go=Date.now();
  Object.assign(r,{phase:'racing',startAt:go,lockAt:0,deadline:go+600000,settled:true});
  const host=socket({slot:0,id:'a',allow:10,seen:go,net:'home'});
  socket({slot:1,id:'b',allow:10,seen:go,net:'else'});
  // A driver already away keeps the time left, and stray frames bar only their sender.
  r.players[1].connection=null;r.players[1].absentUntil=go+5000;
  const stray=socket({slot:1,id:'old',net:'else'},2);
  const bad=socket({slot:null,id:'x',allow:10,seen:go,net:'flood'},2);
  for(let i=1;i<LIMITS.lateFrames;i++)room.webSocketMessage(bad,'{}');
  for(let i=0;i<20;i++)room.webSocketMessage(stray,'{}');
  assert.equal(host.readyState,1);
  assert.equal(log.length,0);
  for(let i=0;i<70000;i++)room.webSocketMessage(bad,'{}');
  await ctx.last;
  assert.equal(log.at(-1),'abort');
  assert.ok(log.indexOf('sync')<log.indexOf('abort'));
  assert.equal(log.filter(l=>l==='abort').length,1);
  assert.equal(log[0][1],LIMITS.lateFrames/20+1+2);      // charged
  assert.equal(host.why,undefined);                     // nobody was told the race is over
  // The same race continues in the restarted object, without that network.
  const next=new Room({...ctx,getWebSockets:()=>[]},env);
  assert.equal(next.r.phase,'racing');
  assert.deepEqual(next.r.times,[0,0]);
  assert.deepEqual(next.r.players.map(p=>[p.connection,p.absentUntil-Date.now()]),[[null,30000],[null,5000]]);
  assert.deepEqual(next.r.banned,['flood']);
  const visit=net=>next.fetch(new Request('https://room.internal/',{headers:{mode:'resume',version:'2',net}}));
  assert.equal((await visit('flood')).status,409);
  await assert.rejects(()=>Promise.resolve().then(()=>visit('home')),/WebSocketPair/); // got past every check
  assert.equal(kv.get('closed'),undefined);
});
test('a room flooded again and again closes, which bounds its cost',()=>{
  const {room,r,socket}=flooded();
  for(let n=0;n<LIMITS.lateTotal/LIMITS.lateFrames;n++){
    assert.ok(room.r);
    const bad=socket({slot:null,id:'x',net:'f'+n},2);
    for(let i=0;i<LIMITS.lateFrames;i++)room.webSocketMessage(bad,'{}');
    room.resetting=false; // as after the restart
  }
  assert.equal(room.r,null);
  assert.equal(r.late,LIMITS.lateTotal);
});
test('a finished room hangs up on anyone still attached and charges what they sent',async t=>{
  t.mock.timers.enable({apis:['Date'],now:1e12});
  const {ctx,env,kv,log,room,socket,sockets}=flooded();
  const bad=socket({slot:0,id:'a'});
  room.dispose('cancelled');
  const final=log.at(-1);
  assert.equal(ctx.alarm,Date.now()+5000);
  for(let i=0;i<190;i++)room.webSocketMessage(bad,'{}');   // a burst below the fast limit
  assert.ok(!log.includes('abort'));
  t.mock.timers.tick(5000);
  room.alarm();await ctx.last;
  assert.equal(log.at(-1),'abort');
  const charged=log.filter(Array.isArray).at(-1);
  assert.deepEqual([charged[1],charged[4]],[final[1]+10,true]);
  // A retried alarm keeps the tombstone until its time.
  const next=new Room({...ctx,getWebSockets:()=>[]},env);
  next.alarm();
  assert.ok(kv.get('closed'));
  assert.equal(ctx.alarm,1e12+125000);
  t.mock.timers.tick(120000);next.alarm();
  assert.equal(kv.get('closed'),undefined);
  // A steady flood is cut off without waiting, once ordinary games are gone.
  const again=flooded();again.room.dispose('cancelled');const ws=again.socket({slot:0},2);
  for(let i=0;i<1000;i++)again.room.webSocketMessage(ws,'{}');
  assert.ok(!again.log.includes('abort'));
  t.mock.timers.tick(2001);
  again.room.webSocketMessage(ws,'{}');await again.ctx.last;
  assert.equal(again.log.at(-1),'abort');
});
test('a winner who only pings while waiting stays connected and keeps a clock',t=>{
  t.mock.timers.enable({apis:['Date'],now:1e12});
  const {room,r,socket}=flooded(),go=Date.now();
  Object.assign(r,{phase:'racing',startAt:go-60000,lockAt:0,deadline:go+600000,settled:true,times:[59000,0]});
  const winner=socket({slot:0,id:'a',allow:10,seen:go}),heard=[];winner.send=d=>heard.push(JSON.parse(d));
  const other=socket({slot:1,id:'b',allow:10,seen:go});
  for(let s=1;s<=28;s++){
    t.mock.timers.tick(1000);
    if(s%4===0)room.webSocketMessage(winner,JSON.stringify({type:'ping',id:s}));
    room.webSocketMessage(other,'{"type":"ping","id":1}');
    room.alarm();
  }
  assert.equal(winner.readyState,1);
  assert.deepEqual(heard.filter(m=>m.type==='pong').map(m=>m.id),[4,8,12,16,20,24,28]);
});
test('asking to join a Quick Match room by code never blocks its drivers from returning',async()=>{
  const CODE_KEY='k'.repeat(32),code=await makeCode(CODE_KEY);
  const env=live({QUEUE:{getByName:()=>({book:async mode=>mode==='join'?null:{id:'r',code,region:'auto',created:Date.now()}})},
    ROOMS:{getByName:()=>({fetch:async()=>new Response(null,{status:418})})}});
  const h={'X-Nitro-Room':code,'CF-Connecting-IP':'198.51.100.60'};
  assert.equal((await game(env,'/v2/join',h)).sent[0].reason,'room_unavailable');
  assert.equal((await game(env,'/v2/resume',{...h,'CF-Connecting-IP':'198.51.100.61'})).status,418); // reached the room
});

import {registerHooks} from 'node:module';
import {DatabaseSync} from 'node:sqlite';
import test from 'node:test';
import assert from 'node:assert/strict';
import {DAY,LIMITS,LOBBY,MONTH,RACE,admit,current,monthOf,nextDay,nextMonth} from '../src/budget.js';
import {grid,addDriver} from '../src/grid.js';

const stub='data:text/javascript,'+encodeURIComponent(
  'export class DurableObject {constructor(ctx,env) {this.ctx=ctx;this.env=env;}}');
const hooks=registerHooks({resolve(id,ctx,next){
  return id==='cloudflare:workers'?{shortCircuit:true,url:stub}:next(id,ctx);
}});
const {default:worker,Queue,Room,network}=await import('../src/index.js');
hooks.deregister();

const T=Date.UTC(2027,0,2,12);
test('a month of full days stays inside the plan with room for other projects',()=>{
  assert.ok(DAY.units*31<MONTH.units);
  // Worst case at the monthly stop: every room then open runs to its hard limit.
  assert.ok(MONTH.units+LIMITS.rooms*LIMITS.roomUnits<1e6);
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
});

function broker(env={}){
  const db=new DatabaseSync(':memory:'),kv=new Map();
  const ctx={storage:{sql:{exec(q,...a){const r=db.prepare(q).all(...a);r.toArray=()=>[...r];return r;}},
    kv:{get:k=>structuredClone(kv.get(k)),put:(k,v)=>kv.set(k,structuredClone(v)),delete:k=>kv.delete(k)},
    getAlarm:async()=>null,setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil(){}};
  const queue=new Queue(ctx,env);
  return {queue,kv,db,day:()=>kv.get('spend').day.units,month:()=>kv.get('spend').month.units,
    book:(mode='create',code=null,from='10.0.0.1')=>queue.book(mode,code,mode==='quick'?'auto:apac':'auto','global',false,true,[],from)};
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
  await queue.report(t.id,9999,20,true,true);        // after the final report
  assert.equal(day(),520);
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
  for(let i=0;i<500;i++)assert.equal(await book('join',String(i).padStart(8,'0')),null);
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
  for(let i=0;i<LIMITS.perSource;i++)assert.ok((await book()).id);
  assert.deepEqual(await book(),{many:true});
  assert.ok((await book('create',null,'10.0.0.9')).id);
  // Booked, but the player cancelled before the room was ever reached.
  db.exec('UPDATE rooms SET created=created-'+(LIMITS.lobbyMs+1000));
  assert.equal(queue.pending().rooms,0);
  assert.ok((await book()).id);
  db.exec('UPDATE rooms SET created=0');
  await queue.alarm();
  assert.equal(day(),0);
  db.exec('UPDATE sources SET n='+LIMITS.perSourceDay);
  assert.deepEqual(await book(),{many:true});
  // A race that vanished without closing is charged its full estimate.
  const t=await book('create',null,'10.0.0.10');
  await queue.report(t.id,20,2,true,false);
  db.exec('UPDATE rooms SET created=0');
  await queue.alarm();
  assert.equal(day(),RACE.units);
  db.close();
});
test('an IPv6 home counts as one visitor',()=>{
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
  assert.deepEqual(reports.map(a=>[a[0],a[1],a[3],a[4]]),[['room',5,true,false],['room',523,true,true]]);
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
const live=o=>({STAGING:'0',ONLINE:'1',MIN_CLIENT:'1',LIMITER:{limit:async()=>({success:true})},...o});
test('the live service states why it refuses, and never opens v1 or test features',async()=>{
  const why=async(env,path,h)=>(await game(env,path,h)).sent[0]?.reason;
  assert.equal(await why(live({ONLINE:'0'}),'/v2/quick'),'closed');
  assert.equal(await why(live({MIN_CLIENT:'2'}),'/v2/quick',{'X-Nitro-Client':'1'}),'update');
  assert.equal(await why(live({LIMITER:{limit:async()=>({success:false})}}),'/v2/create'),'rate_limit');
  const queue=ticket=>({QUEUE:{getByName:()=>({book:async()=>ticket})}});
  assert.equal(await why(live(queue(null)),'/v2/join',{'X-Nitro-Room':'12345678'}),'room_unavailable');
  assert.equal(await why(live(queue({full:true})),'/v2/quick'),'busy');
  assert.equal(await why(live(queue({many:true})),'/v2/create'),'rate_limit');
  // Pausing cannot be skipped by leaving out the protocol name.
  const bare=new Request('https://play.example/v2/create',{headers:{Upgrade:'websocket'}});
  assert.equal((await worker.fetch(bare,live({ONLINE:'0'}))).status,400);
  // Resume and v1 keep plain statuses.
  assert.equal((await game(live({...queue(null),ONLINE:'0'}),'/v2/resume',{'X-Nitro-Room':'12345678'})).status,404);
  assert.equal((await game(live(),'/v1/quick',{'Sec-WebSocket-Protocol':'nitrorift.v1'})).status,404);
  assert.equal((await game(live(),'/v2/create?probe=geo')).status,400);
  const full=await game(live(queue({opensAt:Date.now()+3600000})),'/v2/create');
  assert.equal(full.status,101);
  assert.equal(full.sent[0].reason,'daily_limit');
  assert.ok(full.sent[0].retryIn>3500&&full.sent[0].retryIn<=3600);
  assert.deepEqual(full.sent[1],[4000,'daily_limit']);
});
test('repeated wrong codes stop reaching the broker',async()=>{
  let calls=0;
  const env=live({QUEUE:{getByName:()=>({book:async()=>{calls++;return null;}})}});
  const from={'X-Nitro-Room':'00000001','CF-Connecting-IP':'198.51.100.7'};
  for(let i=0;i<30;i++)assert.equal((await game(env,'/v2/join',from)).sent[0].reason,'room_unavailable');
  assert.equal(calls,10);
  await game(env,'/v2/join',{...from,'CF-Connecting-IP':'198.51.100.8'});
  assert.equal(calls,11);
});

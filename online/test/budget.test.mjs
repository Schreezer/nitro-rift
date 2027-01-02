import {registerHooks} from 'node:module';
import {DatabaseSync} from 'node:sqlite';
import test from 'node:test';
import assert from 'node:assert/strict';
import {DAY,MONTH,ROOM,current,monthOf,nextDay,nextMonth,opensAt,spend} from '../src/budget.js';
import {grid,addDriver} from '../src/grid.js';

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
  assert.ok(MONTH.units+50*ROOM.hard<1e6);
  assert.ok(DAY.gbs*31<=MONTH.gbs && MONTH.gbs+50*900*.128<400000);
  assert.equal(monthOf(T),Date.UTC(2026,11,4));
  assert.equal(nextMonth(T),Date.UTC(2027,0,4));
  assert.equal(monthOf(Date.UTC(2027,0,4)),Date.UTC(2027,0,4));
  assert.equal(nextMonth(Date.UTC(2026,11,20)),Date.UTC(2027,0,4));
});
test('new rooms stop before the allowance, then reopen by themselves',()=>{
  const none={units:0,gbs:0},b=current(undefined,T);
  assert.equal(opensAt(b,none,T),0);
  spend(b,DAY.units-ROOM.reserve,0);
  assert.equal(opensAt(b,none,T),0);
  assert.equal(opensAt(b,{units:1,gbs:0},T),nextDay(T)); // rooms already open count
  const tomorrow=current(b,T+86400000);
  assert.equal(opensAt(tomorrow,none,T+86400000),0);
  assert.equal(tomorrow.month.units,DAY.units-ROOM.reserve);
  tomorrow.month.units=MONTH.units;
  assert.equal(opensAt(tomorrow,none,T+86400000),nextMonth(T+86400000));
  assert.equal(current(tomorrow,Date.UTC(2027,0,4)).month.units,0);
  const idle=current(undefined,T);
  spend(idle,0,DAY.gbs);
  assert.equal(opensAt(idle,none,T),nextDay(T)); // lone drivers waiting use time, not messages
});

function broker(){
  const db=new DatabaseSync(':memory:'),kv=new Map();
  const ctx={storage:{sql:{exec(q,...a){const r=db.prepare(q).all(...a);r.toArray=()=>[...r];return r;}},
    kv:{get:k=>structuredClone(kv.get(k)),put:(k,v)=>kv.set(k,structuredClone(v)),delete:k=>kv.delete(k)},
    getAlarm:async()=>null,setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil(){}};
  return {queue:new Queue(ctx,{}),kv,db};
}
test('the broker counts measured use once and only refuses new rooms',async()=>{
  const {queue,kv,db}=broker(),book=(mode='create',code)=>queue.book(mode,code,'auto','global',false,true);
  const t=await book();
  assert.equal(queue.pending().units,ROOM.reserve);
  const units=()=>kv.get('spend').day.units;
  let was=units();
  await queue.report(t.id,300,5,false);
  await queue.report(t.id,300,5,false);            // repeated total
  assert.equal(units()-was,302);                    // 300 measured + two report calls
  assert.equal(queue.pending().units,ROOM.reserve-300);
  await queue.report(t.id,520,20,true);
  assert.equal(queue.pending().units,0);
  was=units();
  await queue.report(t.id,9999,20,true);           // after the final report
  assert.equal(units()-was,1);
  const open=await queue.book('quick',null,'auto:apac','global',false,true);
  const b=kv.get('spend');b.day.units=DAY.units;kv.set('spend',b);
  assert.ok((await book()).opensAt>Date.now());
  assert.equal((await book('join',t.code)).id,t.id);
  assert.equal((await book('resume',t.code)).id,t.id);
  assert.equal((await queue.book('quick',null,'auto:apac','global',false,true)).id,open.id);
  // A room that vanished without reporting is charged its full estimate.
  db.exec('UPDATE usage SET created=0');
  was=units();
  await queue.alarm();
  assert.equal(units()-was,ROOM.reserve);
  assert.equal(queue.pending().rooms,0);
  db.close();
});
test('a room reports what its race used when it closes',()=>{
  const reports=[],kv=new Map();
  const room=new Room({storage:{kv:{get:k=>kv.get(k),put(){},delete(){}},setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil(){}},
    {QUEUE:{getByName:()=>({report:async(...a)=>{reports.push(a);}})}});
  room.r=Object.assign(grid('12345678','auto',Date.now(),false),{ticket:'room',opened:Date.now()-100000,messages:9840,calls:30});
  room.dispose('timeout');
  assert.equal(reports.length,1);
  assert.deepEqual([reports[0][0],reports[0][1],reports[0][3]],['room',522,true]);
  assert.ok(Math.abs(reports[0][2]-12.8)<.1);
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

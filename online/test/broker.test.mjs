import {registerHooks} from 'node:module';
import {DatabaseSync} from 'node:sqlite';
import test from 'node:test';
import assert from 'node:assert/strict';
import {fresh} from '../src/race.js';
import {grid,addDriver} from '../src/grid.js';

// Run the production broker SQL with SQLite. Only the platform superclass and
// storage adapters are substituted, no network or real account is involved.
const stub='data:text/javascript,'+encodeURIComponent(
  'export class DurableObject {constructor(ctx,env) {this.ctx=ctx;this.env=env;}}');
const hooks=registerHooks({resolve(id,ctx,next){
  return id==='cloudflare:workers'?{shortCircuit:true,url:stub}:next(id,ctx);
}});
const {Queue,Room}=await import('../src/index.js');
hooks.deregister();
function setup(){
  const db=new DatabaseSync(':memory:'), kv=new Map(), tasks=[];
  const sql={exec(query,...args){
    const rows=db.prepare(query).all(...args);
    rows.toArray=()=>[...rows];
    return rows;
  }};
  const ctx={storage:{sql,kv:{get:k=>kv.get(k),put:(k,v)=>kv.set(k,structuredClone(v)),delete:k=>kv.delete(k)},
    getAlarm:async()=>null,setAlarm:async()=>{}},getWebSockets:()=>[],waitUntil:p=>tasks.push(p)};
  const queue=new Queue(ctx,{});
  const room=new Room(ctx,{QUEUE:{getByName:()=>queue}});
  const book=()=>queue.book('quick',null,'auto:apac','demo',false,true);
  return {queue,room,book,db,tasks,kv};
}
test('three absent hosts cannot fragment the next field, late updates cannot hide a resume',async()=>{
  const {queue,room,book,db,tasks,kv}=setup();
  const waiting=[];
  for(let i=0;i<3;i++){
    const t=await book();waiting.push(t);
    room.r=Object.assign(grid(t.code,'auto',Date.now(),true),{ticket:t.id,listed:true,listingRev:0});
    addDriver(room.r,'socket','token',Date.now());
    room.webSocketClose({deserializeAttachment:()=>({slot:0,id:'socket'})});
    await Promise.all(tasks);
  }
  assert.equal(new Set(waiting.map(t=>t.id)).size,3);
  const field=await book();
  assert.ok(!waiting.some(t=>t.id===field.id));
  for(let i=1;i<8;i++)assert.ok((await book()).id===field.id);
  await queue.retire(field.id,field.code);
  const t=waiting[2];
  room.r.players[0].connection='returned';
  room.r.players[0].absentUntil=0;
  room.save(Date.now());
  await Promise.all(tasks);
  await queue.listing(t.id,t.code,1,false);
  assert.ok((await book()).id===t.id);
  db.exec('UPDATE tickets SET created=0');
  await queue.alarm();
  assert.ok(![...kv.keys()].some(k=>k.startsWith('listing:')));
  db.close();
});
test('v1 explicit departure after a verified finish keeps the close window open',()=>{
  const {room,db}=setup(),now=Date.now();
  room.r=Object.assign(fresh('12345678','auto',now-60000),{
    phase:'racing',startAt:now-50010,deadline:now+100000,photoUntil:now+170,
    players:[{connection:'a'},{connection:'b'}],times:[50000,0]
  });
  const ws={readyState:1,deserializeAttachment:()=>({slot:0,id:'a',allow:5,seen:now}),
    serializeAttachment(){},send(){},close(){this.readyState=3;}};
  room.webSocketMessage(ws,JSON.stringify({type:'leave'}));
  assert.equal(room.r.phase,'racing');
  assert.equal(room.r.winner,-1);
  assert.equal(ws.readyState,3);
  db.close();
});

test('short v2 delivery bursts are shed, prolonged excess still disconnects',t=>{
  const {room,db}=setup();
  t.mock.timers.enable({apis:['Date'],now:100000});
  room.r=grid('12345678','auto',Date.now(),true);
  addDriver(room.r,'a','token',Date.now());
  addDriver(room.r,'b','token2',Date.now());
  Object.assign(room.r,{phase:'racing',startAt:Date.now()-1000,lockAt:0,deadline:Date.now()+600000});
  let a={slot:0,id:'a',allow:10,seen:Date.now()}, replies=0,why;
  const ws={readyState:1,deserializeAttachment:()=>structuredClone(a),serializeAttachment:v=>{a=v;},
    send(data){if(JSON.parse(data).type==='pong')replies++;},close(code,reason){this.readyState=3;why=reason;}};
  const ping=()=>room.webSocketMessage(ws,JSON.stringify({type:'ping',id:7}));
  for(let i=0;i<10;i++)ping();
  assert.equal(replies,10);
  t.mock.timers.tick(30);
  room.webSocketMessage(ws,JSON.stringify({type:'pose',seq:1,x:0,y:0,z:250,pitch:0,roll:0,yaw:0,progress:0}));
  assert.equal(room.r.players[0].sample,null);
  assert.equal(a.seen,100000);
  for(let i=0;i<14;i++)ping();
  assert.equal(replies,10);
  assert.equal(ws.readyState,1);
  t.mock.timers.tick(40);
  ping();assert.equal(replies,11);
  ping();assert.equal(why,'rate_limit');
  db.close();
});

test('the last crossing is stored and announced to everyone through the socket handler',()=>{
  const {room,db,kv}=setup(),now=Date.now();
  room.r=grid('12345678','auto',now,false);
  const sockets=['a','b'].map((id,slot)=>{
    addDriver(room.r,id,'t'+slot,now);
    let a={slot,id,allow:10,seen:now};
    return {readyState:1,sent:[],deserializeAttachment:()=>structuredClone(a),serializeAttachment:v=>{a=structuredClone(v);},
      send(d){this.sent.push(JSON.parse(d));},close(){this.readyState=3;}};
  });
  room.ctx.getWebSockets=()=>sockets;
  Object.assign(room.r,{phase:'racing',startAt:now-60000,lockAt:0,deadline:now+600000});
  const line={x:0,y:0,z:250,pitch:0,yaw:0,roll:0,progress:1};
  for(const p of room.r.players)p.sample={...line,seq:1,x:-2000,progress:.995,now:now-100,credit:7500,sectors:1023};
  room.webSocketMessage(sockets[0],JSON.stringify({type:'pose',seq:2,...line}));
  assert.equal(room.r.phase,'racing');
  room.webSocketMessage(sockets[1],JSON.stringify({type:'pose',seq:2,...line}));
  assert.equal(room.r.phase,'results');
  assert.equal(kv.get('race').phase,'results');
  for(const s of sockets){
    const last=s.sent.at(-1);
    assert.equal(last.phase,'results');
    assert.ok(last.times.every(t=>t>=60000&&t<61000));
    assert.deepEqual(last.places,[1,1]);
  }
  db.close();
});

test('a long stall may drop its backlog, a steady flood may not',t=>{
  const drive=(silence,frames,gap)=>{
    const {room,db}=setup();
    room.r=grid('12345678','auto',Date.now(),true);
    addDriver(room.r,'a','token',Date.now());addDriver(room.r,'b','token2',Date.now());
    Object.assign(room.r,{phase:'racing',startAt:Date.now()-1000,lockAt:0,deadline:Date.now()+600000});
    let a={slot:0,id:'a',allow:10,seen:Date.now()},why,n=0;
    const ws={readyState:1,deserializeAttachment:()=>structuredClone(a),serializeAttachment:v=>{a=structuredClone(v);},
      send(){},close(code,reason){this.readyState=3;why=reason;}};
    t.mock.timers.tick(silence);
    for(;n<frames&&!why;n++){room.webSocketMessage(ws,JSON.stringify({type:'ping',id:n}));if(gap)t.mock.timers.tick(gap);}
    db.close();
    return {why,n,allow:a.allow};
  };
  t.mock.timers.enable({apis:['Date'],now:100000});
  // The game sends 10 poses and a ping every four seconds.
  for(const s of [3,8,15,19])assert.equal(drive(s*1000,Math.ceil(s*10.25),0).why,undefined,s+' s stall');
  assert.equal(drive(0,60,0).why,'rate_limit');          // no silence, no allowance
  const flood=drive(0,2000,20);                           // 50 frames a second
  assert.equal(flood.why,'rate_limit');
  assert.ok(flood.n<100);
  assert.equal(drive(3000,200,0).why,'rate_limit');      // more than the silence explains
});

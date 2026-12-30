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

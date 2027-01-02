import {registerHooks} from 'node:module';
import {DatabaseSync} from 'node:sqlite';
import {timingSafeEqual} from 'node:crypto';
import test from 'node:test';
import assert from 'node:assert/strict';
import {betterHome,MOVED} from '../src/home.js';
import {grid,addDriver} from '../src/grid.js';

const stub='data:text/javascript,'+encodeURIComponent(
  'export class DurableObject {constructor(ctx,env) {this.ctx=ctx;this.env=env;}}');
const hooks=registerHooks({resolve(id,ctx,next){
  return id==='cloudflare:workers'?{shortCircuit:true,url:stub}:next(id,ctx);
}});
const {Queue,Room}=await import('../src/index.js');
hooks.deregister();
crypto.subtle.timingSafeEqual ??= timingSafeEqual;
globalThis.scheduler ??= {};
globalThis.scheduler.wait=async()=>{};

test('only a clear majority elsewhere moves a room',()=>{
  assert.equal(betterHome(['oc','weur','weur','weur'],'oc'),'weur');
  assert.equal(betterHome(['apac','enam','enam','enam'],'apac'),'enam');
  assert.equal(betterHome(['weur','weur','weur','oc'],'weur'),undefined);
  assert.equal(betterHome(['oc','weur'],'oc'),undefined);        // two drivers: already on the path
  assert.equal(betterHome(['enam','wnam','wnam','wnam'],'enam'),undefined); // too little to gain
  assert.equal(betterHome(['sam','sam','sam','sam'],'sam'),undefined);      // rooms already start in enam
  assert.equal(betterHome(['afr','oc','oc','oc'],'afr'),'oc');
  assert.equal(betterHome(['oc','weur','weur',undefined],'oc'),undefined);
  assert.equal(betterHome(['oc','weur','weur','toString'],'oc'),undefined);
  assert.equal(betterHome(['weur','weur','weur'],undefined),undefined);
});

function world(){
  const db=new DatabaseSync(':memory:'),rooms=new Map(),hints=[];
  const context=sockets=>{
    const kv=new Map(),c={pending:[],storage:{kv:{get:k=>structuredClone(kv.get(k)),put:(k,v)=>kv.set(k,structuredClone(v)),delete:k=>kv.delete(k)},
      getAlarm:async()=>null,setAlarm:async()=>{},sql:{exec(q,...a){const r=db.prepare(q).all(...a);r.toArray=()=>[...r];return r;}}},
      getWebSockets:()=>sockets,waitUntil:p=>c.pending.push(p),blockConcurrencyWhile:f=>{const p=f();c.pending.push(p);return p;}};
    return c;
  };
  const queue=new Queue(context([]),{});
  const env={QUEUE:{getByName:()=>queue},ROOMS:{getByName(id,o){
    if(!rooms.has(id)){hints.push(o?.locationHint);rooms.set(id,new Room(context([]),env));}
    const room=rooms.get(id);
    return {adopt:async r=>room.adopt(structuredClone(r))};
  }}};
  return {queue,env,rooms,hints,context,db};
}
const socket=a=>({readyState:1,sent:[],deserializeAttachment:()=>structuredClone(a),serializeAttachment(v){a=structuredClone(v);},
  send(d){this.sent.push(JSON.parse(d));},close(code,why){this.readyState=3;this.closed=[code,why];}});
async function lockedField(w,regions){
  const t=await w.queue.book('create',null,'auto','global',true,true);
  const sockets=regions.map((_,i)=>socket({slot:i,id:'c'+i,allow:10,seen:Date.now()}));
  const room=new Room(w.context(sockets),w.env);
  w.rooms.set(t.id,room);
  room.r=Object.assign(grid(t.code,'auto',Date.now(),false),{ticket:t.id,home:regions[0]});
  regions.forEach((geo,i)=>{addDriver(room.r,'c'+i,crypto.randomUUID(),Date.now());room.r.players[i].geo=geo;});
  const lock=async()=>{room.r.lockAt=1;room.sync(Date.now());await Promise.all(room.ctx.pending);};
  return {t,room,sockets,lock};
}
const lookup=(w,code)=>w.queue.book('resume',code,'auto','global',true,true);

test('a locked grid moves once, keeps every seat, and resumes with the same tokens',async()=>{
  const w=world(),{t,room,sockets,lock}=await lockedField(w,['oc','weur','weur','weur']);
  const tokens=room.r.players.map(p=>p.token);
  await lock();
  assert.deepEqual(w.hints,['weur']);
  assert.ok(sockets.every(s=>s.closed[0]===MOVED));
  // Nobody was told to load, nor given a terminal error, by the old room.
  assert.ok(sockets.every(s=>!s.sent.some(m=>m.type==='error'||m.phase==='loading')));
  assert.equal(room.r,null);
  const row=await lookup(w,t.code);
  assert.notEqual(row.id,t.id);
  const next=w.rooms.get(row.id);
  assert.equal(next.r.phase,'loading');
  assert.equal(next.r.startAt,0);
  assert.deepEqual(next.r.players.map(p=>p.token),tokens);
  assert.ok(next.r.players.every(p=>p.connection===null&&p.absentUntil>Date.now()));
  const back=tokens.map((_,i)=>socket({slot:null,id:'n'+i,allow:10,seen:Date.now()}));
  next.ctx.getWebSockets=()=>back;
  tokens.forEach((token,i)=>next.webSocketMessage(back[i],JSON.stringify({type:'resume',token})));
  assert.deepEqual(back.map(s=>s.sent.find(m=>m.type==='welcome').slot),[0,1,2,3]);
  for(const s of back)next.webSocketMessage(s,'{"type":"ready"}');
  assert.equal(next.r.phase,'countdown');
  assert.equal(w.hints.length,1);
  // A late join that still held the old ticket gets a plain refusal.
  assert.equal(room.fetch(new Request('https://room.internal/',{headers:{mode:'resume',version:'2'}})).status,409);
  w.db.close();
});
for(const [name,sabotage] of Object.entries({
  'new room unreachable':w=>{w.env.ROOMS.getByName=()=>({adopt:async()=>{throw Error('down');}});},
  'broker refuses':w=>{w.queue.rehome=async()=>false;}
})) test('the race stays in place when a move fails: '+name,async()=>{
  const w=world(),{t,room,sockets,lock}=await lockedField(w,['oc','weur','weur','weur']);
  sabotage(w);
  await lock();
  assert.equal((await lookup(w,t.code)).id,t.id);
  assert.ok(sockets.every(s=>s.readyState===1&&s.sent.at(-1).phase==='loading'));
  assert.ok(room.r.players.every(p=>p.connection));
  room.save(Date.now());
  await Promise.all(room.ctx.pending);
  assert.ok(sockets.every(s=>s.readyState===1)); // never tried twice
  w.db.close();
});
for(const [name,applies,failures] of [['applied, reply lost once',true,1],['applied, every reply lost',true,99],['never applied, unresolved',false,99]])
test('an ambiguous broker reply never leaves two owners: '+name,async()=>{
  const w=world(),{t,room,sockets,lock}=await lockedField(w,['oc','weur','weur','weur']);
  const real=w.queue.rehome.bind(w.queue),targets=new Set();let n=0;
  w.queue.rehome=async(code,from,to)=>{
    targets.add(from+'>'+to);
    const r=applies?await real(code,from,to):false;
    if(n++<failures)throw Error('lost reply');
    return r;
  };
  await lock();
  assert.equal(targets.size,1);   // never reversed
  assert.equal(room.r,null);      // the old room can no longer race
  assert.ok(sockets.every(s=>s.closed[0]===MOVED&&!s.sent.some(m=>m.phase==='loading')));
  const row=await lookup(w,t.code);
  if(applies)assert.equal(w.rooms.get(row.id).r.phase,'loading');
  else assert.equal(w.rooms.get(row.id).fetch(new Request('https://room.internal/',{headers:{mode:'resume',version:'2'}})).status,409);
  w.db.close();
});
test('a broken broker stub is replaced on the next attempt',async()=>{
  const w=world(),{t,room,lock}=await lockedField(w,['oc','weur','weur','weur']);
  let stubs=0;
  w.env.QUEUE.getByName=()=>{
    const first=!stubs;
    return {listing:(...x)=>w.queue.listing(...x),report:(...x)=>w.queue.report(...x),
      rehome:async(...x)=>{stubs++;if(first)throw Error('stub is permanently broken');return w.queue.rehome(...x);}};
  };
  await lock();
  assert.equal(stubs,2);
  assert.equal(room.r,null);
  assert.equal(w.rooms.get((await lookup(w,t.code)).id).r.phase,'loading');
  w.db.close();
});
test('a room restarted mid-move leaves one race and every seat can still return',async()=>{
  for(const applied of [false,true]){
    const w=world(),{t,room,sockets}=await lockedField(w,['oc','weur','weur','weur']);
    const real=w.queue.rehome.bind(w.queue);
    let reached;const asked=new Promise(r=>{reached=r;});
    // The old instance dies while waiting for the broker, before or after it acts.
    w.queue.rehome=async(...x)=>{if(applied)await real(...x);reached();return new Promise(()=>{});};
    room.r.lockAt=1;room.sync(Date.now());
    await asked;
    const tokens=room.r.players.map(p=>p.token);
    // A restart drops sockets and rebuilds from storage alone.
    const store=room.ctx.storage.kv,ctx=w.context([]);ctx.storage.kv=store;
    const reborn=new Room(ctx,w.env);
    if(!applied)w.rooms.set(t.id,reborn);
    const owner=w.rooms.get((await lookup(w,t.code)).id);
    assert.equal(owner===reborn,!applied);
    assert.equal(owner.r.settled,true); // a restart must not start another move
    assert.equal(owner.r.phase,'loading');
    assert.equal(owner.r.startAt,0);
    const back=tokens.map((_,i)=>socket({slot:null,id:'z'+i,allow:10,seen:Date.now()}));
    owner.ctx.getWebSockets=()=>back;
    tokens.forEach((token,i)=>owner.webSocketMessage(back[i],JSON.stringify({type:'resume',token})));
    for(const s of back)owner.webSocketMessage(s,'{"type":"ready"}');
    assert.equal(owner.r.phase,'countdown');
    assert.ok(sockets.length===4);
    w.db.close();
  }
});
test('a departure handled with the lock is not copied, and a cancelled grid never moves',async()=>{
  const w=world(),{t,room,sockets}=await lockedField(w,['oc','weur','weur','weur']);
  room.r.lockAt=1;
  room.webSocketMessage(sockets[3],'{"type":"leave"}');
  await Promise.all(room.ctx.pending);
  const next=w.rooms.get((await lookup(w,t.code)).id);
  assert.deepEqual(next.r.out,['','','','leave']);
  assert.equal(next.r.players[3].absentUntil,0);
  // Long after the withdrawn seat's 30 seconds, no alarm loop may remain.
  let due;next.ctx.storage.setAlarm=async at=>{due=at;};
  const later=Date.now()+31000;
  next.r.players.forEach((p,i)=>{p.absentUntil=i===3?later-1000:0;});
  next.schedule(later);
  assert.ok(due>later+1000);
  const v=world(),c=await lockedField(v,['oc','weur','weur','weur']);
  c.room.r.lockAt=1;c.room.sync(Date.now());c.room.dispose('cancelled');
  await Promise.all(c.room.ctx.pending);
  assert.equal(v.hints.length,0);
  w.db.close();v.db.close();
});

// A small staging-only field, all clients sharing one monotonic clock.
// Never print invitation codes, seat tokens or raw frames.
import WebSocket from 'ws';
import {setTimeout as wait} from 'node:timers/promises';
import {randomInt} from 'node:crypto';
import assert from 'node:assert/strict';
import {center} from '../src/track.js';

const origin='wss://nitro-rift-races-stage.chiragmgg.workers.dev/v2/';
const clock=()=>performance.now();
const stats=a=>{
  const sorted=[...a].sort((a,b)=>a-b);
  const q=p=>Math.round(sorted[Math.ceil(sorted.length*p)-1]);
  return {n:a.length,p50:q(.5),p95:q(.95),max:q(1)};
};
async function until(ok,ms=15000) {
  const end=clock()+ms;
  while(!ok()){
    if(clock()>end)throw Error('Timed out waiting for '+ok.toString());
    await wait(10);
  }
}
async function race(n,nativePool) {
  assert.ok([2,4,8].includes(n));
  const clients=[],pool=nativePool||String(randomInt(100000000)).padStart(8,'0');
  const quick='quick?pool='+pool;
  const sent=new Map(),relay=[],rtt=[],links=new Map();
  let inBytes=0,outBytes=0,tx=0,rx=0,poses=0,unexpected=0;
  const fromNative=new Set();
  async function open(path,code,token){
    const ws=new WebSocket(origin+path,'nitrorift.v2',{
      headers:code?{'X-Nitro-Room':code}:{},perMessageDeflate:false,handshakeTimeout:12000});
    const c={ws,pings:new Map(),rtt:[],send:m=>{
      const data=JSON.stringify(m);
      tx++; inBytes+=Buffer.byteLength(data);
      ws.send(data);
    }};
    clients.push(c);
    ws.on('error',()=>{c.error=true;});
    ws.on('open',()=>{if(token)c.send({type:'resume',token});});
    ws.on('message',b=>{
      const t=clock(),m=JSON.parse(b);
      outBytes+=b.length;rx++;
      if(m.type==='welcome') c.w=m;
      if(m.type==='error') c.error=true;
      if(m.type==='state'){
        c.state=m;
        if(m.phase==='racing') c.go??=t;
      }
      if(m.type==='pong' && c.pings.has(m.id)){
        const lag=t-c.pings.get(m.id);
        c.rtt.push(lag);rtt.push(lag);c.pings.delete(m.id);
      }
      if(m.type==='pose'){
        if(nativePool&&m.slot===0){fromNative.add(c.w.slot);return;}
        const key=m.slot+':'+m.seq;
        if(m.slot===c.w.slot || !sent.has(key)) {unexpected++;return;}
        const link=m.slot+'>'+c.w.slot;
        links.set(link,(links.get(link)??0)+1);
        relay.push(t-sent.get(key));
      }
    });
    await until(()=>c.w||c.error);
    assert.ok(c.w&&!c.error,'upgrade or seat allocation failed');
    // A slow client can hold the others on the grid through a map load.
    // These heartbeats count toward volume, not the per-race RTT samples.
    c.heartbeat=setInterval(()=>{
      if(ws.readyState===1&&!c.go) c.send({type:'ping',id:-1});
    },4000);
    ws.once('close',()=>clearInterval(c.heartbeat));
    return c;
  }
  try{
    const privateRoom=n===8&&!nativePool;
    const count=n-(nativePool?1:0);
    const host=await open(privateRoom?'create':quick);
    const field=[host,...await Promise.all(Array.from({length:count-1},()=>privateRoom?open('join',host.w.code):open(quick)))];
    assert.ok(field.every(c=>c.w.code===host.w.code));
    assert.equal(new Set(field.map(c=>c.w.slot)).size,count);
    if(nativePool)assert.ok(field.every(c=>c.w.slot>0));
    field.sort((a,b)=>a.w.slot-b.w.slot);
    await until(()=>field.every(c=>c.state?.phase==='loading'));
    if(n===4){
      const old=field[2];
      old.ws.close();
      await until(()=>!host.state.connected[2]);
      field[2]=await open('resume',old.w.code,old.w.token);
      assert.equal(field[2].w.slot,2);
    }
    for(const c of field)c.send({type:'ready'});
    await until(()=>field.every(c=>c.go),nativePool?90000:15000);
    assert.equal(new Set(field.map(c=>c.state.startAt)).size,1);
    const start=clock();
    const base=nativePool?1040:420,steps=base+(n-1)*6;
    for(let seq=0;seq<=steps;seq++){
      await wait(Math.max(0,start+100*seq-clock()));
      for(const c of field){
        const slot=c.w.slot;
        if(seq%20===0) {
          c.pings.set(seq,clock());c.send({type:'ping',id:seq});
        }
        const finish=base+slot*6;
        if(seq>finish)continue;
        const progress=seq/finish,[x,y,z]=center(progress);
        sent.set(slot+':'+seq,clock());poses++;
        c.send({type:'pose',seq,x,y,z,pitch:0,yaw:0,roll:0,progress});
      }
    }
    await until(()=>field.every(c=>c.state?.phase==='results'),35000);
    await wait(800);
    for(const c of field) {
      assert.deepEqual(c.state.times,host.state.times);
      assert.deepEqual(c.state.places,host.state.places);
      assert.equal(c.state.winner,host.state.winner);
      assert.ok(c.state.times.every(t=>t>0));
      assert.ok(!c.error&&c.rtt.length>0);
    }
    assert.equal(unexpected,0);
    assert.equal(links.size,count*(count-1));
    if(nativePool)assert.equal(fromNative.size,count);
    console.log(JSON.stringify({n,nativeReceivers:fromNative.size,mode:privateRoom?'private':'quick',resumed:n===4,
      edges:field.map(c=>c.w.colo),rtt:stats(rtt),seatRTT:field.map(c=>stats(c.rtt)),
      relay:stats(relay),directedPairs:links.size,poses,expected:poses*(count-1),
      clientFrames:tx,serverFrames:rx,clientPayloadBytes:inBytes,serverPayloadBytes:outBytes,
      times:host.state.times,places:host.state.places,winner:host.state.winner}));
  }finally{
    for(const c of clients){clearInterval(c.heartbeat);c.ws.terminate();}
  }
}
if(process.argv[2]==='--native'){
  const pool=process.env.NITRO_TEST_POOL;
  assert.ok(/^\d{8}$/.test(pool));
  await race(8,pool);
}else{
  const sizes=process.argv.slice(2).map(Number);
  assert.ok(sizes.length>=1&&sizes.length<=3);
  for(const n of sizes)await race(n);
}

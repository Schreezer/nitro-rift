// A small staging-only field, all clients sharing one monotonic clock.
// Never print invitation codes, seat tokens or raw frames.
import WebSocket from 'ws';
import {setTimeout as wait} from 'node:timers/promises';
import {randomInt} from 'node:crypto';
import {existsSync,writeFileSync} from 'node:fs';
import assert from 'node:assert/strict';
import {nextTick,progressAt} from './cadence.mjs';
import {center} from '../src/track.js';

const origin=(process.env.BASE??'wss://nitro-rift-stage.pages.dev')+'/v2/';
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
  let peakLag=0,retries=0,inBytes=0,outBytes=0,tx=0,rx=0,poses=0,unexpected=0;
  const fromNative=new Set(),track=[];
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
      if(m.type==='error') c.error=m.reason;
      if(m.type==='state'){
        c.state=m;
        if(m.phase==='racing') c.go??=t;
      }
      if(m.type==='pong' && c.pings.has(m.id)){
        const lag=t-c.pings.get(m.id);
        c.rtt.push(lag);rtt.push(lag);c.pings.delete(m.id);
        if(!(lag>=c.best)){c.best=lag;c.offset=m.now-t+lag/2;}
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
      if(ws.readyState===1&&(!c.go||c.waiting)) c.send({type:'ping',id:-1});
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
    // The game resends its frozen crossing until the room confirms the lap.
    // Count repeats as input traffic, never as expected rival movement.
    for(let seq=0;seq<=steps+60;seq++){
      if(seq>steps&&field.every(c=>c.state.times[c.w.slot]!==0))break;
      await wait(Math.max(0,start+100*seq-clock()));
      peakLag=Math.max(peakLag,Math.round(clock()-start-100*seq));
      // As in the game, never replay missed ticks after the host is stalled.
      seq=nextTick(seq,clock()-start);
      for(const c of field){
        const slot=c.w.slot;
        if(seq%20===0) {
          c.pings.set(seq,clock());c.send({type:'ping',id:seq});
        }
        const finish=base+slot*6;
        const progress=progressAt(c,seq,finish);
        if(progress===undefined)continue;
        const [x,y,z]=center(progress);
        sent.set(slot+':'+seq,clock());
        if(c.retries)retries++;else poses++;
        // With a native client, even slots send the current motion stamp and odd
        // slots behave like an earlier client. Both must be drawn correctly.
        const at=clock()+(c.offset??NaN),next=center(Math.min(1,progress+1/finish));
        const stamp=nativePool&&slot%2===0&&progress<1&&Number.isFinite(at)?
          {at:Math.round(at),vx:Math.round((next[0]-x)*10),vy:Math.round((next[1]-y)*10),vz:Math.round((next[2]-z)*10)}:{};
        track.push([slot,clock(),x,y]);
        c.send({type:'pose',seq,x,y,z,pitch:0,yaw:0,roll:0,progress,...stamp});
      }
    }
    for(const c of field)c.waiting=true;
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
      relay:stats(relay),directedPairs:links.size,poses,retries,peakLag,expected:poses*(count-1),
      clientFrames:tx,serverFrames:rx,clientPayloadBytes:inBytes,serverPayloadBytes:outBytes,
      times:host.state.times,places:host.state.places,winner:host.state.winner}));
  }catch(error){
    console.error('Field diagnostics',JSON.stringify(clients.map(c=>({
      slot:c.w?.slot,colo:c.w?.colo,error:c.error,socket:c.ws.readyState,phase:c.state?.phase,
      out:c.state?.out,times:c.state?.times,pings:c.rtt.length
    }))));
    throw error;
  }finally{
    for(const c of clients){clearInterval(c.heartbeat);c.ws.terminate();}
    // Reference path for a native run. wall is this Mac's clock, directly
    // comparable with the game's log times and free of any room-clock estimate.
    // room uses the single shortest round trip of the whole field, or null.
    // Sockets are closed first, and a failed write never replaces a race failure.
    if(process.env.NITRO_TRACE)try{
      const best=clients.filter(c=>Number.isFinite(c.offset)).sort((a,b)=>a.best-b.best)[0];
      writeFileSync(process.env.NITRO_TRACE,JSON.stringify({bestRtt:best?.best??null,
        points:track.map(([slot,t,x,y])=>({slot,wall:performance.timeOrigin+t,room:best?t+best.offset:null,x,y}))}),{flag:'wx'});
    }catch(e){console.error('Trace not written:',e.message);process.exitCode=1;}
  }
}
// Refuse a bad trace request before any traffic is sent.
if(process.env.NITRO_TRACE){
  assert.ok(process.argv.length===3,'NITRO_TRACE records one race: pass a single size');
  assert.ok(!existsSync(process.env.NITRO_TRACE),'NITRO_TRACE already exists');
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

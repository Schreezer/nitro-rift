// BASE=ws://localhost:8787 QUICK=1 node test/smoke.mjs
// QUICK=1 uses a staging-only isolated queue and must never target a public pool.
import assert from 'node:assert/strict';
import WebSocket from 'ws';
import {setTimeout as sleep} from 'node:timers/promises';
import {center} from '../src/track.js';

const base=new URL(process.env.BASE);
if (!['ws:','wss:'].includes(base.protocol) || base.search || base.username || base.password
    || base.pathname!=='/' || base.hash) throw new Error('Expected a WebSocket origin');
const live=new Set();

async function connect(path,expectedRejection,version=1) {
  const [route,code]=path.split('/');
  const t=performance.now(), ws=new WebSocket(new URL('/v'+version+'/'+route,base),'nitrorift.v'+version,{
    headers:code ? {'X-Nitro-Room':code} : {},handshakeTimeout:11000,perMessageDeflate:false
  });
  live.add(ws);
  const inbox=[];
  ws.onmessage=e=>inbox.push(JSON.parse(e.data));
  const status=await new Promise(resolve=>{
    const timer=setTimeout(()=>resolve('timeout'),12000);
    function done(result) {clearTimeout(timer);resolve(result);}
    ws.onopen=()=>done('open');
    ws.once('unexpected-response',(request,response)=>{
      response.resume();
      request.destroy();
      done(response.statusCode);
    });
    ws.onerror=()=>done('transport error');
  });
  if (expectedRejection && status===expectedRejection) { live.delete(ws); return null; }
  if(status!=='open' || ws.protocol!=='nitrorift.v'+version) throw Error('WebSocket '+route.split('?')[0]+' handshake failed: '+status);
  return {
    inbox, ms:Math.round(performance.now()-t),
    send(frame){ws.send(JSON.stringify(frame));},
    close(){ws.close();live.delete(ws);},
    async take(type,where=()=>true,timeout=12000) {
      const start=performance.now();
      do {
        const i=inbox.findIndex(x=>x.type===type && where(x));
        if(i>=0) return inbox.splice(i,1)[0];
        if (ws.readyState===3) throw Error('Closed waiting for '+type);
        await sleep(5);
      } while(performance.now()-start<timeout);
      throw Error('Timed out waiting for '+type);
    }
  };
}
function pose(seq,progress) {
  const [x,y,z]=center(progress);
  return {type:'pose',seq,x,y,z,pitch:0,yaw:0,roll:0,progress};
}

async function measure(client) {
  const rtt=[];
  for(let id=0;id<6;id++) {
    const t=performance.now();
    client.send({type:'ping',id});
    const pong=await client.take('pong',m=>m.id===id);
    assert.ok(Number.isSafeInteger(pong.now));
    rtt.push(Math.round(performance.now()-t));
    await sleep(100);
  }
  console.log('application RTT ms (includes 5 ms polling)',rtt.join(','));
}

async function smoke() {
  const a=await connect('create'), wa=await a.take('welcome');
  assert.match(wa.code,/^\d{8}$/);
  assert.equal(wa.slot,0);
  const b=await connect('join/'+wa.code), wb=await b.take('welcome');
  assert.ok(wa.token && wb.token && wa.token!==wb.token);
  assert.equal(wb.slot,1);
  assert.equal(wb.code,wa.code);
  console.log('private room ingress',wa.colo,wb.colo,'placement hint',wa.region,'upgrade ms',a.ms,b.ms);
  await Promise.all([a,b].map(c=>c.take('state',m=>m.phase==='loading')));
  assert.equal(Boolean(await connect('join/'+wa.code,409)),false);
  const bad=await connect('resume/'+wa.code);
  bad.send({type:'resume',token:crypto.randomUUID()});
  await bad.take('error',m=>m.reason==='invalid_resume');
  bad.close();
  await measure(a);
  a.send({type:'ready'});
  b.send({type:'ready'});
  const [ra,rb]=await Promise.all([a,b].map(c=>c.take('state',m=>m.phase==='countdown')));
  assert.ok(ra.startAt===rb.startAt && ra.startAt-ra.now>=5000);
  a.send(pose(100,1));
  await Promise.all([a,b].map(c=>c.take('state',m=>m.phase==='racing')));
  a.send({...pose(1,0),slot:1});
  assert.equal((await b.take('pose')).slot,0);
  b.send(pose(42,0));
  assert.equal((await a.take('pose')).slot,1);
  b.close();
  await a.take('state',m=>m.phase==='racing'&&!m.connected[1]);
  const c=await connect('resume/'+wa.code);
  c.send({type:'resume',token:wb.token});
  assert.equal((await c.take('welcome')).slot,1);
  assert.equal((await c.take('state')).startAt,ra.startAt);
  c.send(pose(1,0));
  assert.equal((await a.take('pose')).seq,1);
  console.log('PASS readied start, slot binding, rejection, disconnect and resume');
  const t=performance.now();
  a.send(pose(1,.001)); // replay
  a.send(pose(2,1)); // implausible finish
  a.send(pose(3,.001));
  assert.equal((await c.take('pose')).seq,3);
  console.log('relay latency ms',Math.round(performance.now()-t));
  const start=performance.now();
  for(let i=1;i<=200;i++) {
    await sleep(200);
    a.send(pose(i+3,i/200));
    c.send(pose(i+1,i/210));
  }
  const [result,other]=await Promise.all([a,c].map(s=>s.take('state',m=>m.phase==='results')));
  assert.equal(result.winner,0);
  assert.deepEqual(result.times,other.times);
  assert.ok(result.times[0]>=39000 && result.times[1]===-1);
  console.log('PASS server result ms',result.times.join(','),'client loop ms',Math.round(performance.now()-start),
    'relayed poses',a.inbox.filter(f=>f.type==='pose').length,c.inbox.filter(f=>f.type==='pose').length);
  a.close(); c.close();
  if (process.env.QUICK==='1') {
    const path='quick?pool='+String(crypto.getRandomValues(new Uint32Array(1))[0]%100000000).padStart(8,'0');
    const q1=await connect(path), q2=await connect(path);
    const x=await q1.take('welcome'), y=await q2.take('welcome');
    assert.equal(x.code,y.code);
    assert.ok(x.slot!==y.slot);
    assert.equal(Boolean(await connect('join/'+x.code,404)),false);
    await q2.take('state',m=>m.phase==='loading');
    q1.send({type:'leave'});
    await q2.take('error',m=>m.reason==='cancelled');
    console.log('PASS isolated quick matchmaking, join isolation and pre-start cancellation');
    const host=await connect(path), old=await host.take('welcome');
    host.close();
    await sleep(1500);
    const replacement=await connect(path), fresh=await replacement.take('welcome');
    assert.ok(old.code!==fresh.code && fresh.slot===0);
    replacement.send({type:'leave'});
    console.log('PASS stale public host skipped without loading');
  }
}
// Real wall-clock disconnects exercise alarms and hibernation without mobile hardware.
async function lifecycle() {
  const a=await connect('create');
  const wa=await a.take('welcome');
  const b=await connect('join/'+wa.code);
  const wb=await b.take('welcome');
  for(const c of [a,b]) c.send({type:'ready'});
  const {startAt}=await a.take('state',m=>m.phase==='countdown');
  await b.take('state',m=>m.phase==='racing');
  let id=0;
  const timer=setInterval(()=>a.send({type:'ping',id:++id}),4000);
  try {
    b.close();
    const lost=await a.take('state',m=>m.phase==='racing' && !m.connected[1]);
    await sleep(12000);
    const resumed=await connect('resume/'+wa.code);
    resumed.send({type:'resume',token:wb.token});
    const joined=await resumed.take('state',m=>m.connected[1]);
    assert.equal(joined.startAt,startAt);
    assert.ok(joined.now-lost.now>=11900);
    console.log('PASS interrupted driver returned to the same clock after',joined.now-lost.now,'ms');
    resumed.close();
    const gone=await a.take('state',m=>m.phase==='racing' && m.now>=joined.now && !m.connected[1]);
    const result=await a.take('state',m=>m.phase==='results',45000);
    assert.equal(result.winner,0);
    assert.ok(result.now-gone.now>=29900);
    assert.ok(result.times[0]<=0 && result.times[1]<0);
    console.log('PASS server forfeited disconnected seat after',result.now-gone.now,'ms');
  } finally {clearInterval(timer);}
}
// Synchronized test senders on staging. A wider receipt gap is a measurement
// failure for the photo test, even if the server correctly picked a winner.
async function crossing(sparse) {
 const a=await connect('create'), room=await a.take('welcome');
 const b=await connect('join/'+room.code);
 const peer=await b.take('welcome');
 console.log(sparse?'sparse':'photo',room.colo,peer.colo);
 a.send({type:'ready'});b.send({type:'ready'});
 await Promise.all([a,b].map(c=>c.take('state',m=>m.phase==='racing')));
 for(let i=0;i<=200;i++){
  if(sparse) {
    if([0,95,190,200].includes(i)) a.send(pose(1+i,i/200));
    if(i%20===0){a.send({type:'ping',id:i});b.send({type:'ping',id:i})}
  }else{a.send(pose(i+1,i/200));b.send(pose(i+1,i/200))}
  if(i<200)await sleep(200);
 }
 if(sparse) for(let j=0;j<16;j++){await sleep(200); a.send(pose(202+j,1));}
 const [result,other]=await Promise.all([a,b].map(c=>c.take('state',m=>m.phase==='results')));
 assert.deepEqual(result.times,other.times);assert.equal(result.winner,other.winner);
 console.log('result',result.times,result.winner,'invalid',result.invalid);
 if(sparse)assert.ok(result.invalid===0 && result.winner===1 && result.times[0]===-1);
 else assert.ok(result.winner===-1 && Math.min(...result.times)>0 && Math.abs(result.times[0]-result.times[1])<180);
}
async function quickResume(){
  assert.ok(['nitro-rift-races-stage.chiragmgg.workers.dev','nitro-rift-stage.pages.dev'].includes(base.hostname));
  const path='quick?pool='+String(crypto.getRandomValues(new Uint32Array(1))[0]%100000000).padStart(8,'0');
  const open=()=>connect(path,undefined,2);
  const host=await open(), w=await host.take('welcome');
  host.close();
  await sleep(1400);
  const next=await open(), other=await next.take('welcome');
  assert.ok(w.code!==other.code);
  // Remove competition from a second legitimately preferred regional room.
  next.send({type:'leave'});
  await next.take('error',m=>m.reason==='cancelled');
  const back=await connect('resume/'+w.code,undefined,2);
  back.send({type:'resume',token:w.token});
  assert.equal((await back.take('welcome')).slot,0);
  await sleep(1200);
  const peer=await open();
  assert.ok((await peer.take('welcome')).code===w.code);
  await back.take('state',m=>m.connected.length===2 && m.lockAt>0);
  for(const c of [peer,back])c.send({type:'leave'});
  console.log('PASS temporary Quick vacancy skipped, resumed host matched again');
}
async function abandonedHosts() {
  const path='quick?pool='+String(crypto.getRandomValues(new Uint32Array(1))[0]%100000000).padStart(8,'0');
  const open=()=>connect(path,undefined,2);
  const codes=new Set();
  for(let i=0;i<3;i++){
    const a=await open();codes.add((await a.take('welcome')).code);
    a.close();await sleep(1200);
  }
  assert.equal(codes.size,3);
  const b=await open(), c=await open();
  const wb=await b.take('welcome'), wc=await c.take('welcome');
  assert.ok(wb.code===wc.code && !codes.has(wb.code));
  b.send({type:'leave'});c.send({type:'leave'});
  console.log('PASS two new Quick drivers paired despite three absent hosts');
}
async function gridLifecycle(){
  assert.ok(['nitro-rift-races-stage.chiragmgg.workers.dev','nitro-rift-stage.pages.dev'].includes(base.hostname));
  const open=(path,status)=>connect(path,status,2);
  const host=await open('create'), {code}=await host.take('welcome');
  const join=()=>open('join/'+code);
  // Do not mix protocols, including a private v2 invite under the old route.
  await connect('join/'+code,404);
  const first=await join(), second=await join(), third=await join();
  const key=await second.take('welcome');
  const timer=setInterval(()=>{
    for(const ws of live) if(ws.readyState===1) ws.send(JSON.stringify({type:'ping',id:1}));
  },4000);
  try{
    await host.take('state',m=>m.connected.length===4);
    host.send({type:'leave'});
    const compact=await second.take('state',m=>m.connected.length===3&&m.slot===1);
    assert.ok(compact.lockAt>compact.now);
    const loading=await first.take('state',m=>m.phase==='loading',31000);
    assert.equal(loading.slot,0);
    assert.ok(loading.now>=compact.lockAt);
    await open('join/'+code,409);
    for(const c of [first,second,third])c.send({type:'ready'});
    const start=await first.take('state',m=>m.phase==='racing');
    second.close();
    await first.take('state',m=>m.phase==='racing'&&!m.connected[1]);
    const back=await open('resume/'+code);
    back.send({type:'resume',token:key.token});
    assert.equal((await back.take('welcome')).slot,1);
    assert.equal((await back.take('state')).startAt,start.startAt);
    back.send({...pose(1,0),slot:0});
    assert.equal((await first.take('pose')).slot,1);
    third.send({type:'leave'});
    const still=await first.take('state',m=>m.out[2]==='leave');
    assert.equal(still.phase,'racing');
    back.close();
    const absent=await first.take('state',m=>m.out[2]==='leave'&&!m.connected[1]);
    const result=await first.take('state',m=>m.phase==='results',42000);
    assert.deepEqual(result.places,[1,0,0]);
    assert.deepEqual(result.out,['last','disconnect','leave']);
    assert.equal(result.winner,0);
    assert.ok(result.now-absent.now>=30000);
    console.log('PASS v2 private lobby, version isolation, host leave, roster remap, locked join rejection, same-clock resume, continued race and forfeit after',result.now-absent.now,'ms');
  }finally{clearInterval(timer);}
}

try {
  if (process.env.VACANCY==='1') {await abandonedHosts();await quickResume();}
  else if (process.env.GRID==='1') {await quickResume();await gridLifecycle();}
  else if (process.env.LIFECYCLE==='1') await lifecycle();
  else if (process.env.CROSSING) {
    assert.ok(['nitro-rift-races-stage.chiragmgg.workers.dev','nitro-rift-stage.pages.dev'].includes(base.hostname));
    assert.ok(['photo','sparse'].includes(process.env.CROSSING));
    await crossing(process.env.CROSSING==='sparse');
  } else await smoke();
} finally {
  for(const ws of live) ws.terminate();
}

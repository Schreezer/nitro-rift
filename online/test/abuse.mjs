// Staging only. What happens to honest drivers when someone else misbehaves?
//   node test/abuse.mjs cut lobby|loading|countdown|racing|finish
//   node test/abuse.mjs winner     a finisher waits 27 s, after a join by Quick Match code
//   node test/abuse.mjs close      four networks flood one race
//   node test/abuse.mjs burst      a short burst to a finished room, then silence
// Each takes about a minute and opens one room. Never prints codes or tokens.
// Staging allows one address 24 connections a minute, and a run uses up to 13:
// run at most two at once per hostname. burst reads the shared counters, so run
// it alone. SPEND=1 reports them for the others.
import WebSocket from 'ws';
import tls from 'node:tls';
import {randomBytes,randomInt} from 'node:crypto';
import {setTimeout as wait} from 'node:timers/promises';
import assert from 'node:assert/strict';
import {center} from '../src/track.js';

const host=new URL(process.env.BASE??'wss://nitro-rift-stage.pages.dev').host;
assert.match(host,/stage/,'staging only');
const [what,when='racing']=process.argv.slice(2);
const run=randomInt(1e8).toString(36), net=x=>run+x;
const report={what,when:what==='cut'?when:undefined,host};
// Only the workers.dev name serves the counters.
const spend=async()=>{
  const r=await fetch('https://nitro-rift-races-stage.chiragmgg.workers.dev/spend');
  assert.equal(r.status,200,'counters');
  return (await r.json()).day.units;
};
const before=what==='burst'||process.env.SPEND==='1'?await spend():undefined;
async function until(ok,ms,label) {
  const end=Date.now()+ms;
  while(!ok()){ if(Date.now()>end)throw Error('Timed out: '+label); await wait(20); }
}

// An honest driver, which comes back by itself as the game does.
function driver(path,code,from,lap) {
  const d={lap,drops:0,gaps:[],errors:[],seq:0};
  const connect=(route,room)=>{
    const ws=d.ws=new WebSocket(`wss://${host}/v2/${route}`,'nitrorift.v2',{perMessageDeflate:false,handshakeTimeout:8000,
      headers:{'X-Nitro-Test-Net':net(from),...(room&&{'X-Nitro-Room':room})}});
    ws.on('open',()=>{if(d.w)ws.send(JSON.stringify({type:'resume',token:d.w.token}));});
    ws.on('error',()=>{});
    ws.on('message',b=>{
      const m=JSON.parse(b);
      if(m.type==='welcome'){ if(d.lost){d.gaps.push(Date.now()-d.lost);d.lost=0;} d.w=m; d.seq=0; d.skew=m.now-Date.now(); }
      if(m.type==='error')d.errors.push(m.reason);
      if(m.type==='pong')d.pongs=(d.pongs??0)+1;
      if(m.type==='state'){ d.state=m; if(m.startAt)(d.starts??=new Set()).add(m.startAt);
        if(m.phase==='loading'&&!d.hold)ws.send('{"type":"ready"}'); }
    });
    ws.on('close',()=>{
      if(d.done||d.ws!==ws)return;
      if(!d.lost){d.lost=Date.now();d.drops++;(d.droppedIn??=[]).push(d.state?.phase);}
      if(d.errors.length||Date.now()-d.lost>29000)return;
      setTimeout(()=>{if(!d.done)connect('resume',d.w.code);},1500);
    });
  };
  connect(path,code);
  let n=0;
  d.timer=setInterval(()=>{
    if(d.ws.readyState!==1||!d.w||d.lost)return;
    if(n++%40===0)d.ws.send(JSON.stringify({type:'ping',id:n}));
    const s=d.state, at=Date.now()+d.skew;
    if(s?.phase!=='racing'&&!(s?.phase==='countdown'&&at>=s.startAt))return;
    if(s.times[s.slot??d.w.slot]!==0)return;
    const progress=Math.min(1,Math.max(0,(at-s.startAt)/d.lap)),[x,y,z]=progress===1?[0,0,250]:center(progress);
    d.ws.send(JSON.stringify({type:'pose',seq:++d.seq,at,vx:0,vy:0,vz:0,x,y,z,pitch:0,yaw:0,roll:0,progress}));
  },100);
  d.stop=()=>{d.done=true;clearInterval(d.timer);d.ws.close();};
  return d;
}

// A client that ignores the server's close. Resolves with what became of it.
function rude(path,code,from,{first,frames,gap=0,watch=20000}) {
  return new Promise(resolve=>{
    const r={sent:0}, t0=Date.now(), s=tls.connect({host,port:443,servername:host,ALPNProtocols:['http/1.1']});
    const frame=text=>{const d=Buffer.from(text),m=randomBytes(4);return Buffer.concat([Buffer.from([0x81,0x80|d.length]),m,d.map((x,i)=>x^m[i&3])]);};
    const finish=()=>{clearTimeout(stop);clearInterval(tick);s.destroy();resolve(r);};
    let tick; const stop=setTimeout(finish,watch);
    s.on('secureConnect',()=>s.write(`GET /v2/${path} HTTP/1.1\r\nHost: ${host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: ${randomBytes(16).toString('base64')}\r\nSec-WebSocket-Protocol: nitrorift.v2\r\nX-Nitro-Test-Net: ${net(from)}\r\n${code?`X-Nitro-Room: ${code}\r\n`:''}\r\n`));
    s.once('data',b=>{
      r.status=Number(/^HTTP\/1\.1 (\d+)/.exec(b.toString('latin1'))?.[1]);
      if(r.status!==101)return finish();
      s.write(frame(first)); r.opened=Date.now();
      setTimeout(()=>{tick=setInterval(()=>{
        for(let i=0;i<20&&r.sent<frames&&s.writable;i++){s.write(frame('{"type":"ping","id":1}'));r.sent++;}
      },20);},gap||300);
    });
    const ended=()=>{r.endedMs??=Date.now()-(r.opened??t0);finish();};
    s.on('end',ended);s.on('error',ended);
  });
}
const bad='{"type":"resume","token":"00000000-0000-0000-0000-000000000000"}';
const flood=(code,from='flood')=>rude('resume',code,from,{first:bad,frames:2600});

const field=[];
async function grid(n,laps,quick) {
  const pool='quick?pool='+String(randomInt(1e8)).padStart(8,'0');
  field.push(driver(quick?pool:'create',null,'d0',laps[0]));
  await until(()=>field[0].w||field[0].errors.length,10000,'first seat');
  for(let i=1;i<n;i++)field.push(driver(quick?pool:'join',quick?null:field[0].w.code,'d'+i,laps[i]));
  await until(()=>field.every(d=>d.w||d.errors.length),10000,'every seat');
  return field[0].w.code;
}
// A private lobby may still wait 25 s, then count down 6 s before the lap.
const phase=p=>until(()=>field.every(d=>d.state?.phase===p),100000,p);
function agreed() {
  for(const d of field){
    assert.deepEqual(d.errors,[]);
    assert.deepEqual(d.state.times,field[0].state.times);
    assert.deepEqual(d.state.places,field[0].state.places);
    assert.ok(d.state.times.every(t=>t>0),'every lap counted');
    assert.equal(d.starts.size,1,'one race clock');
  }
  Object.assign(report,{times:field[0].state.times,places:field[0].state.places});
}
try {
  if(what==='cut'){
    const code=await grid(3,[42000,44000,46000]);
    if(when==='loading')for(const d of field)d.hold=true;
    if(when!=='lobby')await phase(when==='finish'?'racing':when);
    if(when==='racing')await wait(15000);
    if(when==='finish')await wait(Math.max(0,field[0].state.startAt-Date.now()-field[0].skew+40500));
    report.flood=await flood(code);
    assert.equal(report.flood.status,101);
    assert.ok(report.flood.endedMs,'the flooder is disconnected');
    await until(()=>field.every(d=>d.gaps.length===1),29000,'every driver back');
    report.again=(await flood(code)).status;
    assert.equal(report.again,409,'the flooder is refused by the room itself');
    if(when==='loading')for(const d of field){d.hold=false;d.ws.send('{"type":"ready"}');}
    await phase('results');
    agreed();
    report.backAfterMs=field.map(d=>d.gaps[0]);
    report.droppedIn=field.map(d=>d.droppedIn[0]);
    const meant={lobby:'waiting',finish:'racing'}[when]??when;
    assert.ok(report.droppedIn.every(p=>p===meant),'the cut landed in '+meant);
    assert.ok(report.backAfterMs.every(ms=>ms<6000),'back within 6 s');
    // Only a crossing during the gap may be timed late, and by no more than it.
    field.forEach(d=>{
      const late=report.times[d.w.slot]-d.lap;
      assert.ok(late>-1000&&late<1000+(when==='finish'?d.gaps[0]:0),'lap time off by '+late+' ms');
    });
    assert.ok(field.every(d=>d.drops===1));
  } else if(what==='winner'){
    const code=await grid(2,[42000,69000],true);
    const join=new WebSocket(`wss://${host}/v2/join`,'nitrorift.v2',{headers:{'X-Nitro-Room':code,'X-Nitro-Test-Net':net('else')}});
    join.on('error',()=>{});
    join.on('message',b=>{report.join=JSON.parse(b).reason;});
    await until(()=>report.join,8000,'join refused');
    assert.equal(report.join,'room_unavailable');
    await phase('racing');
    field[1].ws.terminate(); // must be able to come straight back
    await until(()=>field[1].gaps.length===1,15000,'return after a join by code');
    await phase('results');
    agreed();
    report.backAfterMs=field[1].gaps;
    assert.equal(field[0].drops,0,'the waiting winner stays connected');
    assert.ok(report.times[1]-report.times[0]>25000);
  } else if(what==='close'){
    const code=await grid(2,[60000,62000]);
    await phase('racing');
    report.cuts=[];
    for(let i=0;i<4;i++){
      const r=await flood(code,'f'+i);report.cuts.push(r);
      assert.equal(r.status,101);
      if(i<3)await until(()=>field.every(d=>d.gaps.length===i+1),29000,'return '+(i+1));
    }
    await until(()=>field.every(d=>d.errors.length),10000,'closing reason');
    report.reasons=field.map(d=>d.errors[0]);
    assert.deepEqual(report.reasons,['timeout','timeout']);
  } else if(what==='burst'){
    report.client=await rude('create',null,'solo',{first:'{"type":"leave"}',frames:190});
    assert.equal(report.client.sent,190);
    assert.ok(report.client.endedMs>3000&&report.client.endedMs<9000,'disconnected at about 5 s');
    await wait(3000);
    // 190 late frames bill as 10, on top of about 5 for opening and closing.
    report.units=await spend()-before;
    assert.ok(report.units>=14&&report.units<=25,'late frames charged');
  } else throw Error('See the usage at the top');
  if(before!==undefined)report.units??=await spend()-before;
  report.pass=true;
} catch(e) { report.fail=e.message.split('\n')[0]; process.exitCode=1;
  report.drivers=field.map(d=>({phase:d.state?.phase,drops:d.drops,gaps:d.gaps,errors:d.errors}));
} finally { for(const d of field)d.stop(); console.log(JSON.stringify(report)); }

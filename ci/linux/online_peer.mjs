// The other driver for the packaged game's online test. Opens a private room on the real server, hands the invitation to the
// test through a file, races one lap on the centre line and checks what it sees of the game's car. Never prints codes or tokens.
//   BASE=wss://host V=2 node online_peer.mjs <folder for code, phase>     (run with online/'s packages installed)
import WebSocket from 'ws';
import {writeFileSync} from 'node:fs';
import {setTimeout as wait} from 'node:timers/promises';
import {center} from '../../online/src/track.js';
const dir=process.argv[2], V=process.env.V??'2', WANT=Number(process.env.DRIVERS??2), t0=performance.now();
const log=(...a)=>console.log(((performance.now()-t0)/1000).toFixed(1)+'s',...a);
const ws=new WebSocket(new URL('/v'+V+'/create',process.env.BASE),'nitrorift.v'+V,{handshakeTimeout:15000,perMessageDeflate:false});
let me,state,phase,offset=0; const seen=new Map();
const send=m=>{if(ws.readyState===1)ws.send(JSON.stringify(m));};
ws.on('error',e=>{log('transport error',e.message);process.exit(2);});
ws.on('close',c=>{log('closed',c);if(phase!=='results')process.exit(3);});
ws.on('message',b=>{
  const m=JSON.parse(b);
  if(m.type==='error'){log('server error',m.reason);process.exit(4);}
  if(m.type==='welcome'){me=m;offset=m.now-performance.now();writeFileSync(dir+'/code',m.code);log('room open, edge',m.colo);}
  if(m.type==='pose'){
    const s=seen.get(m.slot)??{n:0,min:9,max:-9,stamped:0};
    s.n++;s.min=Math.min(s.min,m.progress);s.max=Math.max(s.max,m.progress);if('vx' in m)s.stamped++;seen.set(m.slot,s);
  }
  if(m.type==='state'){
    state=m;
    if(m.phase!==phase){phase=m.phase;log('phase',phase,'connected',m.connected.filter(Boolean).length);writeFileSync(dir+'/phase',phase);}
  }
});
setInterval(()=>send({type:'ping',id:Math.round(performance.now())}),4000);
const until=async(ok,s,what)=>{const end=performance.now()+s*1000;while(!ok()){if(performance.now()>end){log('gave up waiting for',what);process.exit(5);}await wait(20);}};
await until(()=>me,20,'the room');
await until(()=>phase==='loading',130,'the game to join');
send({type:'ready'});
await until(()=>phase==='racing',150,'the game to load the track');
const drivers=state.connected.length, start=performance.now(), LAP=Number(process.env.LAP??60);
for(let seq=1;phase==='racing';seq++){
  await wait(Math.max(0,start+seq*100-performance.now()));
  const progress=Math.min(1,(performance.now()-start)/1000/LAP);
  if(state.times[state.slot??me.slot]>0)continue;
  const [x,y,z]=center(progress);
  send({type:'pose',seq,x,y,z,pitch:0,yaw:0,roll:0,progress});
  if(performance.now()-start>200000)break;
}
await until(()=>phase==='results',40,'the results');
const mine=state.slot??me.slot, others=[...seen].map(([slot,s])=>({slot,updates:s.n,withSpeed:s.stamped,from:+s.min.toFixed(4),to:+s.max.toFixed(4)}));
log('results: times',state.times.join(','),'places',(state.places??[]).join(','),'my slot',mine);
log('what I saw of the game:',JSON.stringify(others));
const ok=drivers>=WANT&&others.length===drivers-1&&others.every(o=>o.updates>100&&o.to-o.from>0.003)&&state.times[mine]>0;
log(ok?'PASS joined, moved and settled':'FAIL'); ws.close(); process.exit(ok?0:1);

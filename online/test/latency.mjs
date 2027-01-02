// Small staging A/B. Real sockets, one clock, no codes or tokens in output.
//   node test/latency.mjs <host>[@ip] [...] [-n drivers] [-s seconds] [-o trace.json]
// Every host gets its own private room and all rooms run in the same window,
// so an arm cannot win just because the access network was quieter then.
import WebSocket from 'ws';
import {writeFileSync} from 'node:fs';
import {setTimeout as wait} from 'node:timers/promises';
import {center} from '../src/track.js';

const clock=()=>performance.now();
const args=process.argv.slice(2);
const opt=(k,d)=>{const i=args.indexOf(k);return i<0?d:args.splice(i,2)[1];};
const N=Number(opt('-n','2')),SECONDS=Number(opt('-s','30')),OUT=opt('-o',''),HZ=Number(opt('-hz','10'));
if(!args.length||N<2||N>8||SECONDS>90)throw Error('usage');
export const stats=a=>{
  if(!a.length)return {n:0};
  const s=[...a].sort((x,y)=>x-y),q=p=>Math.round(s[Math.max(0,Math.ceil(s.length*p)-1)]*10)/10;
  return {n:s.length,min:q(0),p50:q(.5),p95:q(.95),p99:q(.99),max:q(1)};
};
async function until(ok,ms=15000){
  const end=clock()+ms;
  while(!ok()){if(clock()>end)throw Error('timeout '+ok);await wait(5);}
}
const live=[];
async function open(host,path,code){
  const [name,ip]=host.split('@'),t=clock();
  const c={pings:new Map(),rtt:[],rx:0,tx:0,rxFrames:0,txFrames:0,got:[]};
  const ws=c.ws=new WebSocket(`wss://${name}/v2/${path}`,'nitrorift.v2',{perMessageDeflate:false,handshakeTimeout:12000,
    headers:code?{'X-Nitro-Room':code}:{},...(ip&&{lookup:(h,o,cb)=>{const f=ip.includes(':')?6:4;o.all?cb(null,[{address:ip,family:f}]):cb(null,ip,f);}})});
  live.push(ws);
  c.send=m=>{const d=JSON.stringify(m);c.tx+=d.length;c.txFrames++;ws.send(d);};
  ws.on('error',e=>{c.error=e.message;});
  ws.on('open',()=>{c.open=clock()-t;});
  ws.on('message',b=>{
    const now=clock(),m=JSON.parse(b);
    c.rx+=b.length;c.rxFrames++;
    if(m.type==='welcome'){c.w=m;c.welcome=now-t;}
    else if(m.type==='error')c.error=m.reason;
    else if(m.type==='state')c.state=m;
    else if(m.type==='pong'&&c.pings.has(m.id)){const s=c.pings.get(m.id);c.pings.delete(m.id);if(m.id>0)c.rtt.push([s,m.now,now]);}
    else if(m.type==='pose')c.got.push([m.slot,m.seq,m.now,now,m.age]);
  });
  await until(()=>c.w||c.error);
  if(!c.w)throw Error(name+' '+c.error);
  return c;
}
async function arm(host){
  const first=await open(host,'create');
  const field=[first,...await Promise.all(Array.from({length:N-1},()=>open(host,'join',first.w.code)))];
  const beat=setInterval(()=>{for(const c of field)if(c.ws.readyState===1){c.pings.set(-1,0);c.send({type:'ping',id:-1});}},4000);
  await until(()=>field.every(c=>c.state?.phase==='loading'),40000);
  for(const c of field)c.send({type:'ready'});
  await until(()=>field.every(c=>c.state?.phase==='racing'),20000);
  clearInterval(beat);
  return {host,field};
}
const summarize=({host,field,sent})=>{
  // Clock offset from the shortest round trip. Up/down then split at the room stamp.
  const relay=[],rtt=[],up=[],down=[],age=[];
  for(const c of field){
    c.rtt.forEach(([s,,r])=>rtt.push(r-s));
    const [s,m,r]=c.rtt.reduce((a,b)=>b[2]-b[0]<a[2]-a[0]?b:a);
    c.offset=m-(s+r)/2;
  }
  const offset=field.map(c=>c.offset).sort((a,b)=>a-b)[field.length>>1];
  for(const c of field)for(const [slot,seq,now,r,stamp] of c.got){
    if(stamp!==undefined)age.push(stamp);
    const s=sent.get(slot+':'+seq);if(s===undefined)continue;
    relay.push(r-s);up.push(now-offset-s);down.push(r+offset-now);
  }
  const secs=field[0].secs;
  return {host,edges:field.map(c=>c.w.colo).join(','),region:field[0].w.region,openMs:field.map(c=>Math.round(c.welcome)),
    rtt:stats(rtt),relay:stats(relay),up:stats(up),down:stats(down),stampAge:stats(age),expected:sent.size*(N-1),
    perDriver:{upBps:Math.round(field[0].tx*8/secs),downBps:Math.round(field[0].rx*8/secs),downFrames:Math.round(field[0].rxFrames/secs)}};
};
try{
  const arms=[];
  for(const r of await Promise.allSettled(args.map(arm)))r.status==='fulfilled'?arms.push(r.value):console.error('arm failed',r.reason.message);
  const start=clock(),steps=SECONDS*HZ;
  let lag=0;
  for(const a of arms){a.sent=new Map();for(const c of a.field){c.rx=c.tx=c.rxFrames=c.txFrames=0;c.got=[];}}
  for(let i=0;i<steps;i++){
    await wait(Math.max(0,start+i*1000/HZ-clock()));
    lag=Math.max(lag,clock()-start-i*1000/HZ);
    const progress=i/steps*Math.min(.95,SECONDS*.0085),[x,y,z]=center(progress);
    for(const a of arms)for(const c of a.field){
      if(c.ws.readyState!==1)continue;
      const slot=c.state.slot??c.w.slot;
      if(i%5===0){c.pings.set(i+1,clock());c.send({type:'ping',id:i+1});}
      a.sent.set(slot+':'+i,clock());
      // The same optional motion stamp the game sends, for honest byte counts.
      const best=c.rtt.reduce((p,q)=>!p||q[2]-q[0]<p[2]-p[0]?q:p,null);
      const at=best?Math.round(clock()+best[1]-(best[0]+best[2])/2):Date.now();
      c.send({type:'pose',seq:i,at,vx:4500,vy:-120,vz:15,x:+x.toFixed(1),y:+y.toFixed(1),z:+z.toFixed(1),pitch:0,yaw:0,roll:0,progress:+progress.toFixed(7)});
    }
  }
  const secs=(clock()-start)/1000;
  await wait(1500);
  for(const a of arms){for(const c of a.field)c.secs=secs;console.log(JSON.stringify({...summarize(a),senderLag:Math.round(lag),errors:a.field.map(c=>c.error).filter(Boolean)}));}
  if(OUT)writeFileSync(OUT,JSON.stringify(arms.map(a=>({host:a.host,sent:Object.fromEntries(a.sent),clients:a.field.map(c=>({slot:c.state.slot,offset:c.offset,rtt:c.rtt,got:c.got}))}))));
}finally{for(const w of live)w.terminate();}

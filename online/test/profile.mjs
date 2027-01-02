// Only anonymous, rate-limited staging rooms. No arbitrary host, room code or token output.
import WebSocket from 'ws';
import assert from 'node:assert/strict';
import {once} from 'node:events';
import {setTimeout as sleep} from 'node:timers/promises';
import {center} from '../src/track.js';

const base='wss://nitro-rift-races-stage.chiragmgg.workers.dev/v1/';
const clock=()=>performance.now();
const live=new Set();
const quantile=(samples,q)=>[...samples].sort((a,b)=>a-b)[Math.ceil(q*samples.length)-1];
const metrics=s=>({n:s.length,min:Math.min(...s),p50:quantile(s,.5),p95:quantile(s,.95),max:Math.max(...s)});
async function open(path,codeValue) {
  const t=clock(), info={}, inbox=[];
  const socket=new WebSocket(base+path,'nitrorift.v1',{
    headers:codeValue ? {'X-Nitro-Room':codeValue} : {},
    handshakeTimeout:10000,perMessageDeflate:false,
    finishRequest(req) {
      req.on('socket',s=>{
        let lookup=t;
        s.once('lookup',()=>{lookup=clock()});
        s.once('connect',()=>{ info.tcp=Math.round(clock()-lookup); });
        s.once('secureConnect',()=>{info.tlsFromStart=Math.round(clock()-t);});
      });
      req.end();
    }
  });
  live.add(socket);
  socket.on('error',()=>{});
  socket.on('message',data=>inbox.push({...JSON.parse(data),received:clock()}));
  await once(socket,'open',{signal:AbortSignal.timeout(11000)});
  info.upgrade=Math.round(clock()-t);
  async function next(type,match=()=>true) {
    const until=clock()+13000;
    while(clock()<until){
      const i=inbox.findIndex(m=>m.type===type&&match(m));
      if(i>=0)return inbox.splice(i,1)[0];
      if(socket.readyState!==1)break;
      await sleep(4);
    }
    throw Error('Missing '+type);
  }
  const {code,colo,region,diagnostics}=await next('welcome');
  Object.assign(info,{colo,region,diagnostics});
  return {socket,code,info,next,send:m=>socket.send(JSON.stringify(m))};
}
async function races(policy){
  const a=await open('create'+(policy?'?probe='+policy:''));
  const b=await open('join'+(policy?'?probe=join':''),a.code);
  await Promise.all([a,b].map(c=>c.next('state',m=>m.phase==='loading')));
  const results=await Promise.all([a,b].map(async c=>{
    const samples=[];
    for(let id=1;id<=9;id++){
      const t=clock();
      c.send({type:'ping',id});
      samples.push(Math.round((await c.next('pong',m=>m.id===id)).received-t));
      await sleep(120);
    }
    return {...c.info,rtt:metrics(samples),samples};
  }));
  for(const c of [a,b])c.send({type:'ready'});
  await Promise.all([a,b].map(c=>c.next('state',m=>m.phase==='racing')));
  const delay=[[],[]];
  for(let i=0;i<18;i++){
    const progress=i/1000,[x,y,z]=center(progress);
    const pose={type:'pose',seq:i+1,progress,x,y,z,yaw:0,roll:0,pitch:0};
    const t=clock();
    a.send(pose);b.send(pose);
    await Promise.all([b,a].map(async(c,j)=>{
      const m=await c.next('pose',m=>m.seq===pose.seq);
      delay[j].push(Math.round(m.received-t));
    }));
    await sleep(105);
  }
  console.log(JSON.stringify({policy:policy||'original',clients:results,relay:delay.map(metrics)}));
  a.send({type:'leave'});
  await b.next('state',m=>m.phase==='results');
}
for(const policy of process.argv.slice(2).length?process.argv.slice(2):['']){
  assert.ok(['','auto','geo'].includes(policy));
  try { await races(policy); }
  finally {for(const s of live)s.terminate();live.clear();}
}

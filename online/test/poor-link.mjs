// A single local game session. Node 24, no Worker deployment or external socket.
// Use the real room handler, with in-memory storage, sockets and alarm adapters.
import {WebSocketServer} from 'ws';
import {registerHooks} from 'node:module';
import {randomUUID,timingSafeEqual} from 'node:crypto';
import {writeFileSync} from 'node:fs';
import assert from 'node:assert/strict';
import {grid,addDriver} from '../src/grid.js';
import {center} from '../src/track.js';

const stub='data:text/javascript,'+encodeURIComponent(
  'export class DurableObject {constructor(ctx,env){this.ctx=ctx;this.env=env;}}');
const hooks=registerHooks({resolve(id,ctx,next){
  return id==='cloudflare:workers'?{shortCircuit:true,url:stub}:next(id,ctx);
}});
const {Room}=await import('../src/index.js');
hooks.deregister();
crypto.subtle.timingSafeEqual ??= timingSafeEqual;
const pool=process.env.NITRO_TEST_POOL;
assert.ok(/^\d{8}$/.test(pool));
const sockets=new Set(),records=new Map();
let alarm;
const ctx={
  storage:{kv:{get:k=>records.get(k),put:(k,v)=>records.set(k,structuredClone(v)),delete:k=>records.delete(k)},
    setAlarm:async at=>{
      clearTimeout(alarm);alarm=setTimeout(()=>room.alarm(),Math.max(1,at-Date.now()));
    }},
  waitUntil:p=>p.catch(e=>{throw e;}),getWebSockets:()=>[...sockets]
};
const room=new Room(ctx,{});
const counters={lost:0,stalled:0,resumed:0,posesIn:0,posesOut:0};
const now=()=>Date.now();
const elapsed=()=>room.r?.startAt?now()-room.r.startAt:-1;
const peers=[];
let firstStart=0,cut=false,completed=false,idle=false;
const returns=[];
// Ordered TCP-like delivery independently in each direction. Loss here is
// deliberate application pose omission. Never drop a control or finish frame.
function link(){
  let last=0,i=0;
  const queue=[];
  function drain(){
    while(queue.length && queue[0].due<=now())queue.shift().deliver();
    if(queue.length)setTimeout(drain,Math.max(1,queue[0].due-now()));
  }
  return (raw,deliver)=>{
    const t=elapsed(),m=JSON.parse(raw);
    const pose=m.type==='pose'&&m.progress<1;
    if(t>=30000&&t<45000&&pose&&(m.seq+(m.slot??0)%3)%5===0){
      counters.lost++;return;
    }
    let delay=t<0 && (m.type==='pong'||m.type==='ping') ? 600 : 20;
    if(t>=10000&&t<30000) delay=60+((++i*137)%191);
    if(t>=45000&&t<60000&&t%5000<1100){
      delay+=1100-t%5000;counters.stalled++;
    }
    if(t>=92000&&t<100000)delay+=Math.ceil(t/(1000/15))*(1000/15)-t;
    const at=now();
    last=Math.max(last,at+delay);
    queue.push({due:last,deliver});
    if(queue.length===1)setTimeout(drain,Math.max(1,last-at));
  };
}
function socket(send,close){
  let attachment;
  const s={readyState:1,send,close,serializeAttachment:a=>{attachment=structuredClone(a);},
    deserializeAttachment:()=>structuredClone(attachment)};
  sockets.add(s);
  return s;
}
function register(s,slot){
  const a={id:randomUUID(),seen:now(),slot,allow:10,colo:'LAB'};
  if(slot===null){s.serializeAttachment(a);room.schedule(now());return;}
  assert.equal(addDriver(room.r,a.id,randomUUID(),now()),slot);
  room.welcome(s,a,now());
}
function submit(s,m){room.webSocketMessage(s,JSON.stringify(m));}
function createField(s){
  room.r=grid('00000001','auto',now(),false);
  register(s,0);
  for(let i=1;i<=7;i++){
    const bot={last:0,seq:0,heard:0,ready:false};
    bot.s=socket(raw=>{
      const m=JSON.parse(raw);
      if(m.type==='pose'&&m.slot===0)bot.heard++;
      if(m.type==='state'&&m.phase==='results')bot.result=m;
    },()=>{throw Error('scripted peer closed');});
    register(bot.s,i);peers.push(bot);
  }
}
const server=new WebSocketServer({host:'127.0.0.1',port:0,maxPayload:1024,perMessageDeflate:false,
  verifyClient:({req})=>{
    const origin=req.headers.origin;
    if(origin && !/^(?:https?:\/\/)?127\.0\.0\.1(?::[0-9]+)?$/.test(origin))return false;
    return req.headers['sec-websocket-protocol']==='nitrorift.v2' &&
      (req.url==='/v2/quick?pool='+pool ||
       (req.url==='/v2/resume' && room.r && req.headers['x-nitro-room']===room.r.code));
  }});
server.on('listening',()=>writeFileSync(process.argv[2],String(server.address().port),{flag:'wx'}));
let game;
server.on('connection',(ws,req)=>{
  const resume=req.url==='/v2/resume';
  if((resume&&(!room.r||elapsed()<63500))||(!resume&&room.r)){ws.close();return;}
  const up=link(),down=link();
  const s=socket(raw=>down(raw,()=>{
    if(ws.readyState!==1)return;
    const m=JSON.parse(raw);
    if(m.type==='pose')counters.posesOut++;
    if(m.type==='welcome'&&resume){
      assert.equal(m.slot,0);assert.equal(firstStart,room.r.startAt);
      counters.resumed++;returns.push(elapsed());
    }
    if(m.type==='error'&&m.reason==='idle')idle=true;
    ws.send(raw);
    if(m.type==='state'&&m.phase==='results'&&!completed){
      completed=true;
      assert.ok(cut&&idle&&counters.resumed===2&&counters.lost&&counters.stalled);
      assert.ok(m.times.every(t=>t>0));
      for(const bot of peers) {
        assert.ok(bot.heard>0);assert.deepEqual(bot.result.times,m.times);
        assert.deepEqual(bot.result.places,m.places);
      }
      console.log(JSON.stringify({times:m.times,places:m.places,winner:m.winner,counters,returns,idle}));
      setTimeout(()=>process.exit(0),2000);
    }
  }),()=>setTimeout(()=>ws.close(),150));
  game={ws,s};
  ws.on('error',()=>ws.terminate());
  ws.on('close',()=>{
    s.readyState=3;sockets.delete(s);room.webSocketClose(s);
  });
  ws.on('message',buf=>{
    if(elapsed()>=68000&&elapsed()<89000)return; // upstream-only outage (room idle)
    const raw=buf.toString();
    up(raw,()=>{
      if(s.readyState!==1)return;
      if(JSON.parse(raw).type==='pose')counters.posesIn++;
      room.webSocketMessage(s,raw);
    });
  });
  if(resume)register(s,null);else createField(s);
});
setInterval(()=>{
  if(!room.r||completed)return;
  const t=elapsed();
  if(t>=0&&!firstStart)firstStart=room.r.startAt;
  if(t>=60000&&!cut){cut=true;game.ws.terminate();}
  for(const [i,b] of peers.entries()){
    if(room.r.phase==='loading'&&!b.ready){
      b.ready=true;submit(b.s,{type:'ready'});
    }
    const finish=105000+600*i;
    if(now()-b.last<(t<0||room.r.times[i+1]!==0?4000:100))continue;
    b.last=now();
    if(t<0||room.r.times[i+1]!==0){submit(b.s,{type:'ping',id:i});continue;}
    const progress=Math.min(1,t/finish),[x,y,z]=center(progress);
    const [x2,y2]=center(Math.min(1,progress+.0002));
    submit(b.s,{type:'pose',seq:++b.seq,x,y,z,pitch:0,yaw:Math.atan2(y2-y,x2-x)*180/Math.PI,roll:0,progress});
  }
},20);
setTimeout(()=>{throw Error('fixture timed out');},250000);

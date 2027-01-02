import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {PHOTO_MS, abandonedQuick, unconfirmedFinish, fresh,seat,state,begin,advance,acceptPose,motion,REJOIN} from '../src/race.js';
import {center,onCourse} from '../src/track.js';

function race() {
  const r=fresh("12345678","apac",0);
  seat(r,"a","secret-a",10);
  seat(r,"b","secret-b",20);
  r.ready=[true,true];
  begin(r,50);
  advance(r,r.startAt);
  return r;
}
function pose(seq,progress) {
  const [x,y,z]=center(progress);
  return {seq,x,y,z,pitch:0,roll:0,yaw:0,progress};
}

test('control points remain aligned with the original game',()=>{
  const cpp=readFileSync(new URL('../../Game/Source/NeonApex/Private/ApexTrackLayouts.cpp',import.meta.url),'utf8');
  const expected=Array.from(cpp.split('L.Points = {')[1].split('};')[0].matchAll(/P\(\s*([.\d-]+),\s*([.\d-]+),\s*([.\d-]+),/g),m=>m.slice(1).map(Number));
  const js=readFileSync(new URL('../src/track.js',import.meta.url),'utf8');
  assert.deepEqual(JSON.parse(js.split('const points = ')[1].split(';')[0].replace(',\n]',']')),expected);
});

test('two slots, both ready, simultaneous countdown, no token disclosures',()=>{
  const r=fresh("12345678","apac",0);
  assert.equal(seat(r,'1','TOP_SECRET',0),0);
  assert.equal(r.phase,'waiting');
  assert.equal(seat(r,'2','OTHER_SECRET',20),1);
  assert.equal(seat(r,'3','EXTRA',50),-1);
  assert.equal(r.phase,'loading');
  r.ready[0]=true;
  assert.equal(begin(r,200),false);
  r.ready[1]=true;
  assert.equal(begin(r,240),true);
  assert.equal(r.startAt,6240);
  assert.equal(acceptPose(r,0,pose(1,0),6230),undefined);
  advance(r,6240);
  assert.equal(r.phase,'racing');
  assert.ok(!JSON.stringify(state(r,6300)).includes('SECRET'));
});

test('invalid pose, stale frame, impossible sprint and rival identity rejected',()=>{
  const r=race(), now=r.startAt;
  const valid=pose(0,0);
  for (const bad of [{progress:'0'},{x:Infinity},{seq:-1},{y:NaN},{pitch:361},{progress:-1},{progress:1.1}])
    assert.equal(acceptPose(r,0,{...valid,...bad},now),undefined);
  const forwarded=acceptPose(r,0,{...valid,slot:1,winner:1,extra:'SENSITIVE'},now);
  assert.equal(forwarded.slot,0);
  assert.equal(forwarded.extra,undefined);
  assert.equal(acceptPose(r,0,valid,now+200),undefined);
  assert.equal(acceptPose(r,0,pose(1,.5),now+500),undefined);
  assert.equal(acceptPose(r,0,pose(2,1),now+60000),undefined);
  assert.equal(r.players[1].sample,null);
  assert.equal(r.winner,-1);
});

test('a legitimate car can reverse or reset, return to course, and finish once',()=>{
  const r=race(), now=r.startAt;
  for(let i=0;i<400;i++) {
    const progress=i/1000;
    assert.ok(acceptPose(r,0,pose(i,progress),now+i*100));
  }
  assert.ok(onCourse({...pose(1,.45),y:114000}));
  assert.ok(acceptPose(r,0,pose(400,.35),now+40000));
  assert.ok(acceptPose(r,0,pose(401,.349),now+40100));
  for(let i=350;i<=1000;i++)
    assert.ok(acceptPose(r,0,pose(i+52,i/1000),now+(i+52)*100));
  advance(r,now+105200+PHOTO_MS);
  assert.equal(r.phase,'results');
  assert.deepEqual(r.times,[105200,-1]);
  assert.equal(r.winner,0);
  assert.equal(acceptPose(r,1,pose(5000,1),now+105201),undefined);
  assert.equal(advance(r,now+165200+PHOTO_MS),'timeout');
});

test('no early victory from banking progress every tick or forging finish position',()=>{
  const r=race(), now=r.startAt;
  for(let i=0;i<=100;i++) acceptPose(r,0,pose(i,i/100),now+i*50);
  assert.ok(r.players[0].sample.progress<.18);
  assert.equal(r.winner,-1);
  assert.ok(!onCourse({...pose(1,1),y:5001}));
  assert.ok(!onCourse({...pose(1,.5),x:0,y:0}));
});

test('pending disconnect, resume window, race timeout and cancelled lobby',()=>{
  let r=race(), now=r.startAt;
  const p=r.players[0];
  p.connection=null;
  p.absentUntil=now+REJOIN;
  advance(r,now+REJOIN-1);
  assert.equal(r.phase,'racing');
  advance(r,now+REJOIN);
  assert.equal(r.winner,1);
  r=race(); advance(r,r.deadline);
  advance(r,now+105200+PHOTO_MS);
  assert.equal(r.phase,'results');
  assert.equal(r.winner,-1);
  r=fresh('12345678','apac',0); seat(r,'a','a',0);
  assert.equal(advance(r,120000),'timeout');
});

test('the two actual grid positions work and a late reconnect may cross the finish line',()=>{
  const r=race(), now=r.startAt;
  for(const slot of [0,1]) {
    assert.ok(acceptPose(r,slot,{...pose(0,0),x:-900,y:slot?484:-484,z:305},now));
    for(let i=1;i<=85;i++) assert.ok(acceptPose(r,slot,pose(i,i/100),now+1000*i));
  }
  assert.ok(acceptPose(r,1,pose(86,1),now+100000));
  advance(r,now+100000+PHOTO_MS);
  assert.deepEqual(r.times,[-1,100000]);
});

test('a late start-to-finish jump cannot replace observed driving',()=>{
  const r=race(), now=r.startAt;
  assert.ok(acceptPose(r,0,pose(0,0),now));
  assert.ok(acceptPose(r,0,pose(1,.97),now+50000));
  assert.equal(acceptPose(r,0,pose(2,1),now+60000),undefined);
  assert.equal(r.phase,'racing');
});

test('skip abandoned Quick seats without consuming private reservations',()=>{
  const r=fresh('12345678','auto',0);
  seat(r,'A','secret',0);
  assert.equal(abandonedQuick(r,'quick'),false);
  r.players[0].connection=null;
  assert.ok(abandonedQuick(r,'quick'));
  assert.equal(abandonedQuick(r,'join'),false);
});

test('late alarms resolve earliest disconnect, simultaneous expiry is a draw',()=>{
  for(const gap of [-2000,0,2000]){
    const r=race(), now=r.startAt+40000;
    for(const [i,p] of r.players.entries()){
      p.connection=null; p.absentUntil=now+i*gap;
    }
    advance(r,now+5000);
    assert.equal(r.winner,gap===0?-1:gap>0?1:0);
  }
});

test('only validated laps inside the server window tie, retransmit cannot move the time',()=>{
  for(const lag of [0,PHOTO_MS-1,PHOTO_MS,PHOTO_MS+1]) {
    const r=race(), t=r.startAt+100000;
    for(let i=0;i<100;i++)for(const s of [0,1])assert.ok(acceptPose(r,s,pose(i,i/100),r.startAt+1000*i));
    assert.ok(acceptPose(r,0,pose(100,1),t));
    assert.equal(acceptPose(r,0,pose(101,1),t+1),undefined);
    assert.equal(r.phase,'racing');
    advance(r,t+lag);
    acceptPose(r,1,pose(100,1),t+lag);
    assert.equal(r.phase,'results');
    assert.equal(r.winner,lag<PHOTO_MS?-1:0);
    assert.deepEqual(r.times,[100000,lag<PHOTO_MS?100000+lag:-1]);
  }
});

test('unprovable frozen finish settles as a loss without relaxing course evidence',()=>{
  const r=race(), now=r.startAt+100000;
  for(let i=0;i<=25;i++) {
    const m=pose(i,1);
    assert.equal(acceptPose(r,0,m,now+100*i),undefined);
    assert.equal(unconfirmedFinish(r,0,m,now+100*i),i===25);
  }
  assert.equal(r.winner,1);
  assert.equal(state(r,now+2500).invalid,0);
});

import {localWindow} from '../src/routing.js';
test('region preference is immediate nearby and never strands another region',()=>{
  const host={region:'auto:apac',created:700};
  assert.equal(localWindow(host,'auto:apac',800,true),0);
  assert.equal(localWindow(host,'auto:weur',800,true),1900);
  assert.equal(localWindow(host,'auto:weur',900,false),0);
  assert.equal(localWindow(host,'auto:weur',2700,true),0);
  assert.equal(localWindow(host,'auto:weur',1,true),2000);
});

test('v1 closing a confirmed seat cannot truncate the photo window',()=>{
  const r=race(), t=r.startAt;
  for(let i=0;i<50;i++)for(const s of [0,1])assert.ok(acceptPose(r,s,pose(i,i/50),t+i*1000));
  acceptPose(r,0,pose(50,1),t+50000);
  r.players[0].connection=null;
  r.players[0].absentUntil=0;
  advance(r,t+50100);
  assert.ok(acceptPose(r,1,pose(50,1),t+50100));
  assert.equal(r.phase,'results');
  assert.deepEqual(r.times,[50000,50100]);
  assert.equal(r.winner,-1);
});

test('motion stamps are bounded, optional and never affect validation',()=>{
  const T=1e12;
  const m={at:T-60,vx:4500.4,vy:-20,vz:3};
  assert.deepEqual(motion(m,undefined,T),{age:60,vx:4500,vy:-20,vz:3});
  assert.equal(motion({...m,at:T+5000},undefined,T).age,0);
  assert.equal(motion({...m,at:0},undefined,T).age,1000);
  // Capture time never runs backwards relative to the previous sample.
  assert.equal(motion({...m,at:T-400},{now:T-100,age:50},T).age,150);
  for(const bad of [{},{at:T},{...m,vx:NaN},{...m,vy:'1'},{...m,vz:1e9},{...m,at:null}])
    assert.equal(motion(bad,undefined,T),undefined);
  // The same drive gives the same verdicts, credit and time with any stamp.
  const run=extra=>{
    const r=fresh('12345678','auto',T,false);
    seat(r,'a','t',T);seat(r,'b','u',T);
    r.phase='racing';r.startAt=T;r.deadline=T+600000;
    const seen=[];
    for(let i=1;i<=400;i++){
      const progress=i/400,[x,y,z]=center(progress);
      const out=acceptPose(r,0,{seq:i,x,y,z,pitch:0,yaw:0,roll:0,progress,...extra(i)},T+i*100);
      seen.push(Boolean(out),r.players[0].sample?.credit);
    }
    return {seen,times:r.times};
  };
  const plain=run(()=>({}));
  assert.ok(plain.times[0]>0);
  assert.deepEqual(run(i=>({at:T+i*100-80,vx:4500,vy:0,vz:0})),plain);
  assert.deepEqual(run(i=>({at:9e15,vx:-20000,vy:20000,vz:0})),plain);
});

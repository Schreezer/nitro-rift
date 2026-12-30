import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fresh,seat,state,begin,advance,acceptPose,REJOIN} from '../src/race.js';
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
  assert.equal(r.phase,'results');
  assert.deepEqual(r.times,[105200,-1]);
  assert.equal(r.winner,0);
  assert.equal(acceptPose(r,1,pose(5000,1),now+105201),undefined);
  assert.equal(advance(r,now+165200),'timeout');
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
  assert.deepEqual(r.times,[-1,100000]);
});

test('a late start-to-finish jump cannot replace observed driving',()=>{
  const r=race(), now=r.startAt;
  assert.ok(acceptPose(r,0,pose(0,0),now));
  assert.ok(acceptPose(r,0,pose(1,.97),now+50000));
  assert.equal(acceptPose(r,0,pose(2,1),now+60000),undefined);
  assert.equal(r.phase,'racing');
});

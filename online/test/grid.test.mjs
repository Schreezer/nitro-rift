import test from 'node:test';
import assert from 'node:assert/strict';
import {grid,withdraw,lobby} from '../src/grid.js';
import {seat,begin,advance,state,acceptPose,unconfirmedFinish} from '../src/race.js';
import {center} from '../src/track.js';

function room(n,quick=true) {
  const r=grid('12345678','auto',0,quick);
  for(let i=0;i<n;i++) assert.equal(seat(r,'socket'+i,'secret'+i,i*10),i);
  return r;
}
function racing(n) {
  const r=room(n);
  if(r.lockAt) advance(r,r.lockAt);
  r.ready.fill(true);
  assert.ok(begin(r,30000));
  advance(r,r.startAt);
  return r;
}
function pose(seq,progress) {
  const [x,y,z]=center(progress);
  return {seq,x,y,z,pitch:0,roll:0,yaw:0,progress};
}
function finish(r,i,time) {
  for(let j=0;j<10;j++)assert.ok(acceptPose(r,i,pose(j,j/10),r.startAt+time*j/10));
  assert.ok(acceptPose(r,i,pose(10,1),r.startAt+time));
}
test('2–7 wait for a bounded window after driver two, 8 lock now, no ninth seat',()=>{
  for(const quick of [true,false])for(let n=2;n<=8;n++){
    const r=room(n,quick);
    if(n<8){
      assert.equal(r.lockAt,10+(quick?10000:25000));
      advance(r,r.lockAt-1);assert.equal(r.phase,'waiting');
      advance(r,r.lockAt);
    }
    assert.equal(r.phase,'loading');
    assert.equal(seat(r,'9','9',50000),-1);
    assert.equal(JSON.stringify(state(r,50000)).includes('secret'),false);
    r.ready.fill(true);r.ready[n-1]=false;
    assert.equal(begin(r,60000),false);
    r.ready[n-1]=true; assert.equal(begin(r,61000),true);
    assert.equal(r.startAt,67000);
  }
});
test('lobby compacts on leave only before lock and never starts solo',()=>{
  const r=room(3);
  withdraw(r,[1],'leave',100);
  assert.equal(r.players[1].token,'secret2');
  r.players[0].connection=null; r.players[0].absentUntil=31000;
  lobby(r,1000); assert.equal(r.lockAt,0);
  advance(r,31000); assert.equal(r.players.length,1);
  assert.equal(seat(r,'3','secret3',32000),1); assert.equal(r.lockAt,42000);
  advance(r,42000); assert.equal(r.phase,'loading');
  assert.equal(withdraw(r,[1],'leave',43000),'cancelled');
  assert.equal(advance(room(1),120000),'timeout');
});
test('readiness deadline drops only slow seats with a quorum',()=>{
  const r=room(8);r.ready[1]=r.ready[5]=true;
  advance(r,r.deadline); assert.equal(r.phase,'countdown');
  assert.deepEqual(r.times,[-1,0,-1,-1,-1,0,-1,-1]);
  assert.equal(advance(room(8),130000),'cancelled');
});
test('eight drivers get ordered, non-transitive groups, no overwritten times',()=>{
  const r=racing(8);
  for(const [i,t] of [[3,40000],[1,40179],[4,40180],[7,40200],[6,41000],[0,43000],[5,55000],[2,60000]]){
    finish(r,i,t);
    assert.equal(acceptPose(r,i,pose(11,1),r.startAt+t+1),undefined);
  }
  assert.equal(r.phase,'results');assert.equal(r.winner,-1);
  assert.deepEqual(r.places,[6,1,8,1,3,7,5,3]);
});
test('verified time survives a leave, timeout only marks unfinished drivers',()=>{
  const r=racing(4);finish(r,3,45000);withdraw(r,[3],'leave',r.startAt+45002);
  assert.equal(r.phase,'racing');advance(r,r.startAt+74999);assert.equal(r.phase,'racing');
  advance(r,r.startAt+75000);assert.equal(r.winner,3);
  assert.deepEqual(r.times,[-1,-1,-1,45000]);assert.deepEqual(r.places,[0,0,0,1]);
});
test('invalid frozen crossing and simultaneous forfeits do not end a field early',()=>{
  const r=racing(5), now=r.startAt+10000;
  unconfirmedFinish(r,2,pose(0,1),now);
  assert.equal(unconfirmedFinish(r,2,pose(1,1),now+2500),true);
  assert.equal(r.out[2],'invalid');assert.equal(r.phase,'racing');
  for(const i of [0,1]) {r.players[i].connection=null;r.players[i].absentUntil=now+30000;}
  advance(r,now+31000);assert.equal(r.phase,'racing');
  assert.equal(acceptPose(r,0,pose(0,0),now+31001),undefined);
  withdraw(r,[3],'leave',now+31002);
  assert.equal(r.winner,4);assert.equal(r.places[4],1);assert.equal(r.times[4],-1);
});
test('no winner when all expire together, legal resume keeps clock',()=>{
  const r=racing(4), t=r.startAt;
  for(const p of r.players){p.connection=null;p.absentUntil=t+30000;}
  const copy=structuredClone(r);
  advance(copy,t+31000); assert.equal(copy.winner,-1); assert.equal(copy.phase,'results');
  advance(r,t+29999);
  for(const p of r.players.slice(2)){p.connection='returned';p.absentUntil=0;}
  advance(r,t+30000);assert.equal(r.phase,'racing');assert.equal(r.startAt,t);
  assert.deepEqual(r.times,[-1,-1,0,0]);
});

import {nextTick,progressAt} from './cadence.mjs';
test('QA skips late ticks before and after the line and retries once per tick',()=>{
  const c={w:{slot:7},state:{times:Array(8).fill(0)}};
  const seq=nextTick(420,45000);
  assert.equal(seq,450);
  assert.ok(progressAt(c,seq,462)<1);
  const crossing=nextTick(seq+1,48000);
  assert.equal(crossing,480);
  assert.equal(progressAt(c,crossing,462),1);
  assert.equal(c.retries,undefined);
  assert.equal(progressAt(c,nextTick(crossing+1,51000),462),1);
  assert.equal(c.retries,1);
  c.state.times[7]=48000;
  assert.equal(progressAt(c,511,462),undefined);
});

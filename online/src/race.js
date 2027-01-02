import {PHOTO_MS,addDriver,advanceGrid,crossed,startGrid,withdraw} from './grid.js';
import {onCourse} from './track.js';

const STEP = 17000; // cm/s. Unranked plausibility budget, not a physics simulator.
const LAP = 565000;
const BURST = 7500;
// Do not rank packets closer together than the network uncertainty window.
// Only server-received, independently validated laps are eligible for a draw.
export {PHOTO_MS};
export const REJOIN = 30000;

export function fresh(code,region,now) {
  return {
    code, region, phase:'waiting', startAt:0, deadline:now+120000, winner:-1,
    times:[0,0], ready:[false,false], players:[null,null]
  };
}

export function state(r,now) {
  const {phase,startAt,ready,times,winner} = r;
  return { type:'state', phase, now, startAt, ready, times, winner, invalid:r.invalid ?? -1,
    ...(r.places && {places:r.places,out:r.out,lockAt:r.lockAt,deadline:r.deadline}),
    connected:r.players.map(p => Boolean(p?.connection)) };
}

export function abandonedQuick(r,mode) {
  return mode==='quick' && r.phase==='waiting' && !!r.players[0] && !r.players.some(p=>p?.connection);
}

export function seat(r,connection,token,now) {
  if (r.places) return addDriver(r,connection,token,now);
  if (r.phase !== 'waiting') return -1;
  const slot = r.players[0] ? 1 : 0;
  r.players[slot] = { token,connection,absentUntil:0,sample:null };
  if (slot===1) {
    r.phase='loading';
    r.deadline=now+120000;
  }
  return slot;
}

export function begin(r,now) {
  if (r.places) return startGrid(r,now);
  if (r.phase !== 'loading' || !r.ready.every(Boolean) || !r.players.every(p=>p?.connection))
    return false;
  r.phase='countdown';
  r.startAt=now+6000;
  r.deadline=r.startAt+600000;
  return true;
}

export function end(r,winner,now) {
  if (r.phase==='results') return;
  if (r.times.some(t=>t>0)) {
    winner=r.times.every(t=>t>0) ? -1 : r.times.findIndex(t=>t>0);
  }
  r.phase='results';
  r.winner=winner;
  r.deadline=now+60000;
  r.times=r.times.map(t=>t || -1);
}

// Called before every input and alarm, including resume. A late timer cannot
// move the starting gun or allow a victory after the race timeout.
export function advance(r,now) {
  if (r.places) return advanceGrid(r,now);
  if (r.phase==='results') return now>=r.deadline ? 'timeout' : undefined;
  const expires=r.players.map((p,i)=>p && !p.connection && r.times[i]===0 ? p.absentUntil : Infinity);
  const first=Math.min(...expires);
  // An alarm can be delayed past both deadlines. Always settle the earliest event.
  if (now >= Math.min(first,r.deadline,r.photoUntil ?? Infinity)) {
    if (!r.startAt) return first<r.deadline ? 'cancelled' : 'timeout';
    const lost=first<r.deadline && expires[0]!==expires[1];
    end(r,lost ? (expires[0]<expires[1]?1:0) : -1,now);
  } else if (r.phase==='countdown' && now>=r.startAt) r.phase='racing';
}

// Optional motion stamp for smoother rivals. Capture time is the sender's
// estimate of this clock, so bound it: never in the future, never earlier than
// its previous sample, never over a second old. Nothing here reaches the
// distance budget, checkpoints, elapsed time or places.
const MAX_AGE=1000, MAX_V=20000;
export function motion(m,prev,now) {
  const {at,vx,vy,vz}=m;
  if (![at,vx,vy,vz].every(Number.isFinite) || Math.max(Math.abs(vx),Math.abs(vy),Math.abs(vz))>MAX_V) return;
  const earliest=Math.max(now-MAX_AGE,prev?.age===undefined ? -Infinity : prev.now-prev.age);
  return {age:Math.round(now-Math.min(now,Math.max(earliest,at))),vx:Math.round(vx),vy:Math.round(vy),vz:Math.round(vz)};
}

// Absolute server elapsed time plus a replenishing distance budget. A burst
// allowance is spent once, never added on every client frame. Reverse movement
// and checkpoint resets may lose distance but cannot add forward credit.
export function acceptPose(r,slot,m,now) {
  if (r.phase!=='racing' || r.times[slot]!==0 || now<r.startAt || now>=r.deadline || now>=r.photoUntil) return;
  const p=r.players[slot];
  const {seq,x,y,z,pitch,yaw,roll,progress}=m;
  if (![x,y,z,pitch,yaw,roll,progress].every(Number.isFinite)
      || !Number.isSafeInteger(seq) || seq<0 || seq<= (p.sample?.seq ?? -1)
      || Math.max(Math.abs(pitch),Math.abs(yaw),Math.abs(roll))>360
      || progress<0 || progress>1 || !onCourse(m)) return;
  const prev=p.sample ?? {x:-900,y:0,z:250,now:r.startAt,progress:0,credit:BURST};
  const elapsed=Math.max(0,now-prev.now);
  const credit=prev.credit+STEP*elapsed/1000;
  const delta=(progress-prev.progress)*LAP;
  const distance=Math.hypot(x-prev.x,y-prev.y,z-prev.z);
  const reset=delta < -2000 && distance <= -delta+BURST;
  const cost=reset ? 0 : Math.max(delta,distance);
  if (cost>credit || progress*LAP > BURST+STEP*(now-r.startAt)/1000) return;
  // Retain route evidence through hibernation and short reconnects. A
  // late finish packet need not have a sample immediately before the line,
  // but a driver cannot sit on the grid and transmit a finish after 33s.
  const sectors=prev.sectors ?? 0;
  const observed=sectors.toString(2).replaceAll('0','').length;
  if (progress===1 && (observed<4 || now-r.startAt<33000)) return;
  const out={type:'pose',slot,seq,x,y,z,pitch,yaw,roll,progress,now,...motion(m,p.sample,now)};
  p.sample={...out,sectors:sectors | (1 << Math.floor(progress*10)),credit:Math.min(BURST,credit-cost)};
  if (progress===1) {
    r.times[slot]=now-r.startAt;
    if (r.places) crossed(r,now);
    else if (r.photoUntil) end(r,-1,now);
    else r.photoUntil=now+PHOTO_MS;
  }
  return out;
}

// The native client holds a frozen crossing pose. A lost course history cannot
// be recovered by resending it. Give transient ordering/budget gaps time first.
export function unconfirmedFinish(r,slot,m,now) {
  if (r.phase!=='racing' || r.times[slot]!==0) return false;
  const p=r.players[slot];
  if (m.progress!==1) { delete p.rejectedSince; return false; }
  p.rejectedSince ??= now;
  if (now-p.rejectedSince<2500) return false;
  if (r.places) {
    withdraw(r,[slot],'invalid',now);
    return true;
  }
  r.invalid=slot;
  end(r,1-slot,now);
  return true;
}

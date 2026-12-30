import {onCourse} from './track.js';

const STEP = 17000; // cm/s. Unranked plausibility budget, not a physics simulator.
const LAP = 565000;
const BURST = 7500;
export const REJOIN = 30000;

export function fresh(code,region,now) {
  return {
    code, region, phase:'waiting', startAt:0, deadline:now+120000, winner:-1,
    times:[0,0], ready:[false,false], players:[null,null]
  };
}

export function state(r,now) {
  const {phase,startAt,ready,times,winner} = r;
  return { type:'state', phase, now, startAt, ready, times, winner,
    connected:r.players.map(p => Boolean(p?.connection)) };
}

export function seat(r,connection,token,now) {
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
  if (r.phase !== 'loading' || !r.ready.every(Boolean) || !r.players.every(p=>p?.connection))
    return false;
  r.phase='countdown';
  r.startAt=now+6000;
  r.deadline=r.startAt+600000;
  return true;
}

export function end(r,winner,now) {
  if (r.phase==='results') return;
  r.phase='results';
  r.winner=winner;
  r.deadline=now+60000;
  r.times=r.times.map(t=>t || -1);
}

// Called before every input and alarm, including resume. A late timer cannot
// move the starting gun or allow a victory after the race timeout.
export function advance(r,now) {
  if (now >= r.deadline) {
    if (r.startAt && r.phase!=='results') end(r,-1,now);
    else return 'timeout';
  }
  if (r.phase==='results') return;
  const gone=r.players.map(p=>p && !p.connection && now>=p.absentUntil);
  if (gone.some(Boolean)) {
    if (!r.startAt) return 'cancelled';
    end(r,gone.every(Boolean) ? -1 : gone[0] ? 1 : 0,now);
  } else if (r.phase==='countdown' && now>=r.startAt) r.phase='racing';
}

// Absolute server elapsed time plus a replenishing distance budget. A burst
// allowance is spent once, never added on every client frame. Reverse movement
// and checkpoint resets may lose distance but cannot add forward credit.
export function acceptPose(r,slot,m,now) {
  if (r.phase!=='racing' || now<r.startAt || now>=r.deadline) return;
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
  const out={type:'pose',slot,seq,x,y,z,pitch,yaw,roll,progress,now};
  p.sample={...out,sectors:sectors | (1 << Math.floor(progress*10)),credit:Math.min(BURST,credit-cost)};
  if (progress===1) {
    r.times[slot]=now-r.startAt;
    end(r,slot,now);
  }
  return out;
}

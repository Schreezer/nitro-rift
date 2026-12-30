// v2 seats are compacted only in the lobby. Once the grid locks, the index
// is immutable, including through forfeits, hibernation and reconnects.
export const MAX_DRIVERS=8;
export const PHOTO_MS=180;
export const FINISH_WINDOW=30000;

export function grid(code,region,now,quick) {
  return {code,region,quick,phase:'waiting',deadline:now+120000,startAt:0,lockAt:0,
    players:[],times:[],ready:[],places:[],out:[],winner:-1,rev:0};
}
const seats=r=>r.players.map((_,i)=>i);
const active=r=>seats(r).filter(i=>r.times[i]===0);
const connected=r=>active(r).filter(i=>r.players[i].connection);
export function lobby(r,now) {
  if (r.phase!=='waiting') return;
  if (connected(r).length<2) { r.lockAt=0; return; }
  r.lockAt ||= Math.min(r.deadline,now+(r.quick?10000:25000));
  if (now>=r.lockAt || connected(r).length===MAX_DRIVERS) {
    r.phase='loading';
    r.lockAt=0;
    r.deadline=now+120000;
    r.rev++;
  }
}
export function addDriver(r,connection,token,now) {
  if (r.phase!=='waiting'||r.players.length>=MAX_DRIVERS) return -1;
  const slot=r.players.length;
  r.players.push({token,connection,absentUntil:0,sample:null});
  r.times.push(0); r.places.push(0); r.out.push(''); r.ready.push(false);
  lobby(r,now);
  return slot;
}
export function startGrid(r,now) {
  if (r.phase!=='loading' || active(r).length<2 ||
      !active(r).every(i=>r.ready[i]&&r.players[i].connection)) return false;
  r.phase='countdown';
  r.startAt=now+6000;
  r.deadline=r.startAt+600000;
  r.rev++;
  return true;
}
function rank(r) {
  const order=seats(r).filter(i=>r.times[i]>0).sort((i,j)=>r.times[i]-r.times[j]);
  let anchor=-Infinity, place=0;
  for (const [index,i] of order.entries()) {
    // Compare with the first finisher in the group, not a chain of near misses.
    if (r.times[i]-anchor>=PHOTO_MS) {anchor=r.times[i];place=index+1;}
    r.places[i]=place;
  }
  return order.length;
}
function settle(r,now,expired=false) {
  const count=rank(r), left=active(r);
  if (!expired && left.length && (count || left.length>1)) return;
  if (!expired && !count && left.length===1) r.places[left[0]]=1;
  const leaders=seats(r).filter(i=>r.places[i]===1);
  r.winner=leaders.length===1 ? leaders[0] : -1;
  for (const i of left) {
    r.times[i]=-1;
    r.out[i]=r.winner===i?'last':'timeout';
  }
  r.phase='results';
  r.deadline=now+60000;
  r.rev++;
}
export function crossed(r,now) {
  r.deadline=Math.min(r.deadline,now+FINISH_WINDOW);
  settle(r,now);
}
function eliminate(r,slots,why,now) {
  for (const i of slots) {
    if (r.times[i]!==0) continue;
    r.times[i]=-1;
    r.out[i]=why;
    r.players[i].absentUntil=0;
    r.rev++;
  }
  if (r.startAt) settle(r,now);
  else if (active(r).length<2) return 'cancelled';
  else startGrid(r,now);
}
export function withdraw(r,slots,why,now) {
  if (r.phase==='results') return;
  if (r.phase!=='waiting') return eliminate(r,slots,why,now);
  for (const i of [...slots].sort((a,b)=>b-a)) {
    for (const a of [r.players,r.times,r.out,r.ready,r.places]) a.splice(i,1);
    r.rev++;
  }
  lobby(r,now);
  if (!r.players.length) return 'cancelled';
}
export function advanceGrid(r,now) {
  if (r.phase==='results') return now>=r.deadline?'timeout':undefined;
  // Resolve simultaneous expirations as a set. Late alarms cannot change
  // the winner by visiting seats in a different order.
  for (;;) {
    const expiry=active(r).map(i=>r.players[i].absentUntil||Infinity);
    const first=Math.min(...expiry);
    if (first>now || first>=r.deadline) break;
    const lost=active(r).filter(i=>r.players[i].absentUntil===first);
    const reason=withdraw(r,lost,'disconnect',now);
    if (reason || r.phase==='results') return reason;
  }
  if (r.phase==='waiting') lobby(r,now);
  if (now>=r.deadline) {
    if (r.phase==='waiting') return 'timeout';
    if (r.phase==='loading') {
      const slow=active(r).filter(i=>!r.ready[i]||!r.players[i].connection);
      return eliminate(r,slow,'load',now);
    }
    settle(r,now,true);
  } else if (r.phase==='countdown' && now>=r.startAt) r.phase='racing';
}

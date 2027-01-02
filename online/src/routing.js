// Keep one worldwide queue. During this short window a driver in the
// host's region can take their seat before a more distant search falls back.
// No pending ticket is consumed or locked while the other search waits.
export function localWindow(ticket, region, now, canWait) {
  if (!canWait || ticket.region===region) return 0;
  return Math.min(2000,Math.max(0,ticket.created+2000-now));
}

// Keeps public races inside what the account already pays for. Durable Object
// requests are the scarce part: the plan includes 1,000,000 a month for every
// project on the account. Twenty incoming socket messages bill as one.
// Nothing here limits an existing race. It decides only whether a new room may open.
export const DAY={units:25000,gbs:8000};
// The billing month starts on the 4th. A full month of full days is 775,000
// units, so this second stop matters only after rooms overrun their estimate.
export const MONTH={units:800000,gbs:250000,starts:4};
export const ROOM={reserve:700,reserveGbs:40,hard:3000};
export const GB=.128;

export const dayOf=now=>Math.floor(now/86400000);
export const nextDay=now=>(dayOf(now)+1)*86400000;
export function monthOf(now) {
  const d=new Date(now);
  const back=d.getUTCDate()<MONTH.starts ? 1:0;
  return Date.UTC(d.getUTCFullYear(),d.getUTCMonth()-back,MONTH.starts);
}
export function nextMonth(now) {
  const d=new Date(monthOf(now));
  return Date.UTC(d.getUTCFullYear(),d.getUTCMonth()+1,MONTH.starts);
}
// Roll counters over. Both are plain totals, safe to store as they are.
export function current(saved,now) {
  const day=dayOf(now), month=monthOf(now);
  return {
    day:saved?.day?.id===day ? saved.day : {id:day,units:0,gbs:0,rooms:0},
    month:saved?.month?.id===month ? saved.month : {id:month,units:0,gbs:0}
  };
}
export function spend(budget,units,gbs) {
  for (const b of [budget.day,budget.month]) { b.units+=units; b.gbs+=gbs; }
}
// pending: what rooms already open are still expected to use.
export function opensAt(budget,pending,now,dayUnits=DAY.units) {
  const units=pending.units+ROOM.reserve, gbs=pending.gbs+ROOM.reserveGbs;
  if (budget.month.units+units>MONTH.units || budget.month.gbs+gbs>MONTH.gbs) return nextMonth(now);
  if (budget.day.units+units>dayUnits || budget.day.gbs+gbs>DAY.gbs) return nextDay(now);
  return 0;
}

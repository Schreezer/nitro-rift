// Keeps public races inside what the account already pays for. Durable Object
// requests are the scarce part: the plan includes 1,000,000 a month for every
// project on the account, and 400,000 GB-s. Twenty incoming socket messages
// bill as one request. Races under way are never cut off for this.
//
// The day counts only what rooms measured, so made-up codes and refused calls
// cannot close online play. The month counts every call the service makes.
export const DAY={units:24000,gbs:11000};
// The billing month starts on the 4th. New rooms stop at units. At hard, with no
// room open, the service stops asking the broker at all.
export const MONTH={units:745000,hard:900000,gbs:345000,starts:4};
// What an open room is expected to use: a lobby, then a locked grid.
export const LOBBY={units:60,gbs:16};
export const RACE={units:700,gbs:40};
export const LIMITS={
  rooms:50,            // open at once
  lateFrames:2000,     // from one network's closed sockets, before it is cut off
  lateTotal:8000,      // from all of them, before the room closes
  lobbyMs:150000,      // a lobby has locked or closed by 120 s
  roomUnits:3000,      // hard stop, above any honest race
};
// What one network may open in a day. Even if its last rooms all run to their
// hard stop, the day stays open for everyone else. An IPv6 /48 gets WIDE times.
// Use is charged to the network that opened the room, so someone who floods
// strangers' rooms, or owns many networks, can still close a day, not a month.
export const SHARE={open:4,rooms:60,entries:400,resumes:1000,units:6000,gbs:2400};
export const WIDE=3;
// The most one room can cost: its frames, those sent to closed sockets, and
// an allowance for calls and alarms.
export const ROOM_MAX=LIMITS.roomUnits+LIMITS.lateTotal/20+100;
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
    day:saved?.day?.id===day ? saved.day : {id:day,units:0,gbs:0},
    month:saved?.month?.id===month ? saved.month : {id:month,units:0,gbs:0}
  };
}
// May a new room open? pending is what open rooms are still expected to use.
// A spent allowance says when it returns. A rush that only reserves it is busy.
export function admit(budget,pending,now,dayUnits=DAY.units,monthUnits=MONTH.units) {
  const {day,month}=budget;
  // Staging sets smaller units. Its time and rooms shrink with them.
  const part=Math.min(1,dayUnits/DAY.units), monthPart=Math.min(1,monthUnits/MONTH.units);
  const over=(units,gbs)=>
    month.units+units>monthUnits || month.gbs+gbs>MONTH.gbs*monthPart ? nextMonth(now) :
    day.units+units>dayUnits || day.gbs+gbs>DAY.gbs*part ? nextDay(now) : 0;
  const spent=over(RACE.units,RACE.gbs);
  if (spent) return {opensAt:spent};
  if (pending.rooms>=Math.ceil(LIMITS.rooms*part) || over(pending.units+RACE.units,pending.gbs+RACE.gbs)) return {full:true};
}

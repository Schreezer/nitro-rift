// A room code is five random digits and three check digits from a secret key.
// The edge can then refuse about 999 of 1,000 invented codes without asking the
// broker, so guessing costs the account nothing. It is not what protects a
// seat: that is the 122-bit token. Without a key (tests) every code passes.
const encoder=new TextEncoder();
let cached;
async function check(key,digits) {
  if (cached?.key!==key) cached={key,mac:crypto.subtle.importKey('raw',encoder.encode(key),{name:'HMAC',hash:'SHA-256'},false,['sign'])};
  const sum=new DataView(await crypto.subtle.sign('HMAC',await cached.mac,encoder.encode('room '+digits)));
  return String(sum.getUint32(0)%1000).padStart(3,'0');
}
export async function makeCode(key) {
  const n=crypto.getRandomValues(new Uint32Array(1))[0];
  if (!key) return String(n%100000000).padStart(8,'0');
  const digits=String(n%100000).padStart(5,'0');
  return digits+await check(key,digits);
}
export async function plausible(key,code) {
  return !key || code.slice(5)===await check(key,code.slice(0,5));
}

// One home or phone usually owns a whole IPv6 /64, so count that as one visitor.
export function network(ip) {
  if (!ip.includes(':')) return ip;
  const [head,tail='']=ip.split('::'), a=head.split(':').filter(Boolean), b=tail.split(':').filter(Boolean);
  const full=ip.includes('::') ? [...a,...Array(Math.max(0,8-a.length-b.length)).fill('0'),...b] : a;
  return full.slice(0,4).map(g=>g.toLowerCase().replace(/^0+(?=.)/,'')).join(':');
}
// Renting a /48 is as easy as a /64, so a second, looser count covers that too.
export const wider=source=>source.includes(':') ? source.split(':').slice(0,3).join(':')+'::' : '';
export async function hashed(source) {
  const digest=new Uint8Array(await crypto.subtle.digest('SHA-256',encoder.encode(source)));
  return [...digest.slice(0,8)].map(b=>b.toString(16).padStart(2,'0')).join('');
}

// Bounded, short-lived answers of one Worker instance. They only save calls.
export class Recent {
  #m=new Map();
  constructor(size=2000) { this.size=size; }
  get(key,now) { const e=this.#m.get(key); return e && now<e.until ? e.value : undefined; }
  set(key,value,until) { if (this.#m.size>=this.size) this.#m.clear(); this.#m.set(key,{value,until}); }
}

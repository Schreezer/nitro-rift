import { DurableObject } from 'cloudflare:workers';
import {grid,lobby,withdraw,MAX_DRIVERS} from './grid.js';
import { localWindow } from './routing.js';
import { betterHome, MOVED } from './home.js';
import { Recent, hashed, makeCode, network, plausible, wider } from './codes.js';
import { GB, LIMITS, LOBBY, MONTH, RACE, SHARE, WIDE, admit, current, dayOf, nextDay, nextMonth } from './budget.js';
import { fresh, seat, begin, advance, state, end, acceptPose, abandonedQuick, unconfirmedFinish, REJOIN } from './race.js';

const encoder = new TextEncoder();
const number=(text,otherwise)=>text!==undefined && text!=='' && Number.isFinite(Number(text)) ? Number(text) : otherwise;
const deny = status => new Response(null,{status});
const regionFor = cf => {
  switch(cf?.continent) {
    case 'NA': return Number(cf.longitude)<-100 ? 'wnam':'enam';
    case 'SA': return 'sam';
    case 'AF': return 'afr';
    case 'AS': return 'apac';
    case 'OC': return 'oc';
    case 'EU': return Number(cf.longitude)>20 ? 'eeur':'weur';
    default: return 'enam';
  }
};

// A refused upgrade reaches the game only as a generic failure. Complete the
// handshake instead, state the reason in one frame and close. No room is opened.
function refuse(reason,extra) {
  const [client,server]=Object.values(new WebSocketPair());
  server.accept();
  server.send(JSON.stringify({type:'error',reason,...extra}));
  server.close(4000,reason);
  return new Response(null,{status:101,webSocket:client,headers:{'Sec-WebSocket-Protocol':'nitrorift.v2'}});
}
// What this Worker instance heard from the broker lately.
let spent={until:0,create:-Infinity,quick:-Infinity}, shut={until:0,since:-Infinity};
const dead=new Recent(), many=new Recent();
const limited=(until,now)=>refuse('daily_limit',{retryIn:Math.max(60,Math.ceil((until-now)/1000))});

export default {
  async fetch(req,env) {
    const url = new URL(req.url);
    // Synthetic staging drivers run inside Cloudflare, where the address says
    // nothing about the region they connect from. Never read in production.
    const test=env.STAGING==='1' ? req.headers.get('X-Nitro-Test-Region') : null;
    const colo=req.cf?.colo ?? 'local', region=/^[a-z]{2,4}$/.test(test??'') ? test : regionFor(req.cf);
    if (req.method!=='GET') return deny(405);
    if (url.pathname==='/health') return Response.json({ok:true,protocol:env.STAGING==='1'?1:2,signed:!!env.CODE_KEY,protocols:env.STAGING==='1'&&env.V1==='1'?[1,2]:[2],open:env.ONLINE==='1',colo,region,placement:"auto"});
    // The rate limit always goes by the real address, test aids included.
    const address=network(req.headers.get('CF-Connecting-IP') ?? 'local');
    const allowed=async()=>(await env.LIMITER.limit({key:address})).success;
    // What the broker has counted, to compare with the account's own figures.
    if (url.pathname==='/spend' && env.STAGING==='1')
      return await allowed() ? Response.json(await env.QUEUE.getByName('v1').spend(1)) : deny(429);
    const multi=url.pathname.startsWith('/v2/');
    // No released game speaks v1, and it is not metered. Tests switch it on.
    if (!multi && !(env.STAGING==='1' && env.V1==='1')) return deny(404);
    const version=multi?'2':'1';
    const match=/^\/v1\/(?:(quick|create)|(join|resume)(?:\/(\d{8}))?)$/.exec(multi?'/v1/'+url.pathname.slice(4):url.pathname);
    if (!match) return deny(404);
    if (req.headers.get('Upgrade')?.toLowerCase()!=='websocket') return deny(426);
    const mode=match[1] ?? match[2];
    // New clients keep the invite out of URLs. Legacy path support is staging only.
    const code=req.headers.get('X-Nitro-Room') ?? match[3];
    if ((match[3] && (multi||env.STAGING!=='1')) || (match[2] && !/^\d{8}$/.test(code))) return deny(400);
    // A staging client can compare the original IP hint with first-ingress placement.
    const probe=!multi && env.STAGING==='1' && (
      (mode==='create' && /^\?probe=(auto|geo)$/.test(url.search)) ||
      (mode==='join' && url.search==='?probe=join'));
    if (url.search && !probe && !(mode==='quick' && (multi || env.STAGING==='1') && /^\?pool=\d{8}$/.test(url.search)))
      return deny(400);
    const offered=req.headers.get('Sec-WebSocket-Protocol');
    if (offered && !offered.split(',').map(s=>s.trim()).includes('nitrorift.v'+version)) return deny(400);
    // Every v2 game names the protocol. Without it, no check below could answer.
    if (multi && !offered) return deny(400);
    // One machine must be able to test how separate networks affect each other.
    const pretend=env.STAGING==='1' ? req.headers.get('X-Nitro-Test-Net') : null;
    const source=/^[a-z0-9]{1,16}$/.test(pretend??'') ? 'test-'+pretend : address, wide=wider(source);
    // A resume keeps plain statuses: the game retries those within its 30 s.
    const entry=multi && mode!=='resume';
    // Unsigned codes would let guesses reach the broker, so never run without a key.
    if (entry && (env.ONLINE!=='1' || (env.STAGING!=='1' && !env.CODE_KEY))) return refuse('closed');
    if (entry && Number(req.headers.get('X-Nitro-Client')??1)<Number(env.MIN_CLIENT??1)) return refuse('update');
    if (!await allowed()) return entry ? refuse('rate_limit') : deny(429);
    const asked=Date.now();
    if (multi) {
      if (asked<shut.until && asked-shut.since<300000) return entry ? limited(shut.until,asked) : deny(404);
      if (match[2] && (!await plausible(env.CODE_KEY,code) || dead.get(mode+code,asked) || dead.get(mode+source+code,asked)))
        return entry ? refuse('room_unavailable') : deny(404);
      const told=many.get(mode+source,asked) ?? (wide && many.get(mode+wide,asked));
      if (told) return !entry ? deny(429) : told==='day' ? limited(nextDay(asked),asked) : refuse('rate_limit');
      // Quick Match asks again sooner: it may still join a room already open.
      if (entry && asked<spent.until && ((mode==='create' && asked-spent.create<120000) || (mode==='quick' && asked-spent.quick<10000)))
        return limited(spent.until,asked);
    }
    // The coarse region is for matching, not an instruction to place the
    // room away from the arrival edge. Only diagnostic rooms force a hint.
    const placement=mode==='quick' ? 'auto:'+region :
      probe && url.search==='?probe=geo' ? region : 'auto';
    const queue=env.QUEUE.getByName('v1'), who=multi ? await hashed(source) : '', whose=multi && wide ? await hashed(wide) : '';
    // Skip abandoned seats. A cross-region match can wait once, outside the broker.
    const skip=[];
    for (let attempt=0; attempt<4; attempt++) {
      const pool=url.searchParams.get('pool') || 'global';
      let ticket=await queue.book(mode,code,placement,pool,attempt===0,multi,skip,who,whose);
      if (ticket?.waitMs) {
        await scheduler.wait(ticket.waitMs);
        ticket=await queue.book(mode,code,placement,pool,false,multi,skip,who,whose);
      }
      const now=Date.now();
      if (!ticket) {
        // The answer is the same for everyone. Keep it apart by mode: a Quick
        // Match room cannot be joined by code, but its drivers must get back in.
        if (match[2]) dead.set(mode+code,true,now+60000);
        return entry ? refuse('room_unavailable') : deny(404);
      }
      if (ticket.shut) {
        shut={until:ticket.shut,since:now};
        return entry ? limited(ticket.shut,now) : deny(404);
      }
      if (ticket.opensAt) {
        if (spent.until!==ticket.opensAt) spent={until:ticket.opensAt,create:-Infinity,quick:-Infinity};
        if (mode!=='join') spent[mode]=now;
        return entry ? limited(ticket.opensAt,now) : deny(429);
      }
      if (ticket.full) return entry ? refuse('busy') : deny(429);
      if (ticket.many) {
        // 'rooms': no more rooms of its own today, but Quick Match may still
        // find someone else's, so that asks again.
        const day=ticket.many==='day' || (ticket.many==='rooms' && mode==='create');
        many.set(mode+(ticket.wide?wide:source),day?'day':'open',day?nextDay(now):now+60000);
        return !entry ? deny(429) : day ? limited(nextDay(now),now) : refuse('rate_limit');
      }
      const policy=ticket.region.split(':')[0];
      const room=policy==='auto' ? env.ROOMS.getByName(ticket.id)
        : env.ROOMS.getByName(ticket.id,{locationHint:ticket.region});
      // Three warm edge-to-room RPCs, never on the normal matchmaking path.
      const hops=[];
      if (probe) {
        await room.clock();
        for(let i=0;i<3;i++){
          const start=Date.now();
          await room.clock();
          hops.push(Date.now()-start);
        }
      }
      const response=await room.fetch('https://room.internal/',{headers:{
        Upgrade:'websocket', mode, code:ticket.code, region:policy, geo:region, colo, ticket:ticket.id,
        hops:hops.join(','), version,protocol:offered?version:'0', net:whose||who, created:String(ticket.created)
      }});
      // A waiting host can still resume. Only bypass this room for this
      // search. Permanently retire tickets only for closed or locked rooms.
      if (mode==='quick' && multi && response.status===425) {
        skip.push(ticket.id);
        continue;
      }
      // A closed room stays closed, except for the instant a grid changes rooms.
      if (multi && mode!=='quick' && response.status!==101) dead.set(mode+source+code,true,now+5000);
      if (mode!=='quick' || response.status!==409)
        return entry && response.status!==101 ? refuse('room_unavailable') : response;
      if (multi) await queue.retire(ticket.id,ticket.code);
    }
    return entry ? refuse('busy') : deny(503);
  }
};

// The one global object handles admission only. A code lookup can never
// instantiate an arbitrary room. Short-lived registry rows contain no tokens.
export class Queue extends DurableObject {
  constructor(ctx,env) {
    super(ctx,env);
    this.db=ctx.storage.sql;
    this.db.exec(`CREATE TABLE IF NOT EXISTS tickets(
      code TEXT PRIMARY KEY, id TEXT, region TEXT, created INTEGER, pool TEXT, waiting INTEGER
    )`);
    this.db.exec('CREATE INDEX IF NOT EXISTS open_rooms ON tickets(pool,waiting)');
    this.db.exec('CREATE INDEX IF NOT EXISTS ticket_age ON tickets(created)');
    // Measured use per room, as running totals, so a repeated report is harmless.
    // source is a short hash of the network that opened it, kept for minutes.
    this.db.exec('CREATE TABLE IF NOT EXISTS races(room TEXT PRIMARY KEY, source TEXT, wide TEXT, created INTEGER, locked INTEGER, units INTEGER, gbs REAL, done INTEGER)');
    this.db.exec('CREATE TABLE IF NOT EXISTS shares(source TEXT PRIMARY KEY, day INTEGER, rooms INTEGER, entries INTEGER, resumes INTEGER, units INTEGER, gbs REAL)');
  }
  spend(month,day=0,gbs=0,now=Date.now()) {
    const budget=current(this.ctx.storage.kv.get('spend'),now);
    budget.month.units+=month+day; budget.month.gbs+=gbs;
    budget.day.units+=day; budget.day.gbs+=gbs;
    this.ctx.storage.kv.put('spend',budget);
    return budget;
  }
  async report(room,units,gbs,locked,done) {
    const [row]=this.db.exec('SELECT * FROM races WHERE room=?',room);
    // A closed room may still raise its final total, never reopen.
    if (!row || (row.done && !done) || !Number.isFinite(units) || !Number.isFinite(gbs)) return void this.spend(1);
    const now=Date.now(), more={units:Math.max(0,units-row.units),gbs:Math.max(0,gbs-row.gbs)};
    this.spend(1,more.units,more.gbs,now);
    for (const s of [row.source,row.wide]) if (s) this.charge(s,more,now);
    this.db.exec('UPDATE races SET units=MAX(units,?),gbs=MAX(gbs,?),locked=MAX(locked,?),done=? WHERE room=?',
      units,gbs,locked?1:0,done?1:0,room);
  }
  // A lobby that neither locked nor closed in time was never entered.
  pending(now=Date.now(),source=null) {
    const [sum]=this.db.exec(`SELECT COUNT(*) AS rooms,
      SUM(MAX(0,CASE locked WHEN 1 THEN ? ELSE ? END-units)) AS units,
      SUM(MAX(0,CASE locked WHEN 1 THEN ? ELSE ? END-gbs)) AS gbs,
      SUM(source=?) AS own FROM races WHERE done=0 AND (locked=1 OR created>?)`,
      RACE.units,LOBBY.units,RACE.gbs,LOBBY.gbs,source??'',now-LIMITS.lobbyMs);
    return {rooms:sum.rooms,units:sum.units??0,gbs:sum.gbs??0,own:sum.own??0};
  }
  share(source,now) {
    const [v]=this.db.exec('SELECT * FROM shares WHERE source=? AND day=?',source,dayOf(now));
    return v ?? {rooms:0,entries:0,resumes:0,units:0,gbs:0};
  }
  charge(source,add,now) {
    const v=this.share(source,now);
    this.db.exec('INSERT OR REPLACE INTO shares VALUES(?,?,?,?,?,?,?)',source,dayOf(now),
      ...['rooms','entries','resumes','units','gbs'].map(k=>v[k]+(add[k]??0)));
  }
  // Counts one entry, resume or new room for a network and its wider block.
  // Returns the refusal once today's share is used.
  visit(source,wide,kind,now) {
    const nets=[[source,1],[wide,WIDE]].filter(n=>n[0]);
    for (const [s,times] of nets) {
      const v=this.share(s,now), full=k=>v[k]>=SHARE[k]*times;
      if (full(kind==='resumes'?'resumes':'entries')) return {many:'day',wide:times>1};
      if (kind==='rooms' && (full('rooms') || full('units') || full('gbs'))) return {many:'rooms',wide:times>1};
    }
    for (const [s] of nets) this.charge(s,kind==='resumes'?{resumes:1}:{entries:1,rooms:kind==='rooms'?1:0},now);
  }
  track(room,source,wide,locked,now) {
    this.db.exec('INSERT OR IGNORE INTO races VALUES(?,?,?,?,?,0,0,0)',room,source,wide,now,locked?1:0);
  }
  async listing(id,code,revision,visible) {
    this.spend(1);
    // The room reports only changes to the lobby's availability. A delayed
    // disconnect RPC must never hide a newer, authenticated reconnection.
    const [row]=this.db.exec('SELECT created FROM tickets WHERE code=? AND id=?',code,id);
    if (!row || row.created+120000<=Date.now()) return;
    const key='listing:'+id;
    if ((this.ctx.storage.kv.get(key)??0)>=revision) return;
    this.ctx.storage.kv.put(key,revision);
    this.db.exec('UPDATE tickets SET waiting=? WHERE code=? AND id=?',
      visible?row.created+120000:0,code,id);
  }
  // A locked grid changed room. The invitation and every seat token stay the
  // same. Conditional and repeatable, so a retry is safe.
  async rehome(code,from,to) {
    this.spend(2); // with the new room's adopt
    const moved=this.db.exec('UPDATE tickets SET id=?,waiting=0 WHERE code=? AND id=? RETURNING code',to,code,from).toArray().length;
    if (moved) {
      this.ctx.storage.kv.delete('listing:'+from);
      const [old]=this.db.exec('SELECT source,wide FROM races WHERE room=?',from);
      this.track(to,old?.source??'',old?.wide??'',true,Date.now());
    }
    return !!moved || this.db.exec('SELECT code FROM tickets WHERE code=? AND id=?',code,to).toArray().length>0;
  }
  async retire(id,code) {
    this.spend(2); // with the closed room that answered
    this.db.exec('UPDATE tickets SET waiting=0 WHERE code=? AND id=? AND waiting>0',code,id);
  }
  async book(mode,code,region,pool,canWait,multi=false,skip=[],source='local',wide='') {
    // Made before anything is read. An await later would let another search in.
    const codes=mode==='quick' || mode==='create' ? await Promise.all(Array.from({length:5},()=>makeCode(this.env.CODE_KEY))) : [];
    // One allocation budget across protocols. Only v2 pools use a prefix.
    if (multi) pool='grid:'+pool;
    const now=Date.now();
    const budget=this.spend(1,0,0,now);
    const month=number(this.env.MONTH_UNITS,MONTH.units);
    if (multi && budget.month.units>month*MONTH.hard/MONTH.units && !this.pending(now).rooms) return {shut:nextMonth(now)};
    if (mode==='join' || mode==='resume') {
      // Counted even if the room is gone: each question costs a call.
      const no=multi && this.visit(source,wide,mode==='join'?'entries':'resumes',now);
      if (no) return no;
      const [row]=this.db.exec('SELECT * FROM tickets WHERE code=? AND created>?',code,now-960000);
      if (row && !!row.pool?.startsWith('grid:')===multi &&
          (mode==='resume' || !row.pool || row.pool==='grid:private')) return row;
      return null;
    }
    if (mode==='quick' && skip.length<3) {
      const [row]=this.db.exec('SELECT * FROM tickets WHERE pool=? AND waiting>? AND id NOT IN (?,?,?) ORDER BY (region=?) DESC, created ASC LIMIT 1',
        pool,now,skip[0]??'',skip[1]??'',skip[2]??'',region);
      if (row) {
        const waitMs=localWindow(row,region,now,canWait);
        if (waitMs>0) return {waitMs};
        if (!multi) this.db.exec('UPDATE tickets SET waiting=0 WHERE code=?',row.code);
        else {
          const no=this.visit(source,wide,'entries',now);
          if (no) return no;
        }
        return row;
      }
    }
    // Openings only: never block an existing room's second seat or a resume
    // just because the allowance is spent.
    if (multi) {
      const pending=this.pending(now,source);
      const no=admit(budget,pending,now,number(this.env.DAY_UNITS),month);
      if (no) return no;
      if (pending.own>=SHARE.open) return {many:'open'};
      const used=this.visit(source,wide,'rooms',now);
      if (used) return used;
    }
    const id=crypto.randomUUID();
    for (let i=0;i<5;i++) {
      const next=codes[i];
      const quick=mode==='quick';
      const [ticket]=this.db.exec('INSERT OR IGNORE INTO tickets VALUES(?,?,?,?,?,?) RETURNING *',
        next,id,region,now,quick?pool:multi?'grid:private':null,quick?now+120000:0);
      if (!ticket) continue;
      if (multi) {
        this.track(id,source,wide,false,now);
      }
      if (await this.ctx.storage.getAlarm()===null) await this.ctx.storage.setAlarm(now+960000);
      return ticket;
    }
    return null;
  }
  async alarm() {
    const now=Date.now();
    for(const row of this.db.exec('DELETE FROM tickets WHERE created<=? RETURNING id',now-960000).toArray())
      this.ctx.storage.kv.delete('listing:'+row.id);
    // A race that never closed its account is charged its whole estimate. A
    // ticket nobody entered costs only its calls.
    for(const u of this.db.exec('DELETE FROM races WHERE created<=? RETURNING *',now-1200000).toArray())
      if (!u.done) this.spend(3,u.locked?Math.max(0,RACE.units-u.units):0,u.locked?Math.max(0,RACE.gbs-u.gbs):0,now);
    this.db.exec('DELETE FROM shares WHERE day<?',dayOf(now));
    this.spend(1,0,0,now);
    const [pending]=this.db.exec('SELECT created FROM tickets ORDER BY created LIMIT 1');
    const [open]=this.db.exec('SELECT created FROM races ORDER BY created LIMIT 1');
    const due=Math.min(pending ? pending.created+960000 : Infinity,open ? open.created+1200000 : Infinity);
    if (due<Infinity) await this.ctx.storage.setAlarm(Math.max(now+60000,due));
  }
}

const send=(ws,frame)=>{
  if (ws.readyState===1) ws.send(JSON.stringify(frame));
};
const close=(ws,reason)=>{
  if (ws.readyState===1) {
    send(ws,{type:'error',reason});
    ws.close(4000,reason);
  }
};
const newId=()=>crypto.randomUUID();
// After this long, a finished room disconnects whoever is still attached.
const HANG_UP=5000;
const timeout=r=>r.phase==='loading'?120000:20000;

export class Room extends DurableObject {
  constructor(ctx,env) {
    super(ctx,env);
    this.kv=ctx.storage.kv;
    this.r=this.kv.get('race');
    // Hibernation keeps accepted sockets and their most recent verified pose.
    // Only membership and outcome transitions need SQLite writes.
    for (const ws of ctx.getWebSockets()) {
      const a=ws.deserializeAttachment();
      if (a?.sample && this.owns(a)) this.r.players[a.slot].sample=a.sample;
    }
  }

  clock() { return Date.now(); }
  // Running totals for this room since it opened. Wall time is the upper bound
  // on billed duration. Sent at milestones, never for each message.
  meter(done=false) {
    const r=this.r;
    if (!r?.ticket || !r.places) return;
    // Closing adds two alarms: one hangs up, one clears the tombstone.
    const units=Math.ceil(((r.messages??0)+(r.late??0))/20)+(r.calls??0)+(done?2:0);
    const gbs=Math.max(0,Date.now()-(r.opened??Date.now()))/1000*GB;
    const total=[r.ticket,units,gbs,r.phase!=='waiting',done];
    if (done) this.final=total;
    this.ctx.waitUntil(this.env.QUEUE.getByName('v1').report(...total).catch(()=>{}));
  }
  // Cloudflare keeps delivering, and billing, what a client sends after we
  // close its socket. Honest games stop at once. Only resetting this object
  // ends such a connection.
  //
  // In a live room that drops everyone for a moment. The race is saved first
  // and honest games resume their seats, as they do after a server update. The
  // sender's network (for IPv6 the whole /48) cannot come back, so its own seat
  // runs out. Stray frames of a reconnecting driver count only for that driver.
  // A room flooded from several networks closes, which bounds what it can cost.
  lateFrame(ws,now) {
    const r=this.r;
    const net=ws.deserializeAttachment()?.net??'', by=r.lateBy??={};
    r.late=(r.late??0)+1;
    by[net]=(by[net]??0)+1;
    if (r.late>=LIMITS.lateTotal) return this.dispose('timeout');
    if (by[net]<LIMITS.lateFrames) return;
    r.banned=[...(r.banned??[]),net];
    r.players.forEach((p,i)=>{
      if (!p) return;
      // Someone already away keeps the time they had left.
      p.absentUntil=r.times[i]!==0?0:!p.connection&&p.absentUntil||now+REJOIN;
      p.connection=null;
    });
    this.meter();
    this.kv.put('race',r);
    this.schedule(now);
    this.reset();
  }
  // End whatever is still connected to a finished room, and charge what it sent.
  hangUp(closed) {
    const [ticket,units,...rest]=closed?.final??[];
    this.reset(ticket && this.late && this.env.QUEUE.getByName('v1').report(ticket,units+Math.ceil(this.late/20),...rest));
  }
  reset(after) {
    this.resetting=true;
    // A slow broker must not keep the connection open.
    let timer;
    const told=after && Promise.race([after,new Promise(done=>{timer=setTimeout(done,2000);})]).finally(()=>clearTimeout(timer));
    this.ctx.waitUntil(Promise.allSettled([told,this.ctx.storage.sync()]).then(()=>this.ctx.abort('Traffic after close')));
  }
  owns(a) {
    return a?.slot!=null && this.r?.players[a.slot]?.connection===a.id;
  }
  broadcast(frame,except) {
    const payload=JSON.stringify(frame);
    for (const socket of this.ctx.getWebSockets())
      if (socket!==except && socket.readyState===1 && this.owns(socket.deserializeAttachment())) socket.send(payload);
  }
  save(now) {
    const r=this.r;
    if (r.quick && r.ticket) {
      const visible=r.phase==='waiting' && r.players.length<MAX_DRIVERS && r.players.some(p=>p.connection);
      if (visible!==r.listed) {
        r.listed=visible;
        this.ctx.waitUntil(this.env.QUEUE.getByName('v1').listing(r.ticket,r.code,++r.listingRev,visible));
      }
    }
    if (r.places && r.phase==='loading' && !r.settled) {
      // Decide once, before anyone is told to load. No race clock exists yet.
      r.settled=true;
      this.meter(); // now a full grid, not a lobby
      const home=r.ticket && betterHome(r.players.map(p=>p.geo),r.home);
      if (home) {
        this.kv.put('race',r);
        this.schedule(now);
        // Blocks this room's events, so no seat can change under the copy.
        this.ctx.blockConcurrencyWhile(()=>this.move(home));
        return;
      }
    }
    this.kv.put('race',this.r);
    const frame=state(this.r,now);
    if (!this.r.places) this.broadcast(frame);
    else for (const socket of this.ctx.getWebSockets()) {
      const a=socket.deserializeAttachment();
      if (a.slot===null || socket.readyState!==1) continue;
      // Lobby withdrawals can compact indices. Connection identity remains
      // authoritative and is rebound before any next message is handled.
      const slot=this.r.players.findIndex(p=>p.connection===a.id);
      if (slot<0) continue;
      if (a.slot!==slot) socket.serializeAttachment({...a,slot});
      send(socket,{...frame,slot});
    }
    this.schedule(now);
  }
  // Hand the whole roster to a room beside most drivers. They come back with
  // their existing seat token, as after any dropped connection.
  // Only one room may ever own the race. Until the broker is asked, that is
  // this one. A definite refusal leaves it here. After a lost reply the ticket
  // may already lead to the new room, so only confirm forwards and never
  // reopen this one: at worst the resumes are refused and the race is void.
  async move(home) {
    // Let the handler that locked the grid finish, for example a departure.
    await null;
    const r=this.r;
    if (r?.phase!=='loading') return;
    const from=r.ticket, id=newId();
    let adopted=false;
    try {
      adopted=await this.env.ROOMS.getByName(id,{locationHint:home}).adopt({...r,ticket:id,region:home,messages:0,late:0,lateBy:{},calls:1,opened:Date.now()});
    } catch {} // Unreachable by any ticket. An abandoned copy expires by itself.
    if (!adopted) return this.save(Date.now());
    for (let attempt=0; attempt<4; attempt++) {
      try {
        if (await this.env.QUEUE.getByName('v1').rehome(r.code,from,id)) break;
        return this.save(Date.now());
      } catch { await scheduler.wait(200*(attempt+1)); }
    }
    this.dispose('moved',MOVED);
  }
  async adopt(r) {
    if (this.r || this.kv.get('closed')) return false;
    const now=Date.now();
    this.r=r;
    r.players.forEach((p,i)=>{ p.connection=null; p.absentUntil=r.times[i]===0?now+REJOIN:0; });
    this.save(now);
    return true;
  }
  schedule(now) {
    const r=this.r;
    if (!r) return;
    let due=r.phase==='results' ? r.deadline : Math.min(r.deadline,r.photoUntil ?? Infinity);
    if (r.lockAt) due=Math.min(due,r.lockAt);
    if (r.phase==='countdown') due=Math.min(due,r.startAt);
    r.players.forEach((p,i)=>{
      // Only an unfinished seat can expire. Any other deadline would never clear.
      if (r.phase!=='results' && r.times[i]===0 && p?.absentUntil) due=Math.min(due,p.absentUntil);
    });
    for (const ws of this.ctx.getWebSockets()) {
      if (ws.readyState!==1) continue;
      const a=ws.deserializeAttachment();
      if (a.slot===null) due=Math.min(due,a.seen+5000);
      else if (this.owns(a) && r.phase!=='results') due=Math.min(due,a.seen+timeout(r));
    }
    this.ctx.waitUntil(this.ctx.storage.setAlarm(Math.max(now+1,due)));
  }
  dispose(reason,code) {
    const r=this.r;
    if (r?.quick && r.ticket && r.listed)
      this.ctx.waitUntil(this.env.QUEUE.getByName('v1').listing(r.ticket,r.code,++r.listingRev,false));
    this.final=undefined;
    this.meter(true);
    this.r=null;
    const ended=Date.now();
    this.kv.delete('race');
    // A brief tombstone lets the broker discard a stale open ticket.
    this.kv.put('closed',{ended,final:this.final});
    this.ctx.waitUntil(this.ctx.storage.setAlarm(ended+HANG_UP));
    for (const socket of this.ctx.getWebSockets()) {
      // A move is not an error. The client resumes instead of giving up.
      if (code) { if (socket.readyState===1) socket.close(code,reason); }
      else close(socket,reason);
    }
  }
  sync(now) {
    if (!this.r) return;
    const last=this.r.phase,revision=this.r.rev;
    const reason=advance(this.r,now);
    if (reason) this.dispose(reason);
    else if (this.r.phase!==last || this.r.rev!==revision) this.save(now);
  }
  welcome(ws,a,now) {
    const r=this.r;
    const p=r.players[a.slot];
    if (p.sample) p.sample.seq=-1;
    ws.serializeAttachment({...a,sample:p.sample});
    send(ws,{type:'welcome',code:r.code,slot:a.slot,token:p.token,
      colo:a.colo,region:r.region,now,diagnostics:a.hops});
    if (r.places) lobby(r,now);
    begin(r,now);
    this.save(now);
  }
  fetch(req) {
    const now=Date.now();
    this.sync(now);
    if (this.r) this.r.calls=(this.r.calls??0)+1;
    const mode=req.headers.get('mode'),multi=req.headers.get('version')==='2';
    if (!this.r) {
      // Both quick requests may race to this object. Only the broker can
      // authorize allocation. A join or resume never creates new state.
      if ((mode!=='create' && mode!=='quick') || this.kv.get('closed')
        || now-Number(req.headers.get('created'))>120000) return deny(409);
      const create=multi?grid:fresh;
      this.r=create(req.headers.get('code'),req.headers.get('region'),now,mode==='quick');
      if (multi || this.r.quick) this.r.ticket=req.headers.get('ticket');
      if (multi) Object.assign(this.r,{home:req.headers.get('geo'),opened:now,messages:0,calls:2});
      if (this.r.quick) Object.assign(this.r,{listed:true,listingRev:0});
    }
    if (!!this.r.places!==multi || this.resetting || this.r.banned?.includes(req.headers.get('net')??'')) return deny(409);
    const sockets=this.ctx.getWebSockets().length;
    if (multi && mode==='quick' && this.r.phase==='waiting' &&
        (abandonedQuick(this.r,mode) || this.r.players.length>=MAX_DRIVERS || sockets>=MAX_DRIVERS*2))
      return deny(425);
    if (abandonedQuick(this.r,mode)) {
      this.dispose('cancelled');
      return deny(409);
    }
    if ((mode!=='resume' && (this.r.phase!=='waiting' || (multi && this.r.players.length>=MAX_DRIVERS))) ||
        sockets>=(multi?MAX_DRIVERS*2:6))
      return deny(409);
    const hops=req.headers.get('hops'),net=req.headers.get('net')??'';
    const a={id:newId(),hops:hops ? hops.split(',').map(Number) : undefined,colo:req.headers.get('colo'),slot:null,seen:now,allow:10,net};
    const [client,server]=Object.values(new WebSocketPair());
    this.ctx.acceptWebSocket(server);
    if (mode==='resume') {
      server.serializeAttachment(a);
      this.schedule(now);
    } else {
      a.slot=seat(this.r,a.id,newId(),now);
      if (multi) this.r.players[a.slot].geo=req.headers.get('geo');
      this.welcome(server,a,now);
    }
    const headers=req.headers.get('protocol')!=='0'?{'Sec-WebSocket-Protocol':multi?'nitrorift.v2':'nitrorift.v1'}:{};
    return new Response(null,{status:101,webSocket:client,headers});
  }
  webSocketMessage(ws,data) {
    if (this.resetting) return;
    const now=Date.now();
    this.sync(now);
    const r=this.r;
    if (!r) {
      // Nobody is left to disturb. The alarm hangs up soon; a flood goes sooner.
      this.late=(this.late??0)+1;
      const closed=this.kv.get('closed');
      if (this.late>200 && now-(closed?.ended??0)>2000) this.hangUp(closed);
      return;
    }
    if (r.places && ws.readyState!==1) return this.lateFrame(ws,now);
    if (r.places && (r.messages=(r.messages??0)+1)%2000===0) {
      // Ordinary races end far below the hard stop, even at their time limit.
      if (r.messages/20>LIMITS.roomUnits) return this.dispose('timeout');
      this.meter();
      this.kv.put('race',r); // keep the count through a restart
    }
    if (ws.readyState!==1) return;
    const a=ws.deserializeAttachment();
    if (typeof data!=='string' || data.length>1024 || encoder.encode(data).length>1024)
      return close(ws,'protocol');
    let m;
    try { m=JSON.parse(data); } catch { return close(ws,'protocol'); }
    if (!m || typeof m!=='object') return close(ws,'protocol');

    if (a.slot===null) {
      if (m.type!=='resume' || now-a.seen>=5000 || typeof m.token!=='string'
          || !/^[0-9a-f-]{36}$/.test(m.token)) return close(ws,'invalid_resume');
      const token=encoder.encode(m.token);
      const slot=r.players.findIndex(p=>p && crypto.subtle.timingSafeEqual(encoder.encode(p.token),token));
      if (slot===-1) return close(ws,'invalid_resume');
      const p=r.players[slot];
      for (const old of this.ctx.getWebSockets()) {
        if (old.deserializeAttachment()?.id===p.connection) close(old,'replaced');
      }
      a.slot=slot;
      a.seen=now;
      p.connection=a.id;
      p.absentUntil=0;
      return this.welcome(ws,a,now);
    }
    if (!this.owns(a)) return close(ws,'replaced');
    // TCP can deliver an entire outage's worth of frames in one tick.
    // Keep the same acceptance limit. Shed transient stale traffic without
    // advancing the validated sample, its movement budget or the idle clock.
    // spare covers a 20 s backlog at the game's rate and refills at 12 a
    // second, so a faster flood still runs out and is disconnected.
    const since=a.meterAt??a.seen;
    a.meterAt=now;
    // After a silence, skip positions that were already old on arrival. Taking
    // them would spend the movement budget on the past, and the driver's real
    // position would then look impossible for seconds. Pings are
    // answered from spare too, and still show the driver is there: after the
    // finish they are all a game sends. What is left fits the allowance of 10, so the
    // newest position and a crossing get through.
    if (r.places && r.phase==='racing' && now-since>=1500) a.drain=now+1500;
    const old=now<a.drain && (m.type==='ping' || (m.type==='pose' && m.progress<1 && Number.isFinite(m.at) && now-m.at>700));
    a.allow=Math.min(10,a.allow+Math.max(0,now-since)*.015);
    a.spare=Math.min(240,(a.spare??15)+Math.max(0,now-since)*.012);
    if (old || a.allow<1) {
      if (!r.places || r.phase!=='racing' || (m.type!=='pose' && m.type!=='ping'))
        return close(ws,'rate_limit');
      if (--a.spare<0) return close(ws,'rate_limit');
      if (old && m.type==='ping') {
        a.seen=now;
        if (Number.isFinite(m.id)) send(ws,{type:'pong',now,id:m.id});
      }
      ws.serializeAttachment(a);
      return;
    }
    a.allow--;
    a.seen=now;
    // An accepted pose stores the same attachment once, together with its sample.
    // The last crossing settles the race inside acceptPose. Remember whether it
    // was already over, or that finish would never be stored or announced.
    const over=r.phase==='results';
    const out=m.type==='pose' && !over ? acceptPose(r,a.slot,m,now) : undefined;
    if (out) a.sample=r.players[a.slot].sample;
    ws.serializeAttachment(a);
    if (m.type==='ping' && Number.isFinite(m.id)) return send(ws,{type:'pong',now,id:m.id});
    if (over) return;
    if (m.type==='leave') {
      if (r.places) {
        const reason=withdraw(r,[a.slot],'leave',now);
        if (reason) return this.dispose(reason);
        this.save(now);
        return close(ws,'left');
      }
      if (!r.startAt) return this.dispose('cancelled');
      if (r.times[a.slot]>0) return close(ws,'left');
      end(r,1-a.slot,now);
      return this.save(now);
    }
    if (m.type==='ready') {
      if (r.phase==='loading' && r.times[a.slot]===0 && !r.ready[a.slot]) {
        r.ready[a.slot]=true;
        begin(r,now);
        this.save(now);
      }
      return;
    }
    if (m.type!=='pose') return close(ws,'protocol');
    if (out) {
      this.broadcast(out,ws);
      if (out.progress===1) this.save(now);
    } else if (unconfirmedFinish(r,a.slot,m,now)) {
      this.save(now);
    }
  }
  webSocketClose(ws) {
    const a=ws.deserializeAttachment();
    if (!this.owns(a)) return;
    const now=Date.now();
    const p=this.r.players[a.slot];
    p.connection=null;
    p.absentUntil=this.r.times[a.slot]===0?now+REJOIN:0;
    if (this.r.places) lobby(this.r,now);
    this.save(now);
  }
  webSocketError(ws) {
    this.webSocketClose(ws);
    if (ws.readyState===1) ws.close(1011,'transport');
  }
  alarm() {
    const now=Date.now();
    if (!this.r) {
      const closed=this.kv.get('closed'), until=(closed?.ended??0)+125000;
      if (now>=until) return void this.kv.delete('closed');
      this.ctx.waitUntil(this.ctx.storage.setAlarm(until));
      // By now every game that heard the close has gone. Safe to run twice.
      if (this.ctx.getWebSockets().length) this.hangUp(closed);
      return;
    }
    this.r.calls=(this.r.calls??0)+1;
    this.sync(now);
    if (!this.r) return;
    for (const ws of this.ctx.getWebSockets()) {
      const a=ws.deserializeAttachment();
      if (a.slot===null && now-a.seen>=5000) close(ws,'invalid_resume');
      else if (this.owns(a) && this.r.phase!=='results' && now-a.seen>=timeout(this.r)) {
        this.webSocketClose(ws);
        close(ws,'idle');
      }
    }
    this.schedule(now);
  }
}

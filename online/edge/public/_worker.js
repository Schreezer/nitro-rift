// Pages front for the race Worker. Same code, same rooms, no storage here.
// Free workers.dev and custom zones are announced from different anycast
// ranges than pages.dev. Several ISPs carry the former to another continent,
// so the player's TCP connection should end on this hostname instead. Once
// the upgrade is accepted the socket runs edge-to-room without this script.
const ROUTE=/^\/(?:health|v2\/(?:quick|create|join|resume))$/;
export default {
  fetch(req,env) {
    if (req.method!=='GET') return new Response(null,{status:405});
    if (!ROUTE.test(new URL(req.url).pathname)) return new Response(null,{status:404});
    // Pass the original request: the Worker reads request.cf, the client
    // address for its handshake limit, and the invitation header.
    return env.RACES.fetch(req);
  }
};

// Where should a locked grid race? Automatic placement puts a room beside the
// driver who opened it. That is right for two drivers, since the room is then
// on the path between them. With three or more, one distant host sends every
// neighbour's movement around the world: four staging drivers saw 285 ms
// between two European cars in a room opened from Oceania, 22 ms otherwise.
//
// Typical one-way milliseconds between a driver's coarse region and a room.
// Staging measurements where available, otherwise rounded estimates. They only
// rank homes, so rough values are enough. A hint is best effort.
const HOMES=['wnam','enam','weur','eeur','apac','oc'];
const MS={
  wnam:[10,33,75,90,60,75],
  enam:[33,10,52,65,90,105],
  weur:[75,52,10,25,83,138],
  eeur:[90,65,25,10,90,150],
  apac:[60,90,83,90,25,71],
  oc:  [75,105,138,150,71,10],
  sam: [90,60,100,120,160,160],
  afr: [150,120,75,80,130,180],
};
// Rooms do not run in these regions. This is where Cloudflare starts them.
const NEAR={sam:'enam',afr:'weur'};
const GAIN=40; // Average relay milliseconds that justify one reconnect.
export const MOVED=4001;

// Mean relay time over all pairs of drivers through a given home.
const relay=(regions,home)=>2*regions.reduce((sum,r)=>sum+MS[r][HOMES.indexOf(home)],0)/regions.length;
export function betterHome(regions,opened) {
  const current=NEAR[opened]??opened;
  if (regions.length<3 || !HOMES.includes(current) || !regions.every(r=>Object.hasOwn(MS,r))) return;
  const best=HOMES.reduce((a,b)=>relay(regions,b)<relay(regions,a)?b:a);
  if (relay(regions,current)-relay(regions,best)>=GAIN) return best;
}

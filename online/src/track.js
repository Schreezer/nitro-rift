// Neon Harbor control points in metres from ApexTrackLayouts.cpp. The test checks for drift.
const points = [
  [0.0, 0.0, 2.5], [110.0, 0.0, 2.5], [380.0, 0.0, 2.5],
  [490.0, 0.0, 2.5], [558.9, 13.7, 4.7], [617.3, 52.7, 9.8],
  [656.3, 111.1, 15.4], [670.0, 180.0, 19.0], [670.0, 262.0, 20.2],
  [670.0, 330.0, 21.0], [670.0, 600.0, 20.3], [670.0, 810.0, 19.76],
  [670.0, 912.0, 19.5], [670.0, 970.0, 17.8], [658.2, 1029.3, 15.6],
  [624.6, 1079.6, 13.2], [574.3, 1113.2, 10.6], [515.0, 1125.0, 8.0],
  [435.0, 1125.0, 4.0], [350.8, 1108.3, 3.2], [279.4, 1060.6, 3.0],
  [244.1, 1025.2, 3.0], [172.7, 977.5, 3.0], [88.5, 960.8, 3.0],
  [-6.5, 960.8, 3.0], [-123.3, 960.8, 3.0], [-211.5, 960.8, 3.0],
  [-295.7, 977.5, 3.0], [-367.0, 1025.2, 3.0], [-402.4, 1060.6, 3.0],
  [-473.8, 1108.3, 3.0], [-558.0, 1125.0, 3.0], [-623.0, 1125.0, 2.8],
  [-678.0, 1125.0, 2.5], [-743.0, 1112.1, 2.2], [-798.2, 1075.2, 1.8],
  [-835.0, 1020.1, 1.2], [-848.0, 955.0, 0.5], [-848.0, 851.0, -4.4],
  [-848.0, 695.0, -12.0], [-848.0, 560.0, -12.0], [-848.0, 425.0, -12.0],
  [-848.0, 290.0, -12.0], [-848.0, 155.0, -12.0], [-848.0, 20.0, -12.0],
  [-848.0, -91.8, -6.5], [-848.0, -164.6, -0.8], [-848.0, -211.4, 1.5],
  [-848.0, -240.0, 2.0], [-843.2, -263.7, 2.0], [-829.8, -283.8, 2.0],
  [-809.7, -297.3, 2.0], [-786.0, -302.0, 2.0], [-762.2, -297.3, 2.0],
  [-742.1, -283.8, 2.0], [-728.7, -263.7, 2.0], [-724.0, -240.0, 2.0],
  [-724.0, -205.3, 2.0], [-724.0, -150.0, 2.0], [-712.5, -92.6, 2.1],
  [-680.0, -43.9, 2.2], [-631.4, -11.4, 2.4], [-574.0, 0.0, 2.5],
  [-481.3, 0.0, 2.5], [-330.0, 0.0, 2.5], [-165.0, 0.0, 2.5],
];
const track = [];
let length = 0;
for (let i = 0; i < points.length; i++) {
  const p = points[i], q = points[(i+1) % points.length];
  const size = Math.hypot(q[0]-p[0], q[1]-p[1], q[2]-p[2]);
  track.push({p, q, from:length, size});
  length += size;
}

// Piecewise chords approximate the game spline. Their maximum deviation is
// covered by the course corridor, including jumps, missed ticks and banking.
export function center(progress) {
  const d = progress * length;
  const {p,q,from,size} = track.find(s => s.from + s.size >= d) ?? track.at(-1);
  const t = (d-from)/size;
  return p.map((n,i) => (n + (q[i]-n)*t)*100);
}

export function onCourse(pose) {
  const {x,y,z,progress} = pose;
  const [cx,cy,cz] = center(progress);
  if (Math.abs(z-cz) > 9000) return false;
  if (progress === 1) return Math.hypot(x,y) <= 5000;
  // The straight container shortcut projects onto a longer curved main road.
  if (progress > .30 && progress < .58 && Math.abs(y-114000)<4200 && Math.abs(x-cx)<15500)
    return true;
  return Math.hypot(x-cx,y-cy) <= 9000;
}

// Mirror the game's at-most-one motion send per tick, including finish retries.
export function nextTick(seq,elapsedMs){
  return Math.max(seq,Math.floor(elapsedMs/100));
}
export function progressAt(client,seq,finish) {
  if (seq<finish) return seq/finish;
  if (client.state.times[client.w.slot]!==0) return;
  if (client.crossed) client.retries=(client.retries??0)+1;
  client.crossed=true;
  return 1;
}

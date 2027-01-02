#!/usr/bin/env bash
# A rehearsal without the live service: run this commit's own race server (online/) on this throwaway machine and let the live
# address point to it, with a certificate this machine trusts. The game cannot tell and needs no test flag. Nothing is deployed.
# Does not show that the packaged certificate list accepts the real server: only the live test does.
set -euo pipefail; cd "$(dirname "$0")/../../online"; HOST=nitro-rift-online.pages.dev; W=/home/runner/local; mkdir -p $W
npm ci --silent --no-audit --no-fund
printf 'CODE_KEY=%s\n' "$(openssl rand -hex 32)" > .dev.vars
__VITE_ADDITIONAL_SERVER_ALLOWED_HOSTS=$HOST nohup npx vite dev --mode production --port 18787 --host 127.0.0.1 >$W/server.log 2>&1 &
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=Nitro rehearsal" -addext basicConstraints=critical,CA:TRUE -keyout $W/ca.key -out $W/ca.crt 2>/dev/null
openssl req -newkey rsa:2048 -nodes -subj "/CN=$HOST" -keyout $W/h.key -out $W/h.csr 2>/dev/null
openssl x509 -req -in $W/h.csr -CA $W/ca.crt -CAkey $W/ca.key -CAcreateserial -days 2 -extfile <(echo "subjectAltName=DNS:$HOST") -out $W/h.crt 2>/dev/null
cat $W/h.key $W/h.crt > $W/h.pem; sudo cp $W/ca.crt /usr/local/share/ca-certificates/nitro-rehearsal.crt; sudo update-ca-certificates >/dev/null
echo "127.0.0.1 $HOST" | sudo tee -a /etc/hosts >/dev/null
sudo nohup socat "OPENSSL-LISTEN:443,bind=127.0.0.1,cert=$W/h.pem,verify=0,fork,reuseaddr" TCP:127.0.0.1:18787 >$W/tls.log 2>&1 &
for _ in $(seq 1 60); do curl -fsS -m 3 "https://$HOST/health" 2>/dev/null && { echo; exit 0; }; sleep 1; done
echo "::error::the local race server did not start"; tail -20 $W/server.log $W/tls.log; exit 1

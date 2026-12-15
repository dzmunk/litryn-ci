#!/usr/bin/env bash
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
root=$(cat "$here/root-path"); node=$(cat "$here/node-path")
exec 9>"$root/run/control.lock"
flock -n 9 || { echo 'Another start/stop operation is running'; exit 1; }
live() {
  python3 - "$root" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1]);f=root/'run/server.pid'
if not f.exists():sys.exit(1)
pid=int(f.read_text());p=Path('/proc')/str(pid)/'cmdline'
if not p.exists():sys.exit(1)
a=p.read_bytes().split(b'\0')
if str(root).encode() not in a or not any(x.endswith(b'/server.mjs') and x.startswith(str(root).encode()+b'/hosting-releases/') for x in a):
 print('PID belongs to another process; refusing to use it',file=sys.stderr);sys.exit(2)
print(pid)
PY
}
case ${1:-status} in
 start)
  if pid=$(live); then echo "Already running: $pid"; exit 0; else status=$?; [[ $status == 1 ]] || exit "$status"; fi
  # Clean only scopes recorded in this installation after a prior abrupt exit.
  for entry in "$root"/run/sessions/*; do
    [[ -d $entry ]] || continue
    id=$(basename "$entry")
    [[ $id =~ ^[a-f0-9]{16}$ ]] || { echo 'Unexpected session directory'; exit 1; }
    state=$(systemctl --user show "litryn-session-$id.scope" --property=ActiveState --value)
    if [[ $state != inactive && $state != failed ]]; then
      systemctl --user stop "litryn-session-$id.scope"
    fi
    rm -rf -- "$entry"
  done
  nohup "$node" "$here/server.mjs" "$root" https://litryn.munkworks.org 8790 >>"$root/logs/host.log" 2>&1 9>&- </dev/null &
  pid=$!; printf '%s\n' "$pid" > "$root/run/server.pid"
  for ((i=0;i<40;i++)); do
    kill -0 "$pid" 2>/dev/null || { echo "Startup failed; see $root/logs/host.log"; exit 1; }
    if curl -fs -H 'Host: litryn.munkworks.org' http://127.0.0.1:8790/health | python3 -c 'import json,sys; assert json.load(sys.stdin)["pid"]==int(sys.argv[1])' "$pid" 2>/dev/null; then
      echo "Running: $pid. Public URL requires the nginx/HTTPS setup: https://litryn.munkworks.org"; exit 0
    fi
    sleep .25
  done
  echo "Startup did not become ready; see $root/logs/host.log"; exit 1
  ;;
 stop)
  if pid=$(live); then
    echo 'Stopping: in-memory visitor documents will be discarded.'
    kill -TERM "$pid"
    for ((i=0;i<40;i++)); do if ! live >/dev/null; then rm -f "$root/run/server.pid"; echo Stopped; exit 0; fi; sleep .25; done
    echo 'Still stopping; inspect host.log. No forced termination performed.'; exit 1
  else status=$?; [[ $status == 1 ]] || exit "$status"; echo 'Not running'; fi
  ;;
 status) if pid=$(live); then echo "Running: $pid"; else status=$?; [[ $status == 1 ]] || exit "$status"; echo 'Not running'; fi; readlink "$root/current" ;;
 *) echo "Usage: $0 {start|stop|status}"; exit 2 ;;
esac

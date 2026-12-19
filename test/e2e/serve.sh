#!/bin/sh
# test/e2e/serve.sh start|stop -- test/e2e/server.py for WORK, on PORT (18765)
here=$(cd "$(dirname "$0")" && pwd)
W=${WORK:?WORK}
port=${PORT:-18765}
case $1 in
start) python3 -I "$here/server.py" "$W/site" "$port" "$W/faults.json" "$W/server.log" > "$W/server.out" 2>&1 &
       echo $! > "$W/server.pid"
       i=0; until curl -s -o /dev/null "http://127.0.0.1:$port/site/registry.json" || [ $i -gt 50 ]; do i=$((i+1)); sleep 0.1; done ;;
stop) [ -f "$W/server.pid" ] && kill "$(cat "$W/server.pid")" 2>/dev/null; rm -f "$W/server.pid" ;;
esac

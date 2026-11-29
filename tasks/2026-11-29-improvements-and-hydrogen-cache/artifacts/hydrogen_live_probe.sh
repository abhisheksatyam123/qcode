#!/bin/bash
# Live probe: 2 fresh normal-mode sessions on :9080, 2 turns each, antigravity:gemini-4-hydrogen-sonar.
# Reads per-call "Token usage - prompt: N, cached: M" from the per-session server log, then deletes the sessions.
S=http://127.0.0.1:9080; LOG=/home/abhi/project/qcode/logs
for n in 1 2; do
  sid=$(curl -s -X POST $S/sessions -H 'content-type: application/json' -d '{"workspace":"/home/abhi/tmp","provider":"antigravity","model":"gemini-4-hydrogen-sonar","agent_mode":"normal"}' | python3 -c 'import sys,json;print(json.load(sys.stdin)["id"])')
  for t in 1 2; do
    timeout 120 curl -sN -X POST $S/session/$sid/generate -H 'content-type: application/json' \
      -d "{\"text\":\"Cache probe turn $t. Reply with exactly the word OK and do not use any tools.\",\"provider\":\"antigravity\",\"model\":\"gemini-4-hydrogen-sonar\"}" > /tmp/hprobe_${n}_$t.txt
    sleep 2
  done
  echo "session $n ($sid):"; grep -h "Token usage - prompt" $LOG/qcode-server-$sid.log | sed 's/.*Token usage - /  /'
  grep -ho '"message":"[^"]*"' /tmp/hprobe_${n}_*.txt | grep -iv heartbeat | head -2
  curl -s -X DELETE $S/session/$sid -o /dev/null -w "  deleted %{http_code}\n"
done

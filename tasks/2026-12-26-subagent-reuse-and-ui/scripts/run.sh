#!/bin/bash
# Isolated end-to-end run on ports 9192/9193; never touches the real server or database.
T=$(cd "$(dirname "$0")/.." && pwd); R=$(cd "$T/../.." && pwd); H=$(mktemp -d /tmp/qc-reuse.XXXX)
mkdir -p $H/ws $H/.config/opencode
export HOME_REAL=$HOME LLM_LOG=$H/llm.log OUT=$T/artifacts WS=$H/ws
echo '{"provider":{"fake":{"npm":"@ai-sdk/openai-compatible","name":"Fake","options":{"baseURL":"http://127.0.0.1:9193/v1","apiKey":"x"},"models":{"fake-model":{"name":"fake-model","tool_call":true,"limit":{"context":100000,"output":4000}}}}}}' > $H/.config/opencode/opencode.json
B=$HOME_REAL/.bun/bin/bun
$B $T/scripts/fake-llm.ts & L=$!
(cd $H/ws && exec env HOME=$H XDG_CONFIG_HOME=$H/.config XDG_DATA_HOME=$H/.local/share XDG_STATE_HOME=$H/.local/state XDG_CACHE_HOME=$H/.cache QCODE_DB_PATH=$H/q.db OPENCODE_CONFIG=$H/.config/opencode/opencode.json $R/build/host-release/apps/qcode/qcode serve --host 127.0.0.1 --port 9192) > $H/server.log 2>&1 & S=$!
trap "kill $L $S" EXIT
sleep 2; timeout 90 $B $T/scripts/e2e.ts; rc=$?
[ $rc = 0 ] || { tail -15 $H/server.log; tail -5 $H/llm.log | cut -c1-600; }
exit $rc

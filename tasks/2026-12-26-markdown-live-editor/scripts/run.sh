#!/bin/bash
# Isolated browser test of the markdown editor on port 9194; never touches the real server or database.
T=$(cd "$(dirname "$0")/.." && pwd); R=$(cd "$T/../.." && pwd); H=$(mktemp -d /tmp/qc-md.XXXX); mkdir -p $H/ws $H/.config/opencode
echo '{"provider":{"fake":{"npm":"@ai-sdk/openai-compatible","name":"Fake","options":{"baseURL":"http://127.0.0.1:9/v1","apiKey":"x"},"models":{"fake-model":{"name":"fake-model"}}}}}' > $H/.config/opencode/opencode.json
export HOME_REAL=$HOME OUT=$T/artifacts WS=$H/ws
cmake --build $R/build/host-release --target qcode-webui-assets | tail -1
(cd $H/ws && exec env HOME=$H XDG_CONFIG_HOME=$H/.config XDG_DATA_HOME=$H/.local/share XDG_STATE_HOME=$H/.local/state XDG_CACHE_HOME=$H/.cache OPENCODE_CONFIG=$H/.config/opencode/opencode.json QCODE_DB_PATH=$H/q.db $R/build/host-release/apps/qcode/qcode serve --host 127.0.0.1 --port 9194) > $H/server.log 2>&1 & S=$!
trap "kill $S" EXIT
sleep 2; timeout 100 $HOME/.bun/bin/bun $T/scripts/e2e.ts; rc=$?
[ $rc = 0 ] || tail -5 $H/server.log
exit $rc

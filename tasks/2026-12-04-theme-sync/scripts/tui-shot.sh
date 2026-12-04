#!/bin/sh
# usage: tui-shot.sh <theme>   -> /tmp/qc-test/tui-<theme>.ansi
THEME=$1; FILTER=$2; T="tmux -L qctest"; B=/home/abhi/projects/qcode/build/host-release/apps/qcode/qcode
$T kill-server 2>/dev/null
$T new-session -d -s t -x 110 -y 40 "env HOME=/tmp/qc-test/home XDG_CONFIG_HOME=/tmp/qc-test/home/.config XDG_DATA_HOME=/tmp/qc-test/home/.local/share XDG_STATE_HOME=/tmp/qc-test/home/.local/state XDG_CACHE_HOME=/tmp/qc-test/home/.cache TERM=xterm-256color COLORTERM=truecolor $B tui"
sleep 2.5
# theme picker: open, filter by exact id, select
$T send-keys -t t "/theme"; sleep 0.4; $T send-keys -t t Enter; sleep 1
$T send-keys -t t -l "$FILTER"; sleep 0.4; $T send-keys -t t Enter; sleep 1
$T send-keys -t t "show me the theme check"; sleep 0.3; $T send-keys -t t Enter; sleep 4
$T capture-pane -p -e -t t > /tmp/qc-test/tui-$THEME.ansi
$T capture-pane -p -t t | grep -E 'Theme changed|Unknown theme|Current theme' | head -2
$T kill-server

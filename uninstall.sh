#!/bin/sh
set -eu

PREFIX="${M4_MONITOR_PREFIX:-$HOME/.local/bin}"
TARGET="$PREFIX/m4-monitor"

if [ -e "$TARGET" ]; then
    rm -f "$TARGET"
    echo "Removed $TARGET"
else
    echo "Not installed at $TARGET"
fi

if [ "$(uname -s)" = "Darwin" ]; then
    AWAKE_APP="${M4_AWAKE_APP_DIR:-$HOME/Applications}/M4 Awake.app"
    if [ -e "$AWAKE_APP" ]; then
        rm -rf "$AWAKE_APP"
        echo "Removed $AWAKE_APP"
    fi
fi

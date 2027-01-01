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
    EMBER_APP="${EMBER_APP_DIR:-$HOME/Applications}/Ember.app"
    if [ -e "$EMBER_APP" ]; then
        rm -rf "$EMBER_APP"
        echo "Removed $EMBER_APP"
    fi
fi

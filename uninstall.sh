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
    if [ -L "$EMBER_APP" ]; then echo "Refusing Ember.app symlink" >&2; exit 1; fi
    if [ -e "$EMBER_APP" ]; then
        bid="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$EMBER_APP/Contents/Info.plist" 2>/dev/null || true)"
        if [ "$bid" != "io.github.mun1r.ember" ]; then
            echo "Refusing to remove non-Ember app at $EMBER_APP" >&2
            exit 1
        fi
        rm -rf "$EMBER_APP"
        echo "Removed $EMBER_APP"
    fi
    sh "$(dirname "$0")/dashboard/bundle.sh" uninstall "${NADI_APP_DIR:-${EMBER_APP_DIR:-$HOME/Applications}}"
fi

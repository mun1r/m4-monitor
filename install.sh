#!/bin/sh
set -eu

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PREFIX="${M4_MONITOR_PREFIX:-$HOME/.local/bin}"
CC="${CC:-cc}"

if ! command -v "$CC" >/dev/null 2>&1; then
    echo "m4-monitor: C compiler '$CC' not found (install Xcode Command Line Tools on macOS or gcc/clang on Linux)." >&2
    exit 1
fi

cd "$ROOT"
make CC="$CC" test
make CC="$CC" all
./build/m4-monitor --version
make CC="$CC" PREFIX="$PREFIX" install

if [ "$(uname -s)" = "Darwin" ]; then
    EMBER_APP_DIR="${EMBER_APP_DIR:-$HOME/Applications}"
    make CC="$CC" menubar
    "./build/Ember.app/Contents/MacOS/ember" --version
    make CC="$CC" EMBER_APP_DIR="$EMBER_APP_DIR" install-menubar
    if [ "${INSTALL_NADI:-1}" = 1 ]; then
        make CC="$CC" NADI_APP_DIR="${NADI_APP_DIR:-$EMBER_APP_DIR}" install-nadi
    fi
fi

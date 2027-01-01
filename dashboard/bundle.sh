#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
dest=$2
app="$dest/Nadi.app"
validate() {
    if [ -L "$1" ] || [ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$1/Contents/Info.plist" 2>/dev/null || true)" != io.github.mun1r.nadi ]; then
        echo "Refusing to replace or remove unrecognized app at $1" >&2
        exit 1
    fi
}

case "$1" in
    build)
        swift build --package-path dashboard -c release --product M4Dashboard
        bin=$(swift build --package-path dashboard -c release --show-bin-path)
        ;;
    install) validate build/Nadi.app ;;
    uninstall)
        if [ -e "$app" ] || [ -L "$app" ]; then
            validate "$app"
            rm -rf "$app"
        fi
        exit 0 ;;
    *) exit 2 ;;
esac

mkdir -p "$dest"
if [ -e "$app" ] || [ -L "$app" ]; then validate "$app"; fi
stage=$(mktemp -d "$dest/.Nadi.XXXXXXXX")
trap 'if [ ! -e "$stage/old" ]; then rm -rf "$stage"; fi' EXIT
new="$stage/Nadi.app"
if [ "$1" = build ]; then
    c="$new/Contents"
    mkdir -p "$c/MacOS" "$c/Helpers" "$c/Resources"
    sed "s/@VERSION@/$3/g" dashboard/Info.plist.in > "$c/Info.plist"
    plutil -lint "$c/Info.plist"
    install -m 755 "$bin/M4Dashboard" "$c/MacOS/Nadi"
    install -m 755 build/app-sampler "$c/Helpers/m4-monitor"
    cp dashboard/Sources/M4Dashboard/Island.html dashboard/Nadi.icns NOTICE LICENSE "$c/Resources/"
    cp dashboard/.build/checkouts/ZeroKit/LICENSE "$c/Resources/ZeroKit-LICENSE"
    for resource in "$bin"/*.bundle; do
        [ -d "$resource" ] || continue
        ditto "$resource" "$c/Resources/$(basename "$resource")"
    done
    codesign --force --sign - "$c/Helpers/m4-monitor"
    codesign --force --sign - "$new"
else
    ditto build/Nadi.app "$new"
fi
codesign --verify --deep --strict "$new"
if [ -e "$app" ]; then mv "$app" "$stage/old"; fi
if ! mv "$new" "$app"; then
    if [ -e "$stage/old" ]; then mv "$stage/old" "$app"; fi
    exit 1
fi
rm -rf "$stage/old"
echo "Ready: $app"

#!/bin/bash
set -euo pipefail
root=${Q1VIEW_HEIF_ROOT:?}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ditto -x -k "$1" "$work"
app="$work/q1view_viewer_qt.app"
bin="$app/Contents/MacOS/q1view_viewer_qt"
codesign --verify --deep "$app"
lipo "$bin" -verify_arch x86_64
for codec in heif de265 aom; do
    ls "$app"/Contents/Frameworks/lib"$codec".*.dylib
done
for notice in "$root"/notices/*; do
    cmp "$notice" "$app/Contents/Resources/Codecs/${notice##*/}"
done
# Inspect all Mach-O load commands, including LC_RPATH, not just the executable.
while IFS= read -r -d '' file; do
    if [[ $(file -b "$file") == *Mach-O* ]]; then
        if otool -l "$file" | grep -E '(/usr/local/|/opt/homebrew/|/Cellar/|/q1view-codecs/|/Users/runner/)' ; then
            echo "External dependency in $file" >&2
            exit 1
        fi
    fi
done < <(find "$app" -type f -print0)

run() {
    echo "Checking $*"
    # macdeployqt ships the native Cocoa platform, not the build-tree offscreen plugin.
    env -i HOME="$work" PATH=/usr/bin:/bin DYLD_PRINT_LIBRARIES=1 \
        "$bin" --selftest "$@" 2>"$work/load.log" || {
        cat "$work/load.log" >&2
        return 1
    }
}
run Tests/fixtures/sample_16x16.png
run --raw --width 16 --height 16 --format yuv420 Tests/fixtures/raw/gradient_16x16.yuv420
for format in heic avif; do
    run "$root/samples/example.$format"
    for codec in heif de265 aom; do
        grep -F "Contents/Frameworks/lib$codec." "$work/load.log"
    done
done

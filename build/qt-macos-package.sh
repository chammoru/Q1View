#!/bin/bash
set -euo pipefail
root=${Q1VIEW_HEIF_ROOT:?}
zip=$1
app=$(find build -type d -name q1view_viewer_qt.app -print -quit)
test -n "$app"
contents="$app/Contents"
bin="$contents/MacOS/q1view_viewer_qt"
frameworks="$contents/Frameworks"
macdeployqt "$app" -verbose=1
cp assets/fonts/Pretendard-LICENSE.txt "$contents/Resources/"
cp -R "$root/notices" "$contents/Resources/Codecs"

# Use the actual install names, not the unversioned development symlinks.
for codec in heif de265 aom; do
    lib="$root/lib/lib$codec.dylib"
    name=$(otool -D "$lib" | sed -n '2p')
    [[ "$name" == @rpath/* ]]
    cp "$lib" "$frameworks/${name##*/}"
done
if otool -l "$bin" | grep -F "$root/lib (offset" >/dev/null; then
    install_name_tool -delete_rpath "$root/lib" "$bin"
fi
if ! otool -l "$bin" | grep -F '@executable_path/../Frameworks' >/dev/null; then
    install_name_tool -add_rpath @executable_path/../Frameworks "$bin"
fi
codesign --force --deep --sign - "$app"
mkdir -p "$(dirname "$zip")"
ditto -c -k --sequesterRsrc --keepParent "$app" "$zip"

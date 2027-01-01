# HEIF support

Q1View decodes HEIF/HEIC files through `q1::imreadW()`.

The normal OpenCV decoder is tried first. If OpenCV cannot decode the buffer and
the file is an ISO BMFF HEIF-style image, Q1View falls back to libheif when the
build is configured with `Q1VIEW_HEIF_ROOT`.

## Windows build

For x64 builds, Q1View enables HEIF support automatically. If `Q1VIEW_HEIF_ROOT`
is not set, MSBuild restores a prebuilt HEIF dependency archive into
`.deps\libheif-decode-av1-x64-windows`.

`Q1VIEW_HEIF_ROOT` can still be set manually to a libheif installation root that
contains `include`, `lib`, and `bin` directories.

Default archive:
- GitHub release tag: `deps-libheif-decode-av1-x64-windows`
- Asset: `Q1View-libheif-decode-av1-x64-windows.zip`

Overrides:
- `Q1VIEW_HEIF_ROOT`: use an already extracted libheif install root.
- `Q1VIEW_HEIF_ARCHIVE`: use a local dependency zip.
- `Q1VIEW_HEIF_URL`: use a custom dependency zip URL.
- `Q1VIEW_HEIF_SHA256`: verify the zip with a pinned SHA256.

To create or refresh the dependency archive, run the **Build HEIF Dependency**
workflow manually. It installs `libheif` through vcpkg with default features
disabled and the `aom` feature enabled, uploads the zip to a GitHub release, and
writes the SHA256 in the release notes. That keeps HEVC decoding through
libde265, adds AV1-backed AVIF decoding through aom, and excludes the x265 HEVC
encoder DLL.

Example local setup:

```powershell
msbuild Viewer\Viewer.sln /m /restore /p:Configuration=Release /p:Platform=x64
msbuild Comparator\Comparator.sln /m /restore /p:Configuration=Release /p:Platform=x64
```

The build copies the libheif runtime DLLs from `Q1VIEW_HEIF_ROOT\bin` next to
`Viewer.exe` and `Comparator.exe`.

## Qt Viewer on Intel macOS

The Qt CI and release workflows use the same decoder build. From the repository root on Intel macOS with Xcode command line tools, CMake, NASM and Qt 6.5.3 (including Qt Multimedia and macdeployqt) on PATH, run:

```bash
export Q1VIEW_HEIF_ROOT="$(mktemp -d)/q1view-codecs"
bash build/qt-macos-codecs.sh "$Q1VIEW_HEIF_ROOT"
cmake -S . -B build -DQ1VIEW_BUILD_SMOKE_TEST=OFF -DQ1VIEW_BUILD_QT_VIEWER=ON
cmake --build build --config Release --target q1view_viewer_qt --parallel
ctest --test-dir build -C Release --output-on-failure
bash build/qt-macos-package.sh dist/viewer.zip
bash build/qt-macos-verify.sh dist/viewer.zip
```

The script checks the source archives against pinned SHA-256 hashes and builds shared libheif, libde265 (HEVC) and libaom (AV1) with no encoder or external codec plugins. The app includes the license and patent notices and the build script under Contents/Resources/Codecs. The upstream examples are test inputs only. The cache key includes the platform, architecture and script hash. Change the script when updating the pinned versions or build options. A cache miss rebuilds the prefix; no dependency release is required.

Verification extracts the ZIP, checks the Intel executable, signature, bundled libraries and Mach-O paths, then runs the packaged viewer with a clean environment on PNG, raw YUV, HEIC and AVIF. The macOS runner itself still has Homebrew installed.

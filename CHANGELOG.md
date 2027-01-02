# Changelog

All notable changes to Q1View are documented here. Releases follow [semantic versioning](https://semver.org/) and are published to the [GitHub Releases page](https://github.com/chammoru/Q1View/releases).

---

## [Unreleased]

### Fixed

- Windows Viewer and Comparator: use presentation timestamps for more accurate seeking in video-only AVC Matroska files with unique, increasing frame times.

- Windows Viewer and Comparator: reduce seek delays in constant-rate HEVC videos with open GOPs and sync sample groups.

- Viewer: keep audio aligned after seeking in fragmented MP4 videos.

- Windows Comparator: fix incorrect pixels and possible memory corruption when resizing RAW sources whose width is not a multiple of four.

- Windows Viewer and Comparator: improve frame seeking in fragmented MP4 files and videos with edit lists, and align Viewer audio when the video track starts late.

- Windows Viewer: use the arrow keys to step past missing frames in indexed videos when the decoder can continue past them, without displaying a picture under the wrong frame number.

---

## [2.8.10] — 2026-12-31

### Changed

- Windows Comparator: reduce frame copying during navigation and playback, especially when comparing 4K videos.

- Windows Viewer and Comparator: reduce delays when switching files, seeking again, or closing the app during a long seek in indexed constant-frame-rate videos.

---

## [2.8.9] — 2026-12-31

### Changed

- Windows Viewer and Comparator: seek through videos in the background and show the latest requested frame when navigating rapidly.

---

## [2.8.8] — 2026-12-30

### Fixed

- Windows Viewer and Comparator: preserve the frame count and duration after seeking in variable-frame-rate videos so playback reaches the last frame and replay from Home includes the entire video.

- Windows Viewer and Comparator: use MP4 keyframes and presentation timestamps for accurate seeking and playback resume across long idle sections, and reuse cached LPIPS scores only for known frame positions.

---

## [2.8.7] — 2026-12-29

### Fixed

- Windows Viewer and Comparator: update software video decoding to OpenCV 4.14.0 and correct last-frame navigation for variable-frame-rate video, including clips with audio before video.

---

## [2.8.6] — 2026-12-28

### Fixed

- Windows Viewer and Comparator: fix crashes when closing the main window and when Viewer recreates or releases its drawing buffer after resizing.

- Windows Viewer and Comparator: check image signatures before loading file contents so opening or switching large videos no longer reads the entire video into memory to test for a still image.

- Windows Viewer: keep Page Up, Page Down, Home and End responsive in large folders and refresh the file list on navigation after two seconds even when a network share misses change notifications.

- Windows Comparator: display selected still images while discovering matching sequence frames in the background, then update the timeline without changing the displayed images.

---

## [2.8.5] — 2026-10-25

### Changed

- Windows Viewer: show representative filenames and expandable target paths before moving Browse selections to the Recycle Bin, keep Cancel as the default action, and report actual partial failures with failed filenames and available Windows error details. (#127)

### Tests

- Windows Viewer: extend Gallery caption fallback coverage across actual card widths, all five grid sizes, DPI/text scales and both themes; verify native Windows scaling, enlarged text and high contrast without changing source images or selection. (#122)

---

## [2.8.4] — 2026-10-25

### Changed

- Windows Viewer: align Gallery folder and drive names at the top left while keeping [..] centered; retain existing card sizes and fonts and avoid drawing partial final caption lines. (part of #122)

- Windows Viewer: expose full Gallery folder and file names, focus, selection and existing open/scroll actions through Windows UI Automation, with safe invalidation of removed or replaced items. (part of #122)

### Fixed

- Windows Viewer: retain image zoom, pan, rotation, selection regions and paused/playing frame state when recycling the displayed file fails; preserve Browse keyboard focus after successful deletion and reset the status bar when the last image is removed.

---

## [2.8.3] — 2026-10-19

### Changed

- Windows Viewer: show the current Browse folder in a distinct, medium-weight header with a neutral background and thin separator above both list and grid views, with compact path text and keyboard-accessible full-path copying; keep parent and drive navigation unchanged. (#121)

### Fixed

- Windows Viewer: prepare directory listings before replacing Browse contents, preserving the previous folder, selection, scroll and image on access or device failures; explain explicit failures without repeated background-refresh dialogs and discard superseded navigation results. (#121)

---

## [2.8.2] — 2026-10-19

### Changed

- Windows Viewer: retain direct resolution, color-space and FPS menus; show sampling at bottom left and zoom at bottom right. Simplify Options and Browse without duplicate Open/Browser, View/More or Fit/100% controls. (#120)

- Windows Viewer and Comparator: add Selection Mode to Options, retaining S/context shortcuts and matching checks. Add Viewer window synchronization to Options; keep Comparator Clear Selection in its context menu/Esc.

### Fixed

- Viewer: autoplay videos and multi-frame RAW on open and Page Up/Page Down, honoring the saved setting without resizing the window. Keep single frames and internal reloads paused.

- Viewer: allow supported Y4M/.yuv resolution and color-space reinterpretation with correct frame boundaries, FPS, seeking and autoplay; refresh RAW menu labels after changes.

- Viewer and Comparator: prevent hover/arrow navigation from executing commands; unify Viewer context-menu fonts/colors and remove dashed disabled outlines while retaining keyboard focus.

- Viewer: keep Compare enabled without a file, opening an empty Comparator; avoid full menu scans when idle command availability is unchanged.

---

## [2.8.1] — 2026-10-18

### Changed

- Windows Viewer and Comparator: share availability checks for existing RAW interpretation, copy/paste, comparison-file and clear-selection commands; align disabled menu state, execution guards and contextual help. Comparator source format menus use native accessible buttons with release/keyboard activation, measured hit targets and consistent hover, pressed, disabled and focus feedback. (#119)

### Fixed

- Windows Comparator: normalize relative command-line file paths before document/MRU and source loading, avoiding a startup argument error when opening multiple images with relative paths.

---

## [2.8.0] — 2026-10-14

### Added

- Windows Comparator: compare up to four sources against reference A, with independent A/B, A/C and A/D PSNR, SSIM, LPIPS and ROI results directly under each candidate, separate sequence graphs, and four Timeline lanes. Pair-specific frame ranges and shared reference decoding avoid repeated work. (#139)

- Windows Viewer and Comparator: choose shared System, Light or Dark colors from Viewer's Options > Theme. Comparator follows automatically, including its Timeline scrollbar. UI and image-surround colors change together, respecting Windows high contrast without changing image pixels or media state. (#118)

### Fixed

- Comparator: keep useful image space in small high-DPI windows with wrapped menus and scrollable results/graphs; prevent negative canvas heights.

- Comparator: flag unaligned frames, refresh only affected pairs after seeking/reloading, preserve other results, and reject superseded requests. (#139)

- Viewer and Comparator: eliminate bright flashes in Help/zoom menus, result controls and empty/loading views; preserve keyboard/accessibility behavior and stable menu placement.

Native display checks passed at 100–175%; 200% layout/font calculations passed, but native 200% display testing remains unverified on this PC.

---

## [2.7.28] — 2026-10-11

### Changed

- Windows Viewer: open an empty/default session with a DPI-scaled 800×600-class viewing area and measured single-row menu clearance, bounded by the monitor work area; increase the initial RAW/image resolution to 800×600 pixels, keep Qt defaults unchanged, and preserve narrow-window menu wrapping and the drawer inside the existing window. (issue #136)

---

## [2.7.27] — 2026-10-04

### Changed
- Windows Viewer and Comparator: finish Pretendard typography for help prose, align shortcut columns using measured text with wrapping and scroll access, and share DPI/system-text-size-aware font roles while keeping numeric monospace and native Windows fonts. (issue #117)

- Windows Viewer and Comparator: use normal-weight Pretendard in the main application menus with wider horizontal spacing and roomier dropdown rows, preserving native menu tracking, command shortcuts, selection states and accessible names. (issue #117)

- Windows Viewer and Comparator: match window titles to 14 DIP Pretendard menus using a client-painted title with native DWM window buttons, accessible menu buttons, wrapped narrow-window menu rows and retained popup commands; preserve the same application menu across Viewer full-screen transitions and use the native frame in high-contrast mode. (issue #117)

- Windows Comparator: apply the shared Pretendard popup typography to pane color-format selection and pane context menus, which are independent of the main application menu. (issue #117)

- Windows Comparator: limit the metrics graph to one third of the content height so enlarged Windows text leaves useful space for the compared images. (issue #117)

---

## [2.7.26] — 2026-09-27

### Fixed
- Windows Viewer: automatically refresh the left drawer after files or folders are added, removed, or renamed in its current directory, while preserving the selection. (issue #109)

---

## [2.7.25] — 2026-09-25

### Added
- Windows Viewer: show Compare selected files for two to four selected media items, open them in Comparator, and hide single-file actions while multiple items are selected.

### Fixed
- Windows Viewer: make `E` drawer toggles atomic so high-resolution images are not repeatedly resized and repainted alongside thumbnail loading, while preserving docked-panel refitting, manual zoom position, keyboard focus, and one-toggle-per-keypress behavior.

---

## [2.7.24] — 2026-09-25

### Added
- Viewer: select multiple visible media files in the Windows compact list and gallery grid or the Qt drawer with Ctrl+click, Shift+click, or Ctrl+A, then move them to the Recycle Bin or platform trash from the count-labeled context command or Delete key after confirmation. Folder entries are excluded; active photos and playing videos release their sources before recycling and continue to the next surviving media item, while partial failures leave unsuccessful files in place. (issue #101)

---

## [2.7.23] — 2026-09-18

### Fixed
- Windows Viewer: show a visible `[..]` parent entry at drive and UNC share roots; activating it opens the logical-drive chooser so users can switch volumes without relying on a keyboard shortcut. (issue #107 follow-up)

---

## [2.7.22] — 2026-09-16

### Fixed
- Windows Comparator: opening multiple still images from the same folder now skips pairwise image-sequence detection and treats each selected file as a single comparison image, avoiding repeated full-folder decoding while preserving sequence comparison for representative images selected from different folders. (issue #107)

---

## [2.7.21] — 2026-09-16

### Changed
- Windows Viewer: wrap long folder names across the available gallery-card height and add an ellipsis only at the end of the final visible line, matching the DirectWrite and GDI fallback renderers.

---

## [2.7.20] — 2026-09-13

### Changed
- Windows: increase the optical weight of the Viewer and Comparator Q1 application marks at native 16–64 px sizes and across Store/MSIX app-logo variants, while preserving the approved 128/256 px proportions and leaving photo, video, and raw file-association icons unchanged. (issue #102)
- Windows Viewer and Comparator: use bundled Pretendard Variable for directly drawn interface text such as empty states, progress, controls, status, timeline, and metric labels; retain the fixed-width font for pixel values, coordinates, and shortcut tables where column alignment is functional.
- Windows Viewer: route drawer-list and gallery-grid keyboard messages through the frame accelerator table so application shortcuts, including `E` and `?`, remain available while browsing; show logical drives in the top-level list and grid, while Backspace or Alt+Up at a drive root returns to that chooser.

---

## [2.7.19] — 2026-09-11

### Changed
- Viewer: make thumbnail grids media-focused by hiding documents, archives, raw inputs, and videos that cannot produce a useful preview while retaining broken supported images and the complete compact list; replace decorative folder artwork with accent-colored `[Folder name]` and `[..]` typography; and bundle Pretendard Variable for balanced 13 px Korean/Latin labels with DPI-aware sizing in the MFC and Qt drawers. (issue #100)

---

## [2.7.18] — 2026-09-09

### Added
- Viewer: add safe thumbnail-drawer context actions for opening files/folders, copying files or paths, revealing items in File Explorer, and showing native Windows properties. A consistent `..` folder card is the first tile at every thumbnail size and returns to the parent while selecting the child just left; Backspace and Alt+Up provide the same navigation without disturbing active playback, zoom, or window geometry, with equivalent behavior and platform-appropriate actions in Qt. (issue #99)

---

## [2.7.17] — 2026-09-06

### Fixed
- Windows Viewer: honor cardinal MP4/MOV video-track display matrices so portrait videos open, play, seek, and step at the intended orientation, with a cache-tiled parallel BGR rotation path that keeps the added per-frame cost low.
- Windows Viewer: detect studio-range BT.2020 HLG video metadata and apply an ITU-R BT.2446-based HDR-to-SDR color transform with 203-to-100-nit reference-white adaptation, correcting the washed-out OpenCV 4.3 output while a fused tone-map/rotation path limits the cost for portrait video.
- Windows Viewer: stop and join the active decoder before releasing its video capture when a playing document is replaced through drag-and-drop, File Open, recent files, or thumbnail activation, preventing an intermittent use-after-release crash.

---

## [2.7.16] — 2026-09-05

### Changed
- Windows Viewer: gallery thumbnail sizes now transition on a dedicated Direct2D/D3D11 canvas, reusing bounded thumbnail caches and preserving selection across repeated Ctrl+wheel input without rebuilding the folder; compact list mode remains available. (issue #81; physical 4K/DPI validation pending)

---

## [2.7.15] — 2026-09-05

### Changed
- Viewer: replace the two-state interpolation toggle with synchronized Auto, Smooth (Bilinear), and Pixel Exact (Nearest) image-scaling modes in both MFC and Qt, with radio-menu selection, persistent magnification/status labels, 1.5-second `I`-key feedback, and updated shortcut help; Auto now uses bilinear sampling for moderate still-image reductions such as scanned documents, area sampling for reductions of 2x or more, and nearest sampling for pixel inspection and timed sources.

---

## [2.7.14] — 2026-09-05

### Changed
- Icons: increase the filled visual area and small-size stroke weight of the Bright Sky Q1 Viewer and Comparator marks so they match the perceived size of neighboring Windows taskbar icons while retaining the existing icon slot dimensions.
- Viewer: Auto Fit now uses a cached area-resampling pass for oversized single-frame images, reducing downscale aliasing and moire without adding work to video playback or changing manual zoom behavior.

---

## [2.7.13] — 2026-08-30

### Changed
- Icons: Viewer, Comparator, Start, taskbar, Microsoft Store, and package surfaces now use the cohesive Bright Sky Q1 identity, with native artwork generated independently for every required Windows icon size. (issue #95)
- File associations: photo, video, and raw-frame formats now use coordinated purpose-specific document icons; video formats are also registered as supported handlers in both MSIX and Inno Setup packages. (issue #95)

### Packaging
- Release builds now regenerate and verify every ICO, SVG, Store/MSIX scale asset, and unplated target-size icon before compilation; MSIX packaging continues to build `resources.pri` with `makepri.exe` so Windows resolves the new taskbar and association assets instead of retaining or plating a fallback icon. (issue #95)

---

## [2.7.12] — 2026-08-29

### Changed
- Viewer: the thumbnail browser now opens on the left in both the MFC and Qt front ends, while the fixed outer window, drawer width, manual zoom scale, image-space focal point, fit behavior, synchronized view state, and video playback remain stable across drawer toggles and divider resizing; during active MFC video playback the drawer switches directly to its final layout instead of running a splitter animation that can starve 60 fps presentation, preserves the subject's desktop position, clears newly exposed canvas edges, and holds the last composed frame above the separate MFC and DXGI surfaces until the final layout is ready so no striped or partial transition frame reaches the display. (issue #96)

---

## [2.7.11] — 2026-08-23

### Added
- Viewer: explicitly opened videos now begin playing automatically after their first valid frame is presented; the persistent `File > Autoplay Videos When Opened` option is enabled by default, while folder navigation and automatic reloads remain paused. (issue #89)

---

## [2.7.10] — 2026-08-19

### Packaging
- Microsoft Store releases now pin MSStore CLI v0.4.0 and pass an explicit 600-second package upload timeout, avoiding the CLI's zero-second default timeout regression.

---

## [2.7.9] — 2026-08-19

### Fixed
- Viewer: completed frames are now presented atomically through a DXGI flip-model swap chain, removing the double-DWM-wait bottleneck that limited 60 fps video to roughly 30 displayed frames per second; the verified GDI path remains available as a fallback, and unrotated OpenCV video decodes directly into the playback buffer to sustain real-time 59.94 fps presentation. (issue #90)

---

## [2.7.8] — 2026-08-18

### Fixed
- Viewer: pausing video now preserves the exact last-presented pixels instead of seeking and decoding the nominal current frame again; OpenCV video reads are also validated so failed or empty frames cannot advance playback or frame-step bookkeeping. (issue #91)

---

## [2.7.7] — 2026-08-03

### Fixed
- Viewer: video playback now waits for one extra desktop composition pass after presenting each frame, eliminating the horizontal seam that remained on the affected large/4K display after the v2.7.4 presentation fix; a future DXGI flip-model backend is tracked separately in issue #90. (issue #88)

### Packaging
- Microsoft Store release automation now retries submission metadata reads, keeps command results separate while streaming non-captured CLI output live, reapplies listing metadata after recovery restaging, and gives actionable Partner Center guidance when a recovered publish still fails.

---

## [2.7.6] — 2026-07-11

### Packaging
- Microsoft Store release automation now uses longer backoff and additional retries around Partner Center submission operations, covering transient Azure Front Door 504 responses seen while creating and updating Store submissions.
- The Store publish step now has an explicit 45-minute timeout so a stuck Partner Center request fails with bounded logs instead of holding the release workflow indefinitely.

---

## [2.7.5] — 2026-07-11

### Packaging
- Microsoft Store release automation now checks every `msstore` exit code, emits verbose Store CLI logs, and recovers from a rejected draft by deleting the failed pending submission, restaging the MSIX, and retrying the publish step.
- Qt Viewer CI now pins macOS builds to `macos-13`, avoiding the `macos-latest` image change where Qt 6.5.3 links against the removed AGL framework.

---

## [2.7.4] — 2026-07-10

### Fixed
- Viewer: video playback now completes each GDI back-buffer copy and synchronizes it with DWM presentation, preventing horizontal tearing-like mixtures of adjacent frames on large displays. (issue #88)

---

## [2.7.3] — 2026-06-29

### Changed
- Viewer: smoother repaints. The off-screen back buffer (`CDC` / `CBitmap`) is now reused across repaints and reallocated only when the client size changes, instead of being created and destroyed on every paint — matching the Comparator's cached off-screen buffer. Rendered pixels are identical to the previous path. (issue #87)

---

## [2.7.2] — 2026-06-20

### Changed
- Viewer: `Esc` now exits full-screen mode from the frame or any child control, while `Return` still toggles full screen. (issue #82)
- Viewer: the thumbnail drawer now starts closed on every launch, preserving the classic Viewer startup layout while still remembering the drawer width.
- Viewer: when focus is in the thumbnail drawer, `PgUp`/`PgDn` move to the previous/next file instead of duplicating `Home`/`End`; `Home`/`End` still jump to the first/last item. (issue #84)

### Fixed
- Viewer: full-screen enter/exit no longer shows stale transition frames, including corner flashes, classic-looking frames, or cropped full-screen content in the restored window. (issue #86)
- Viewer: dragging the thumbnail drawer divider now resizes panes live, clamps cleanly at both limits, and avoids the old XOR ghost-bar flicker. (issue #85)
- Viewer: gallery grid resizing with Ctrl+wheel no longer jolts when the vertical scrollbar appears or disappears.
- Viewer: opening the thumbnail drawer scrolls the current image into view and no longer flickers the menu bar or churns thumbnail tile sizes while sliding.
- Viewer: the thumbnail drawer now lists the same files in the same order as main PgUp/PgDn navigation, including video thumbnails and extension badges for non-image files. (issue #84)
- Viewer: after `End` or a large gallery-grid scroll, newly visible thumbnails now decode instead of staying blank.

---

## [2.7.1] — 2026-06-18

### Changed
- Viewer & Comparator: the shortcut/help panel (the `?` key or the Help menu) is now a full-window overlay that dims the whole window and centers the panel, instead of being painted inside the image area — where it shifted with the thumbnail drawer (Viewer) or sat inside a single comparison pane (Comparator). The Comparator Help menu now opens this same overlay (which shows the product version) and the separate "About Comparator" menu item was removed, matching the Viewer. (issue #79)
- Viewer: refined the gallery grid thumbnails (issue #80). Adjacent tiles are now separated by a thin hairline gutter so similar-coloured neighbours stay distinct, and the selected/current image gets a subtle accent tint instead of relying on the faint system highlight — clearly visible without a hard border. The grid also starts one step wider, at 5 columns (then 4, 3, 2, 1).

---

## [2.7.0] — 2026-06-18

### Added
- Viewer: the thumbnail drawer gains a gallery grid view. Ctrl+wheel now steps through view sizes — the existing compact list, then grids packed 4, 3, 2, and finally 1 column wide — and the chosen step is remembered across sessions. The grid steps are a pure image gallery: tiles fill the drawer width and butt together with no gaps, names and folder entries are hidden, and each thumbnail is center-cropped to cover its square tile (no letterbox). Folder navigation stays in the list view, and selecting a grid thumbnail keeps the current window size and fits the image into the existing viewport, like list selection. (issue #78)
- Comparator: right-click now opens a popup menu with a checkable `Sel Mode` toggle (the same region-selection capture as the `S` shortcut) and a `Clear Selection` item for the synchronized rectangle (enabled only when a selection exists), mirroring the Viewer's right-click menu. Previously right-click only cleared the selection and selection mode was reachable solely via the keyboard.

---

## [2.6.0] — 2026-06-17

### Added
- Viewer: the thumbnail drawer is now resizable — drag the divider between the drawer and the image to widen it (handy for reading long file names) or narrow it. The drawer always lives inside the fixed window, so dragging the divider, or opening and closing the drawer, resizes the image area to fit and never changes the outer window size; the chosen width is remembered across sessions. The MFC and Qt viewers now share one drawer width default (and min/max) and behave identically — previously the MFC drawer could not be resized at all and grew the window when opened.

### Changed
- Viewer: the default window now opens at the standard 640×480 (VGA) instead of the previous non-standard 500×392, giving a roomier workspace on modern displays while keeping the size fixed — loading an image or selecting a thumbnail does not resize the window, and a manually resized window is still remembered across sessions. The MFC and Qt viewers share one default, which also seeds the assumed dimensions for raw images of unknown size. (issue #77)

### Fixed
- Viewer: selecting a thumbnail from the browser no longer resizes the window to fit each image. Like folder navigation, it now keeps the current window size and fits the chosen image into the existing viewport, so stepping through a folder of mixed-resolution images stays smooth instead of making the window jump, maximize, and flicker (which also left thumbnails briefly blank during the resize churn). (issue #76)

---

## [2.5.0] — 2026-06-14

### Added
- Comparator: a synchronized selection rectangle for side-by-side region inspection. Press `S` to enter selection mode and drag a rectangle on either image; Comparator draws the same region on both panes so the corresponding area can be compared directly, and the rectangle stays locked to that image region while zooming, panning, or resizing. A width × height readout is shown next to the rectangle, and the selection clears with `Esc` or a right-click. The selected region's score for the active metric (PSNR/SSIM, computed on the color-space-native planes, or LPIPS on the cropped region) is shown next to the whole-image score, so localized artifacts can be told apart from the global figure.
- Comparator: a selectable LPIPS perceptual backbone. The Metric menu now offers `LPIPS-AlexNet` (the existing fast, lightweight default) and `LPIPS-VGG` (a heavier, more detailed mode), each downloaded on demand the first time it is selected and verified by a pinned SHA-256. Results always carry the backbone in the label (for example `LPIPS-VGG(0.0020)`) since values from different backbones are not interchangeable, each backbone keeps its own per-frame cache, and the chosen metric is remembered across sessions.

### Packaging
- The app, taskbar, and Start menu icons now render larger within their frame. The SVG masters' built-in safe margin was reduced (the rounded square grows from ~84% to ~91% of the icon), so the artwork reads bigger at every size while keeping the same glyph proportions and rounded corners. Regenerated from the `Q1View.svg` / `Comparator.svg` masters.

---

## [2.4.4] — 2026-06-14

### Packaging
- Microsoft Store submissions now pin the listing description and short description to the curated text in `docs/STORE_LISTING.md` whenever release notes are updated, preventing stale Partner Center metadata with hard-wrapped mid-sentence line breaks from being resubmitted.

---

## [2.4.3] — 2026-06-14

### Packaging
- The taskbar and Start menu now show the rounded Q1View icon directly instead of a square plate behind it. The Microsoft Store package is now built with a resource index (`resources.pri`) so Windows can select the unplated icon assets that shipped in 2.4.1 but were previously never used, and the icon renders at full size again.

---

## [2.4.2] — 2026-06-14

### Packaging
- Taskbar-sized icon frames now include extra transparent safe padding, so the rounded Q1View corners stay visible at small Windows taskbar sizes instead of reading as a nearly square blue block.

---

## [2.4.1] — 2026-06-14

### Fixed
- Viewer: Ctrl+V now pastes the actual clipboard image. Paste previously routed the clipboard through a device-dependent bitmap and a temporary file written to the working directory, which the packaged Microsoft Store build could not reliably write, so a stale or unrelated image could appear instead; it now reads the clipboard's device-independent bitmap and writes a verified temporary file before opening it.

### Packaging
- Taskbar and Start icons no longer show a square plate behind the rounded Q1View icon. The Microsoft Store package now ships unplated target-size logo assets, so Windows renders the transparent rounded icon directly instead of compositing it onto a square background.

---

## [2.4.0] — 2026-06-13

### Added
- Viewer: press `D` to cycle through the preset resolutions for raw input, mirroring how `N` advances the color space. The shortcut is ignored for sources with an intrinsic size (decoded images and video).

### Fixed
- Viewer: stepping through a folder with PgUp/PgDn (and Home/End) no longer resizes the window around each image. The window keeps its size and the next image is fit into the existing viewport, so browsing mixed-resolution folders stays steady instead of jumping between sizes and in/out of a maximized frame. A fresh open still sizes the window to the image. Fit now shrinks large images to fit but never upscales past 1:1, so small images stay crisp at 100%.

### Packaging
- Refreshed the Viewer and Comparator application icons and the Microsoft Store tile and logo assets, regenerated per size from vector masters for sharper, more consistent edges at every scale.

### Developer
- Qt viewer: a `--selftest` mode plus committed raw-format fixtures and a headless smoke check. `viewer-qt.yml` now runs `ctest` after the build, opening each fixture (yuv420, nv12, nv21, yuv420p10le, p010, grayscale, rgb888, bgr888, rgba8888, bgr565) under the offscreen QPA platform on Linux/macOS/Windows.
- Documented the experimental Qt viewer build and its `qtmultimedia` requirement in the development guide.

---

## [2.3.1] — 2026-06-05

### Fixed
- Comparator: LPIPS model downloads now honor the current user's Windows proxy, PAC, and auto-detect settings in addition to the WinHTTP default proxy.

---

## [2.3.0] — 2026-06-03

### Added
- Comparator: added LPIPS as a perceptual image-quality metric backed by an ONNX Runtime model. The LPIPS model is downloaded on demand, verified with SHA-256, cached under the user's local Q1View data directory, and computed lazily so metric switching stays responsive.
- Viewer: the bottom progress bar now shows playback time alongside the frame counter when a valid timing FPS is available. The readout uses a compact one-decimal format such as `00:01.2 / 00:10.0` and falls back to the existing frame-only display when timing would be misleading.

### Fixed
- Comparator: opening two files from the same image sequence in a single multi-file operation now treats them as explicit single-image panes instead of comparing different offsets of the same discovered sequence.

### Developer
- Visual Studio project files now target the MSVC v143 toolset by default.
- Added ONNX Runtime dependency provisioning for LPIPS builds.

---

## [2.2.0] — 2026-06-02

### Added
- Viewer: thumbnail explorer drawer. Hidden by default, so a fresh launch looks and sizes exactly like before. Open it with File ▸ Thumbnail Browser or the E key: the window slides open to the right (the image stays perfectly still) and slides closed again. The drawer is a compact explorer for the current folder: folders and a ".." entry are shown as full-width text (double-click to browse; at a drive root ".." opens the drive list, so any directory is reachable), image files show a small thumbnail decoded in the background, and raw files (.yuv/.rgb) show an extension badge. Double-click (or Enter) opens an image in the main view; the active file is highlighted and hovering a row shows its full name as a tooltip. Its visibility is remembered between sessions.
- Viewer: Microsoft Store builds check for available Store updates in the background and expose an Update command when a new package is available.

### Fixed
- Viewer and Comparator: smoother mouse-wheel zooming.

### Developer
- Added LPIPS ONNX export tooling.
- Added cross-platform planning notes for Linux and macOS.
- Release tags now submit the Store MSIX to Microsoft Partner Center automatically after the GitHub release build succeeds.

---

## [2.1.0] — 2026-05-30

### Added
- Viewer: drop two or more files to compare them. Dropping multiple files onto Viewer now opens them side by side in Comparator; a single dropped file still opens in Viewer as before.
- File associations: Viewer registers as a handler for the image and raw formats it supports (.yuv, .rgb, .heic, .heif, .hif, .avif, .bmp, .png, .webp, .jpg, .jpeg, .tif, .tiff), so supported files can be opened by double-clicking or through "Open with". Registered in both the MSIX package and the Inno Setup installer.

### Fixed
- Viewer and Comparator normalize forward slashes in paths to backslashes, so sources given with mixed path separators open reliably.

### Packaging
- The MSIX manifest now declares the Visual C++ 2015-2022 runtime as a package dependency, so clean machines no longer fail to launch with "MSVCP140.dll was not found" — the Microsoft Store installs the runtime automatically. The requirement is also disclosed in the Store listing.
- Refreshed the Microsoft Store tile and logo assets from a clean vector master for a sharper, more cohesive icon at every size.

---

## [2.0.0] — 2026-05-29

### Added
- Comparator: pixel-level pink diff overlay. A translucent pink grid plus a center dot highlights every cell that contains at least one pixel that differs from the reference pane. Cell size is fixed in display pixels; zooming implicitly subdivides each cell until each dot resolves to a single differing source pixel at maximum zoom. The overlay hides automatically once zoom is high enough that the per-pixel value labels already convey the diff. Toggle with `D`.
- Comparator: per-pane cursor coordinate readout (`C` to toggle). The hovered pane reports its own source-pixel coordinate; in "Allow Different Resolutions" mode the other panes report the corresponding source-pixel position in their own image dimensions.
- Comparator: click the PSNR / SSIM graph at the bottom to seek to that frame. The graph also zooms with the mouse wheel so individual frame markers stay visible on long sequences with hundreds of frames.
- Comparator: current-frame highlight in pane-specific row colors on the left timeline column (left pane accent blue, right pane warning amber) so left vs right is obvious at a glance.
- Comparator: a per-pane close (X) button on each controls strip with hover highlight. Clicking releases just that pane's source while leaving the slot in place so a new file can be dropped onto it without changing the pane count.
- Comparator: image sequence support. Opening a still image now treats the rest of the folder's same-resolution images as a frame sequence — the timeline scales to the sequence length, Left/Right step frames, and Space plays through the sequence.
- Comparator: playback shortcuts (`Space`, `Left`, `Right`) now work from the timeline column and the bottom metric graph as well, not just the image canvases, so a click into either timeline view keeps keyboard control there.
- Comparator: multi-file open. Drop two-to-four files at once, or pass multiple file paths on the command line, to populate the panes in a single step. Several startup-timing fixes make sure command-line and drag-drop opens land consistently in the intended pane.
- Comparator: panes auto-refresh when their source files are replaced or re-saved on disk — no need to drop the file again.
- Viewer: audio playback for video sources via XAudio2. The controls strip gains a volume slider and a mute button; the audio player closes cleanly when loading a new source.

### Changed
- Comparator: PSNR and SSIM kernels are dramatically faster. PSNR is now vectorized with SSE2 (~6–8× on the Y plane). SSIM is reformulated from the naive O(W·H·64) sliding-window scan to an O(W·H) integral-image box filter; 4K SSIM dropped from hundreds of milliseconds to single-digit milliseconds. The on-UI-thread metric call (file load, on-disk reload, timeline-click seek) no longer produces a perceptible hitch, and `FileScanThread` populates the per-frame metric graph far sooner. PSNR values are bit-exact with the previous scalar code; SSIM values may differ in the last few ULPs of double rounding.
- Comparator: smoother drag / pan. The off-screen `CDC` / `CBitmap` and the pink-overlay GDI+ `Pen` / `SolidBrush` are now cached on the view instead of recreated each paint; at extreme zoom the canvas-sized RGB buffer + `SetDIBitsToDevice` blit is bypassed entirely and each visible source pixel is drawn directly with `FillSolidRect`; the pixel-label `CFont` is cached per zoom level. Rendered pixels are identical to the previous path.
- Internal rename: `Comparer` → `Comparator` across the directory, project / solution files, classes (`CComparerDoc`, `CComparerView`, `ComparerPane`, …), resources, and `Comparator.exe` build output. The user-facing strings were already switched in 05af565; this completes the rename for internal identifiers. The MFC file-type ID `Comparer.Document` is preserved so file associations registered by older installs do not orphan.
- User-facing wording polish: "Custom Fps" → "Custom FPS", "Allow Different Resolution" → "Allow Different Resolutions", "Open a source into a pane" → "Open a source in a pane", "Pick a video frame" → "Seek to a video frame", "Drop a frame source" → "Drop an image or video", "Metric points will appear as frames are parsed" → "Per-frame measurements will appear as frames are processed", "Capture viewer screen or selected region" → "Capture view or selected region" (in Viewer's help), file description "Comparer for all image formats" → "Compare images and video frames".
- README now leads with the target audience and concrete workflows (codec / imaging / CV / QA / research) instead of a generic feature list.
- User guide documents the three secondary panes in Comparator — the left position timeline, the per-frame metric readout, and the bottom metric graph — including their click and playback behavior.

### Fixed
- MSVC C4533 / C4819 warnings in the Comparator and SMultithreadPlus sources (named `cursorPoint` initialization crossed by `goto`; missing UTF-8 BOM on files with non-ASCII characters under code page 949).

### Compatibility note
- Existing installs that ran the previous installer have a leftover `Comparer.exe` in the install directory. The new installer only writes `Comparator.exe`; the orphan file is harmless but stays until manual cleanup or reinstall. A future installer revision can add an explicit cleanup step. Microsoft Store users are unaffected — the Store package only ships `Comparator.exe`.

---

## [1.0.16] — 2026-05-25

### Added
- Viewer shows source-native Y, U, V pixel values when inspecting raw YUV sources at high zoom. Press `V` to toggle between source YUV and display RGB. A corner badge identifies the active mode.

### Changed
- Pixel value component labels clarified to match the active display mode.

---

## [1.0.15] — 2026-05-25

### Added
- Raw YUV formats now support odd-width sources (e.g. 321×241). Previously only even widths were accepted.

### Changed
- Documentation and screenshots refreshed to match the current UI.

---

## [1.0.14] — 2026-05-24

### Changed
- Viewer video playback now follows a `QueryPerformanceCounter`-based presentation clock instead of a self-adjusting timer interval. Playback stays aligned with the source or user-selected FPS and recovers gracefully after device or UI stalls by dropping late frames.
- Playback timer is now cancelled synchronously on close to prevent use-after-free during shutdown.

---

## [1.0.13] — 2026-05-24

### Added
- Viewer context menu shows a check mark next to **Sync Input** when synchronization is active.

### Changed
- Sync Input pan operations are now coalesced before broadcast, reducing latency when panning quickly across multiple linked Viewer windows.

---

## [1.0.12] — 2026-05-24

### Added
- **Sync Input**: opt-in toggle in the Viewer right-click menu that synchronizes navigation, zoom, pan, rotation, playback, FPS, and display mode across all Viewer windows that have it enabled.

### Fixed
- Comparer now resets zoom and pan to a fitted, centered view when opening a new comparison set or when a replacement changes the working resolution. Zoom and pan are preserved when replacing a pane with a source of the same resolution.
- Comparer launched from Viewer now correctly opens the source file.
- Metric average labels no longer overflow their column at high DPI.

---

## [1.0.11] — 2026-05-24

### Fixed
- Video files on Unicode (including Korean) paths now open correctly in Viewer. OpenCV's `VideoCapture` is called through a temporary ASCII-safe copy path to work around its lack of Unicode support.

### Changed
- Legacy in-source TODO lists migrated to tracked GitHub Issues.
- Installer uninstall now cleans up residual files from the install directory.

---

## [1.0.10] — 2026-05-24

### Added
- Windows installer (`Q1ViewSetup-x64.exe`) built and signed by a GitHub Actions pipeline using Inno Setup. The installer registers separate Start Menu entries for Viewer and Comparer.
- AVIF / AV1 still image support documented; HEIF dependency archive updated to include the AOM decoder.

---

## [1.0.9] — 2026-05-24

### Added
- HEIF dependency archive rebuilt with the `aom` vcpkg feature enabled, adding AV1-backed AVIF decoding support.

### Changed
- The x265 HEVC encoder DLL is excluded from the dependency archive, reducing package size and removing an unused component.

---

[Unreleased]: https://github.com/chammoru/Q1View/compare/v2.8.10...HEAD
[2.8.10]: https://github.com/chammoru/Q1View/compare/v2.8.9...v2.8.10
[2.8.9]: https://github.com/chammoru/Q1View/compare/v2.8.8...v2.8.9
[2.8.8]: https://github.com/chammoru/Q1View/compare/v2.8.7...v2.8.8
[2.8.7]: https://github.com/chammoru/Q1View/compare/v2.8.6...v2.8.7
[2.8.6]: https://github.com/chammoru/Q1View/compare/v2.8.5...v2.8.6
[2.8.5]: https://github.com/chammoru/Q1View/compare/v2.8.4...v2.8.5
[2.8.4]: https://github.com/chammoru/Q1View/compare/v2.8.3...v2.8.4
[2.8.3]: https://github.com/chammoru/Q1View/compare/v2.8.2...v2.8.3
[2.8.2]: https://github.com/chammoru/Q1View/compare/v2.8.1...v2.8.2
[2.8.1]: https://github.com/chammoru/Q1View/compare/v2.8.0...v2.8.1
[2.8.0]: https://github.com/chammoru/Q1View/compare/v2.7.28...v2.8.0
[2.7.28]: https://github.com/chammoru/Q1View/compare/v2.7.27...v2.7.28
[2.7.27]: https://github.com/chammoru/Q1View/compare/v2.7.26...v2.7.27
[2.7.26]: https://github.com/chammoru/Q1View/compare/v2.7.25...v2.7.26
[2.7.25]: https://github.com/chammoru/Q1View/compare/v2.7.24...v2.7.25
[2.7.24]: https://github.com/chammoru/Q1View/compare/v2.7.23...v2.7.24
[2.7.23]: https://github.com/chammoru/Q1View/compare/v2.7.22...v2.7.23
[2.7.22]: https://github.com/chammoru/Q1View/compare/v2.7.21...v2.7.22
[2.7.21]: https://github.com/chammoru/Q1View/compare/v2.7.20...v2.7.21
[2.7.20]: https://github.com/chammoru/Q1View/compare/v2.7.19...v2.7.20
[2.7.19]: https://github.com/chammoru/Q1View/compare/v2.7.18...v2.7.19
[2.7.18]: https://github.com/chammoru/Q1View/compare/v2.7.17...v2.7.18
[2.7.17]: https://github.com/chammoru/Q1View/compare/v2.7.16...v2.7.17
[2.7.16]: https://github.com/chammoru/Q1View/compare/v2.7.15...v2.7.16
[2.7.15]: https://github.com/chammoru/Q1View/compare/v2.7.14...v2.7.15
[2.7.14]: https://github.com/chammoru/Q1View/compare/v2.7.13...v2.7.14
[2.7.13]: https://github.com/chammoru/Q1View/compare/v2.7.12...v2.7.13
[2.7.12]: https://github.com/chammoru/Q1View/compare/v2.7.11...v2.7.12
[2.7.11]: https://github.com/chammoru/Q1View/compare/v2.7.10...v2.7.11
[2.7.10]: https://github.com/chammoru/Q1View/compare/v2.7.9...v2.7.10
[2.7.9]: https://github.com/chammoru/Q1View/compare/v2.7.8...v2.7.9
[2.7.8]: https://github.com/chammoru/Q1View/compare/v2.7.7...v2.7.8
[2.7.7]: https://github.com/chammoru/Q1View/compare/v2.7.6...v2.7.7
[2.7.6]: https://github.com/chammoru/Q1View/compare/v2.7.5...v2.7.6
[2.7.5]: https://github.com/chammoru/Q1View/compare/v2.7.4...v2.7.5
[2.7.4]: https://github.com/chammoru/Q1View/compare/v2.7.3...v2.7.4
[2.7.3]: https://github.com/chammoru/Q1View/compare/v2.7.2...v2.7.3
[2.7.2]: https://github.com/chammoru/Q1View/compare/v2.7.1...v2.7.2
[2.7.1]: https://github.com/chammoru/Q1View/compare/v2.7.0...v2.7.1
[2.7.0]: https://github.com/chammoru/Q1View/compare/v2.6.0...v2.7.0
[2.6.0]: https://github.com/chammoru/Q1View/compare/v2.5.0...v2.6.0
[2.5.0]: https://github.com/chammoru/Q1View/compare/v2.4.4...v2.5.0
[2.4.4]: https://github.com/chammoru/Q1View/compare/v2.4.3...v2.4.4
[2.4.3]: https://github.com/chammoru/Q1View/compare/v2.4.2...v2.4.3
[2.4.2]: https://github.com/chammoru/Q1View/compare/v2.4.1...v2.4.2
[2.4.1]: https://github.com/chammoru/Q1View/compare/v2.4.0...v2.4.1
[2.4.0]: https://github.com/chammoru/Q1View/compare/v2.3.1...v2.4.0
[2.3.1]: https://github.com/chammoru/Q1View/compare/v2.3.0...v2.3.1
[2.3.0]: https://github.com/chammoru/Q1View/compare/v2.2.0...v2.3.0
[2.2.0]: https://github.com/chammoru/Q1View/compare/v2.1.0...v2.2.0
[2.1.0]: https://github.com/chammoru/Q1View/compare/v2.0.0...v2.1.0
[2.0.0]: https://github.com/chammoru/Q1View/compare/v1.0.18...v2.0.0
[1.0.18]: https://github.com/chammoru/Q1View/compare/v1.0.16...v1.0.18
[1.0.16]: https://github.com/chammoru/Q1View/compare/v1.0.15...v1.0.16
[1.0.15]: https://github.com/chammoru/Q1View/compare/v1.0.14...v1.0.15
[1.0.14]: https://github.com/chammoru/Q1View/compare/v1.0.13...v1.0.14
[1.0.13]: https://github.com/chammoru/Q1View/compare/v1.0.12...v1.0.13
[1.0.12]: https://github.com/chammoru/Q1View/compare/v1.0.11...v1.0.12
[1.0.11]: https://github.com/chammoru/Q1View/compare/v1.0.10...v1.0.11
[1.0.10]: https://github.com/chammoru/Q1View/compare/v1.0.9...v1.0.10
[1.0.9]: https://github.com/chammoru/Q1View/releases/tag/v1.0.9

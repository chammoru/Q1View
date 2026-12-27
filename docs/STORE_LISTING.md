# Microsoft Store Listing — Q1View

Copy-paste ready text for the Microsoft Store Partner Center listing.

---

## App name

```
Q1View
```

---

## Short description (max 256 characters)

```
Pixel-level viewer and frame comparer for codec, imaging, and QA work. Inspect raw YUV/RGB buffers, step through video frames, compare 2-4 sources, and measure PSNR, SSIM, and LPIPS differences.
```

---

## Description (max 10,000 characters)

```
Q1View is a Windows toolkit for engineers who need to inspect image and video data at the pixel level instead of just playing it back.

Viewer and Comparator share Korean and English typography that follows Windows text size and display scaling. Viewer keeps resolution, pixel format and FPS controls in the menu bar. The status line shows the sampling mode and magnification.

Use the keyboard or mouse to change RAW settings, copy pixels, clear selections or open a file in Comparator. Format controls are available only for sources you can reinterpret.

Choose whether videos and multi-frame RAW files play automatically when opened or when moving between files. Navigation preserves window size. Rotating a paused source keeps it paused.

Press S or use Options to toggle Selection Mode in either app. Press Esc to clear a selection in Comparator.

Windows Viewer supports native Y4M RAW-frame interpretation even for .yuv filenames: supported layouts retain editable resolution and color-space controls, frame-accurate seeking and autoplay, without treating container headers as pixels or changing the source file.

Viewer starts with an 800×600 viewing area scaled to your display. RAW inputs default to 800×600 pixels unless the filename specifies dimensions or you choose a resolution.

Choose System, Light or Dark in Viewer to update both apps without interrupting playback or losing selections. The theme changes the area around the image, never the actual pixels or captured regions.

It is built for codec developers, imaging engineers, computer vision engineers, researchers, and QA teams who need to verify raw buffers, decoded frames, compression artifacts, color conversion, timing behavior, and small visual differences between processing pipelines.

Q1View includes two focused applications:

VIEWER

Open an image, raw frame dump, frame sequence, or video file. Zoom down to individual pixels, inspect exact coordinates, read component values, step through frames one at a time, and capture the current view or selected region.

For raw YUV sources, Viewer can show native Y, U, and V values sampled directly from the source planes, including subsampled and 10-bit formats, instead of only showing values reconstructed from the displayed RGB image. Press V to switch between source YUV values and display RGB values.

Raw input can be reinterpreted quickly without reopening the file. Press N to cycle color spaces and D to cycle preset resolutions. This is useful when debugging raw YUV/RGB dumps whose format, size, or color interpretation must be checked quickly.

Viewer also supports image-sequence navigation, video playback, frame/time progress display, clipboard paste, screen capture, and a resizable left-side thumbnail browser for browsing the current folder. Its GPU-rendered gallery smoothly animates thumbnail size changes while preserving selection and active playback; drag the divider to widen the browser without changing the window size. The Windows drawer automatically refreshes after files or folders are added, removed, or renamed in its current directory. In the Windows Viewer, select two to four media files with Ctrl+click, Shift+click, or Ctrl+A and compare them in Comparator; select any number of media files and move them to the Recycle Bin after a count-based confirmation, while folders and other files stay untouched. Open multiple Viewer windows and enable Sync Input to keep navigation, zoom, pan, rotation, playback, and display settings synchronized across them.

BT.2020 HLG videos are tone-mapped for accurate color and contrast on standard SDR Windows displays instead of being shown with a washed-out legacy color conversion.

Copy the current path from the Browse header. If a folder cannot be opened, Viewer keeps the previous folder, selection, scroll position and image.

Right-click a thumbnail to copy the file or path, reveal it in File Explorer or view its properties. Switch between the thumbnail gallery and a compact list. Use Backspace or Alt+Up to move up one level or choose another drive from a drive root.

Choose Auto, Smooth (Bilinear), or Pixel Exact (Nearest) image scaling from Options > Image Scaling. Auto keeps scanned text clear at moderate reductions, suppresses aliasing when large photos are reduced substantially, and preserves exact pixels during close inspection.

Recycle confirmations show the file count, names and target paths, with Cancel selected by default. Viewer reports files it could not move. Windows UI Automation exposes names, focus, selection and navigation to assistive tools.

COMPARATOR

Open two to four sources side by side. Comparator uses A as the fixed reference and calculates independent PSNR, SSIM, and LPIPS scores against B, C, and D. Compact results sit directly under each candidate without repeating filenames; separate sequence graphs keep each comparison clear, while Timeline shows up to four source lanes. Synchronized region selection adds crop scores for every comparison; missing frames are not padded with repeated measurements.

Use Comparator to compare a reference image or video frame against processed outputs, encoded results, or alternative pipelines. Zoom in to inspect the exact pixels that changed, use the visual difference overlay to find small mismatches, and jump through frame sequences or video frames with synchronized controls.

SUPPORTED INPUTS

• BMP, JPEG, PNG, TIFF, WebP
• HEIF, HEIC, HIF
• AVIF / AV1 still images
• Raw YUV and RGB frame dumps, including NV12, NV21, P010, I420, YUY2, and more
• Video files supported by the bundled OpenCV/FFmpeg runtime
• Clipboard images, including screenshots pasted with Ctrl+V
• Frame sequences, including images in the same folder navigated with arrow keys or Page Up/Page Down

TYPICAL USE CASES

• Validate encoder or decoder output against a reference
• Inspect raw YUV/RGB buffers and confirm color-space interpretation
• Compare camera pipeline, ISP, or image-processing outputs
• Find the frame with the worst PSNR, SSIM, or LPIPS score
• Check whether two processing pipelines produce identical pixels
• Debug compression artifacts, off-by-one shifts, timing issues, or color conversion problems
• Capture exact pixel values and screenshots for bug reports or technical analysis

TECHNICAL NOTES

• Windows x64 only
• Korean and Unicode file and folder names are supported
• Core viewing and comparison workflows work offline
• Q1View does not collect or transmit user image or video data
• The Microsoft Store version launches the dedicated Comparator workflow directly from Viewer
• Microsoft Store builds can check for available Store updates in the background
• A portable ZIP package is also available from the GitHub Releases page
• This app requires the Microsoft Visual C++ 2015-2022 Redistributable (x64) runtime. The Microsoft Store installs it automatically alongside Q1View.
```

---

## Feature list (up to 20 items, 200 characters each)

```
1. Zoom to individual pixels and read exact Y/U/V or R/G/B component values
2. Raw YUV format support: NV12, NV21, P010, I420, YUY2, and more
3. Side-by-side comparison of 2–4 sources with PSNR, SSIM, and LPIPS measurement
4. Per-frame metric graph to quickly locate the worst-quality frames
5. Synchronized Comparator region selection with crop PSNR, SSIM, and LPIPS readouts
6. Video playback aligned to source or user-selected FPS with frame/time progress, stall recovery, and BT.2020 HLG-to-SDR tone mapping
7. Sync Input: link multiple Viewer windows for synchronized navigation
8. HEIF, HEIC, HIF, and AVIF still image support
9. Frame sequence navigation through same-folder images
10. Clipboard paste and screen capture support
11. Unicode and Korean path support
12. Launch the dedicated Comparator workflow directly from Viewer
13. Step through video frames one at a time with Left/Right arrow keys
14. Auto, Smooth, and Pixel Exact scaling modes with visible current-state feedback
15. Allow Different Resolution mode for cross-resolution comparisons
16. Portable ZIP available alongside the installer
17. Cycle raw color space (N) and preset resolutions (D) without reopening the file
18. Windows Viewer thumbnail gallery with automatic folder refresh, multi-selection, comparison, confirmed Recycle Bin actions and drive switching
19. Coordinated Viewer, Comparator, photo, video, and raw-file icons designed for clear recognition across Windows taskbar, Start, and File Explorer surfaces
20. Shared Korean/English typography, text-size scaling, and System/Light/Dark themes with matching image-surround brightness
```

---

## Search terms (up to 7 terms, 30 characters each)

```
1. YUV viewer
2. image comparer
3. PSNR SSIM LPIPS
4. codec QA
5. raw frame inspector
6. HEIF viewer
7. pixel inspector
```

---

## Release notes template (for each update)

```
vX.Y.Z

See the full changelog at:
https://github.com/chammoru/Q1View/blob/master/CHANGELOG.md
```

Release CI fills in the actual "What's New" automatically from the matching
`CHANGELOG.md` section, so this template is only a manual fallback.

---

## Support information

| Field | Value |
| --- | --- |
| Support URL | https://github.com/chammoru/Q1View/issues |
| Website | https://github.com/chammoru/Q1View |
| Privacy Policy | https://github.com/chammoru/Q1View/blob/master/PRIVACY.md |
| Contact email | chammoru@gmail.com |

---

## Category

- **Primary**: Developer tools
- **Sub-category**: Utilities

---

## ESRB questionnaire guidance

Answer every content question **No**. Q1View:
- Has no user-generated content features
- Does not collect location data
- Has no in-app purchases or advertising
- Has no communication, chat, or social features
- Contains no violence, sexual content, or adult themes

Expected rating: **Everyone (E)** / **PEGI 3**

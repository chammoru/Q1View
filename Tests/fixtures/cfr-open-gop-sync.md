# cfr-open-gop-sync.mp4

Synthetic 180-frame HEVC test pattern, generated with FFmpeg and libx265:

```sh
ffmpeg -f lavfi -i "testsrc2=s=96x64:r=30:d=6" -c:v libx265 -preset veryfast -x265-params "log-level=error:keyint=60:min-keyint=60:scenecut=0:open-gop=1:bframes=3:b-adapt=0:b-pyramid=1" -pix_fmt yuv420p base.mp4
```

Append the following two boxes to the video stbl (moov follows mdat). Increase the sizes of stbl, minf, mdia, trak and moov by 94 bytes. The sync group describes the IDR and the two CRA samples at decode positions 1, 58 and 118 (one-based).

```text
0000001a 73677064 01000000 73796e63 00000001 00000002 1415
00000044 73626770 00000000 73796e63 00000006
00000001 00000001 00000038 00000000 00000001 00000002
0000003b 00000000 00000001 00000002 0000003e 00000000
```

# mkv-vfr.mkv

Video-only AVC with unique timestamps. The first 30 frames span three seconds, followed by 90 frames at 30 fps. The existing unindexed-vfr.mkv has duplicate timestamps and must remain unindexed.

```sh
ffmpeg -f lavfi -i "testsrc2=size=96x64:rate=30:duration=6" -vf "select='if(lt(t,3),not(mod(n,3)),1)'" -fps_mode vfr -c:v libx264 -bf 0 -g 30 -pix_fmt yuv420p mkv-vfr.mkv
```

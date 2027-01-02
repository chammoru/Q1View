# Audio seek fixtures

`audio-seek-reference.mp4` contains a synthetic 5-second chirp and a 30 fps test pattern. `audio-seek-fragmented.mp4` is a stream-copy remux of the same media into one-second MP4 fragments. Generate them with FFmpeg and libx264:

```sh
ffmpeg -f lavfi -i 'testsrc2=size=64x64:rate=30:duration=5' -f lavfi -i 'aevalsrc=0.5*sin(2*PI*(300*t+30*t*t)):s=48000:d=5' -c:v libx264 -preset veryfast -g 30 -pix_fmt yuv420p -c:a aac -b:a 64k -shortest audio-seek-reference.mp4
ffmpeg -i audio-seek-reference.mp4 -map 0 -c copy -movflags frag_keyframe+empty_moov+default_base_moof audio-seek-fragmented.mp4
ffmpeg -itsoffset 0.5 -i audio-seek-reference.mp4 -i audio-seek-reference.mp4 -map 0:v:0 -map 1:a:0 -c copy -movflags frag_keyframe+delay_moov+default_base_moof audio-seek-video-delay.mp4
```

# Audio seek fixtures

For `audio-seek-part-no-b.mp4`, run the command below, then keep the initialization boxes and the second and later moof/mdat pairs, without mfra. The first video and audio timestamps differ by 127 PCM frames.

```sh
ffmpeg -i audio-seek-reference.mp4 -c:v libx264 -bf 0 -g 30 -c:a copy -movflags frag_keyframe+empty_moov+default_base_moof no-b.mp4
```

For `audio-seek-duration.mp4`, copy `audio-seek-cut.mp4` and set the audio elst v0 segment_duration to 6500 movie ticks (big-endian 0x00001964). For `audio-seek-part.mp4`, keep the initialization boxes and the third and later moof/mdat pairs of `audio-seek-fragmented.mp4`, omitting the trailing mfra. Keep the original tfdt values.

`audio-seek-reference.mp4` contains a synthetic 5-second chirp and a 30 fps test pattern. `audio-seek-fragmented.mp4` is a stream-copy remux of the same media into one-second MP4 fragments. Generate them with FFmpeg and libx264:

```sh
ffmpeg -f lavfi -i 'testsrc2=size=64x64:rate=30:duration=5' -f lavfi -i 'aevalsrc=0.5*sin(2*PI*(300*t+30*t*t)):s=48000:d=5' -c:v libx264 -preset veryfast -g 30 -pix_fmt yuv420p -c:a aac -b:a 64k -shortest audio-seek-reference.mp4
ffmpeg -i audio-seek-reference.mp4 -map 0 -c copy -movflags frag_keyframe+empty_moov+default_base_moof audio-seek-fragmented.mp4
ffmpeg -itsoffset 0.5 -i audio-seek-reference.mp4 -i audio-seek-reference.mp4 -map 0:v:0 -map 1:a:0 -c copy -movflags frag_keyframe+delay_moov+default_base_moof audio-seek-video-delay.mp4
ffmpeg -itsoffset 0.5 -i audio-seek-reference.mp4 -i audio-seek-reference.mp4 -map 1:v:0 -map 0:a:0 -c copy -movflags frag_keyframe+delay_moov+default_base_moof audio-seek-audio-delay.mp4
ffmpeg -ss 1.5 -i audio-seek-reference.mp4 -c copy -movflags frag_keyframe+delay_moov audio-seek-chirp-cut.mp4
ffmpeg -f lavfi -i "color=black:s=192x128:r=30:d=8,drawbox=t=fill:color=white:enable='lt(mod(t+0.001,1),0.03)*gt(t,0.5)'" -f lavfi -i "aevalsrc='0.8*sin(2*PI*1000*t)*lt(mod(t,1),0.03)*gt(t,0.5)':s=48000:d=8" -c:v libx264 -bf 2 -g 40 -pix_fmt yuv420p -c:a aac -b:a 160k base.mp4
ffmpeg -ss 1.5 -i base.mp4 -c copy -movflags frag_keyframe+delay_moov audio-seek-cut.mp4
```

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <vector>

namespace q1 {

// Media Foundation timestamps are in 100 ns units; offsets are PCM frames.
struct AudioSeekSlice {
    uint64_t skipFrames;
    uint64_t silenceFrames;
};

template<class Seek>
bool seekAudioBeforeTarget(int64_t target, Seek seek)
{
    int64_t position = target;
    int64_t back = 10000000;
    for (;;) {
        if (seek(position)) return true;
        if (position == 0) return false;
        position = target > back ? target - back : 0;
        if (back < target / 2) back *= 2;
        else back = target;
    }
}

inline AudioSeekSlice audioSeekSlice(int64_t target, int64_t timestamp,
                                     uint32_t rate, uint64_t frames)
{
    const long double delta = (static_cast<long double>(target) - timestamp) * rate / 10000000.0L;
    if (delta > 0) {
        const auto skip = static_cast<uint64_t>((std::min)(delta, static_cast<long double>(frames)));
        return { (std::min)(frames, skip + (delta > skip ? 1ULL : 0ULL)), 0 };
    }
    return { 0, static_cast<uint64_t>(std::floor(-delta + 0.5L)) };
}

// One instance per Play, including resumes. read() returns one block ready for
// submission, including any initial silence, without owning the source reader.
class AudioSeekReader {
    IMFSourceReader* reader;
    uint32_t rate, align;
    BYTE quiet;
    bool seeking = true, ended = false;
    uint64_t preroll, zeroFrames = 0;
    LONGLONG target = 0;
    uint64_t silence = 0;
    std::vector<BYTE> pending;
    Microsoft::WRL::ComPtr<IMFSample> first;
    LONGLONG firstTime = 0;

    bool pull(IMFSample** sample, LONGLONG& time, const std::atomic<bool>& running)
    {
        while (running && !ended) {
            DWORD flags = 0;
            if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0,
                nullptr, &flags, &time, sample)) || (flags & MF_SOURCE_READERF_ERROR))
                return false;
            ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            if (*sample) return true;
        }
        return false;
    }

public:
    AudioSeekReader(IMFSourceReader* source, uint32_t hz, uint32_t blockAlign, BYTE zero, double trimSeconds)
        : reader(source), rate(hz), align(blockAlign), quiet(zero),
          preroll(static_cast<uint64_t>(std::llround(trimSeconds * hz))) {}

    bool seek(double seconds, const std::atomic<bool>& running)
    {
        if (!rate || !align) return false;
        if (seconds < 0) silence = static_cast<uint64_t>(std::llround(-seconds * rate));
        else target = static_cast<LONGLONG>(seconds * 1e7);
        // A seek into the clamped prefix can start at a later fragment.
        // Decode from the beginning when counting the edit's PCM frames.
        const bool prefix = preroll && seconds * rate < preroll + 1024.0;
        LONGLONG start = prefix ? 0 : target;
        if (start && running) {
            // The output type is PCM. Check the compressed input instead:
            // AAC needs the preceding packet for its overlap at the seek.
            Microsoft::WRL::ComPtr<IMFMediaType> native;
            GUID subtype{};
            if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native)) &&
                SUCCEEDED(native->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFAudioFormat_AAC) {
                const LONGLONG warmup = (2048LL * 10000000 + rate - 1) / rate;
                start = (std::max)(0LL, start - warmup);
            }
        }
        return seekAudioBeforeTarget(start, [&](int64_t position) {
            if (!running) return true;
            PROPVARIANT var = {};
            var.vt = VT_I8;
            var.hVal.QuadPart = position;
            if (FAILED(reader->SetCurrentPosition(GUID_NULL, var))) return false;
            ended = false;
            // MF can accept a position just before the first fragment but
            // return EOF immediately. Keep the original target on retry.
            return pull(&first, firstTime, running) || !ended;
        }) && first && running;
    }

    bool read(std::vector<BYTE>& slot, const std::atomic<bool>& running)
    {
        using Microsoft::WRL::ComPtr;
        while (running) {
            if (silence) {
                const auto frames = (std::min<uint64_t>)(silence, (std::max)(1U, rate / 10));
                slot.assign(frames * align, quiet);
                silence -= frames;
                return true;
            }
            if (!pending.empty()) {
                slot.swap(pending);
                pending.clear();
                return true;
            }
            ComPtr<IMFSample> sample;
            LONGLONG ts = 0;
            if (first) {
                sample.Swap(first);
                ts = firstTime;
            } else if (!pull(&sample, ts, running)) return false;
            ComPtr<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) ||
                FAILED(buffer->Lock(&data, nullptr, &length))) return false;
            const auto frames = length / align;
            auto slice = seeking ? audioSeekSlice(target, ts, rate, frames) : AudioSeekSlice{};
            // MF clamps the packets preceding an open-ended edit to zero.
            // Count decoded frames, not the gap to the next packet: it may
            // be discontinuous, rounded, or missing at EOF.
            // At EOF MF can timestamp the final drained packet positively
            // even though the decoder has not yet reached the edit.
            if (preroll && (ts == 0 || (zeroFrames && zeroFrames < preroll))) {
                const auto wanted = preroll + std::llround(target * (rate / 1e7));
                slice.skipFrames = wanted > zeroFrames ? (std::min<uint64_t>)(frames, wanted - zeroFrames) : 0;
                slice.silenceFrames = 0;
                zeroFrames += frames;
            } else if (preroll) {
                // Preserve a gap immediately after a partially retained packet.
                if (!seeking && zeroFrames > preroll) {
                    const auto at = std::llround(ts * (rate / 1e7));
                    if (at > 0 && uint64_t(at) > zeroFrames - preroll)
                        slice.silenceFrames = at - (zeroFrames - preroll);
                }
                preroll = 0;
            }
            if (slice.skipFrames < frames) {
                auto& output = slice.silenceFrames ? pending : slot;
                output.assign(data + slice.skipFrames * align, data + frames * align);
                seeking = false;
                silence = slice.silenceFrames;
            }
            buffer->Unlock();
            if (!seeking && !silence) return true;
        }
        return false;
    }
};

}

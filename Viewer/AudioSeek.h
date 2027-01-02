#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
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
    bool preroll, seeking = true, ended = false;
    LONGLONG target = 0;
    uint64_t silence = 0;
    std::vector<BYTE> pending;
    Microsoft::WRL::ComPtr<IMFSample> next;
    LONGLONG nextTime = 0;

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
    AudioSeekReader(IMFSourceReader* source, uint32_t hz, uint32_t blockAlign, BYTE zero, bool edited)
        : reader(source), rate(hz), align(blockAlign), quiet(zero), preroll(edited) {}

    bool seek(double seconds)
    {
        if (!rate || !align) return false;
        if (seconds < 0) silence = static_cast<uint64_t>(std::llround(-seconds * rate));
        else target = static_cast<LONGLONG>(seconds * 1e7);
        return seekAudioBeforeTarget(target, [this](int64_t position) {
            PROPVARIANT var = {};
            var.vt = VT_I8;
            var.hVal.QuadPart = position;
            return SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, var));
        });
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
            LONGLONG ts = nextTime;
            if (next) sample.Swap(next);
            else if (!pull(&sample, ts, running)) return false;

            // MF clamps pre-edit packets to zero. Only the last can straddle
            // the cut. Its end is the first positive timestamp, not its size.
            if (seeking && preroll && ts == 0) {
                if (!pull(&next, nextTime, running)) {
                    if (!ended) return false;
                    nextTime = 0;
                } else if (nextTime == 0) continue;
            }
            ComPtr<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) ||
                FAILED(buffer->Lock(&data, nullptr, &length))) return false;
            const auto frames = length / align;
            auto slice = seeking ? audioSeekSlice(target, ts, rate, frames) : AudioSeekSlice{};
            if (seeking && preroll && ts == 0 && nextTime > 0) {
                const auto end = std::llround(nextTime * (rate / 1e7));
                if (end < frames) {
                    const auto wanted = std::llround(target * (rate / 1e7));
                    slice.skipFrames = (std::min<uint64_t>)(frames, frames - end + wanted);
                }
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

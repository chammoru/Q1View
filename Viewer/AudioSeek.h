#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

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

}

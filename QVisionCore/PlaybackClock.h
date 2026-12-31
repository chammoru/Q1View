#pragma once

#include "QCvUtil.h"

#include <algorithm>
#include <climits>

namespace q1 {

// Playback schedule: which frame is due a given time after playback started. Pure arithmetic. The caller owns
// the real clock and polls it, so a frame that stays on screen for minutes blocks nothing.
struct PlaybackClock {
	// Presentation times to follow, or nullptr for input that has none: its frames are evenly spaced.
	const VideoTimeline* timeline = nullptr;
	// Presentation seconds per second. Without a timeline: frames per second.
	double rate = 0;
	long startFrame = 0;
	double startSeconds = 0;

	// Starts with `frame` on screen. If playback was paused during that frame, `paused` is the time it had reached:
	// only the rest of the frame, perhaps a long idle gap, is left. A picture that was late has nothing left.
	void start(long frame, double paused = -1)
	{
		startFrame = frame;
		if (timeline)
			startSeconds = (std::min)((std::max)(paused, timeline->seconds(frame)), timeline->seconds(frame + 1));
	}

	// Presentation time reached after `elapsed` seconds of playback.
	double seconds(double elapsed) const { return startSeconds + elapsed * rate; }

	// Last frame that has begun by then. Past the end of the last frame everything is due, so that the
	// caller also reaches the end marker queued behind it.
	long due(double elapsed) const
	{
		if (!timeline) return startFrame + static_cast<long>(elapsed * rate);
		const long frame = timeline->ordinalAt(seconds(elapsed));
		return frame < timeline->count() ? frame : LONG_MAX;
	}
};

}

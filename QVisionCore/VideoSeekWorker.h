#pragma once
#include "QCvUtil.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace q1 {
// One mailbox per source. The capture belongs exclusively to the worker
// from request() until take() or stop(). Never pass UI buffers to the worker.
class VideoSeekWorker {
public:
	~VideoSeekWorker() { stop(); }

	bool request(cv::VideoCapture& cap, const VideoTimeline& timeline, long index, long count,
		long next = -1, bool relative = false, std::function<void()> notify = {})
	{
		std::lock_guard<std::mutex> lock(mutex);
		// Allow one step to finish even under sustained keyboard repeat.
		// Absolute seeks always supersede both the active and deferred step.
		if (relative && stepping && target >= 0) {
			deferred = index == target ? -1 : index;
			return true;
		}
		if (!worker.joinable()) {
			try {
				worker = std::thread([this, &cap, &timeline] { run(cap, timeline); });
			} catch (const std::system_error&) { return false; }
		}
		if (target < 0) position = next;
		stepping = relative;
		deferred = -1;
		onReady = std::move(notify);
		++generation;
		target = index;
		frames = count;
		queued = true;
		ready = false;
		wake.notify_one();
		return true;
	}

	// UI thread only. Sample requested() before take() clears both targets.
	// After take(), the caller owns the capture and must supply its next
	// ordinal on handoff (-1 if playback or another read invalidated it).
	long pending() const { return target; }
	long requested() const { return deferred >= 0 ? deferred : target; }
	bool complete() const { return ready.load(); }
	bool take(cv::Mat& out)
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!ready) return false;
		out = std::move(result);
		target = -1;
		deferred = -1;
		ready = false;
		return true;
	}

	void stop()
	{
		if (!worker.joinable()) return;
		{
			std::lock_guard<std::mutex> lock(mutex);
			++generation;
			stopping = true;
			wake.notify_one();
		}
		worker.join();
		result.release();
		onReady = {};
		deferred = position = -1;
		target = -1;
		ready = false;
		stopping = queued = false;
	}

private:
	void run(cv::VideoCapture& cap, const VideoTimeline& timeline)
	{
		std::unique_lock<std::mutex> lock(mutex);
		for (;;) {
			wake.wait(lock, [this] { return queued || stopping; });
			if (stopping) return;
			const auto id = generation.load();
			const long index = target;
			long count = frames;
			const auto next = position;
			const bool steps = stepping;
			// Cover a burst of queued arrow repeats without turning an
			// arbitrary long jump into an unbounded sequential decode.
			const long walkLimit = steps ? 64 : 16;
			position = -1;
			queued = false;
			lock.unlock();
			cv::Mat frame;
			bool ok = false;
			long advanced = -1;
			try {
				const SeekCancelled cancelled = [this, id] { return generation != id; };
				// A longer backlog of steps still walks if a seek would start at or
				// before the capture's position: it would decode the same frames,
				// the first ones inside an uninterruptible set().
				const long seekStart = steps ? timeline.seekStart(cap, index) : -1;
				const bool walk = next >= 0 && index >= next &&
					(index - next < walkLimit || (seekStart >= 0 && seekStart <= next));
				if (index > 0 && index == count - 1 && !timeline.indexed()) {
					ok = readLastVideoFrame(cap, frame, count, cancelled);
				} else if (walk) {
					// A forward walk avoids OpenCV's uninterruptible GOP seek.
					advanced = next;
					while (advanced <= index && !cancelled()) {
						if (!cap.grab()) { advanced = -1; break; }
						++advanced;
					}
					// A walk counts frames, but a decoder can leave out a damaged one.
					// A long walk replaces a seek that goes by timestamps and retries:
					// trust its count only if they agree, else fall back to that seek.
					const bool longWalk = index - next >= walkLimit;
					if (longWalk && advanced > next && !timeline.isAt(cap, advanced - 1))
						advanced = -1;
					if (advanced == index + 1 && !cancelled())
						ok = cap.retrieve(frame) && !frame.empty();
					if (!ok && !cancelled()) {
						advanced = -1;
						if (longWalk) ok = timeline.read(cap, frame, index, cancelled);
						if (ok) advanced = index + 1;
					}
				} else {
					ok = timeline.read(cap, frame, index, cancelled);
					if (ok && timeline.indexed()) advanced = index + 1;
				}
			} catch (const std::exception&) {
				advanced = -1;
				// Report a failed decode without replacing the displayed frame.
			}
			lock.lock();
			position = advanced;
			if (generation != id) continue;
			result = ok ? std::move(frame) : cv::Mat();
			ready = true;
			// Only post a wakeup; the UI checks the current mailbox on receipt.
			auto notify = std::move(onReady);
			lock.unlock();
			if (notify) notify();
			lock.lock();
		}
	}
	std::mutex mutex;
	std::condition_variable wake;
	std::thread worker;
	std::atomic<unsigned long long> generation{0};
	std::atomic<bool> ready{false};
	bool queued = false, stopping = false;
	bool stepping = false;
	long deferred = -1, position = -1;
	std::function<void()> onReady;
	long target = -1, frames = 0;
	cv::Mat result;
};
}

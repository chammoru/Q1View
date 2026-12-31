#include "VideoSeekWorker.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr auto kHang = 5s; // hang guard only, never a pass/fail speed threshold

int failed = 0, passed = 0;
void check(bool ok, const char* what, long a = 0, long b = 0)
{
	if (ok) { ++passed; return; }
	++failed;
	printf("FAIL: %s (%ld, %ld)\n", what, a, b);
}
[[noreturn]] void hang(const char* where)
{
	printf("FAIL: HANG in %s\nFAILED: %d passed, %d failed, then hung\n", where, passed, failed + 1);
	fflush(stdout);
	_exit(2); // worker threads may be parked inside the fake capture
}

long idOf(const cv::Mat& m)
{
	if (m.empty()) return -1;
	const cv::Vec3b v = m.at<cv::Vec3b>(0, 0);
	return long(v[0]) | (long(v[1]) << 8);
}

// A capture that never touches a codec: frame i is a 2x2 image whose pixel encodes i.
struct FakeCapture : cv::VideoCapture {
	long count = 1000;
	long pos = 0, grabbed = -1;
	std::atomic<long> sets{0}, grabs{0}, retrieves{0};
	std::atomic<int> inside{0};
	std::atomic<bool> overlap{false}, testOwns{true}, retrieveFails{false};
	std::atomic<long> strayCalls{0}, failGrabAt{-1}, throwGrabAt{-1};

	std::mutex m;
	std::condition_variable cv;
	long gateGrab = -1, gateSets = 0, blockSeq = 0;
	bool stepMode = false, gatesOff = false, blocked = false, open = false;

	struct Scope {
		FakeCapture& f;
		explicit Scope(FakeCapture& fake) : f(fake)
		{
			if (f.inside.fetch_add(1) != 0) f.overlap = true;
			if (f.testOwns) ++f.strayCalls;
		}
		~Scope() { f.inside.fetch_sub(1); }
	};
	enum Call { Set, Grab, Retrieve };
	void maybeGate(Call call)
	{
		std::unique_lock<std::mutex> lock(m);
		bool wait = stepMode;
		if (call == Set && gateSets > 0) { --gateSets; wait = true; }
		if (call == Grab && gateGrab == pos) { gateGrab = -1; wait = true; }
		if (!wait || gatesOff) return;
		++blockSeq;
		blocked = true;
		open = false;
		cv.notify_all();
		cv.wait(lock, [this] { return open || gatesOff; });
		blocked = open = false;
	}
	bool set(int property, double value) override
	{
		Scope scope(*this);
		if (property != cv::CAP_PROP_POS_FRAMES) return false;
		++sets;
		maybeGate(Set);
		if (value < 0 || value >= count) return false;
		pos = long(value);
		grabbed = -1;
		return true;
	}
	bool grab() override
	{
		Scope scope(*this);
		maybeGate(Grab);
		if (pos == throwGrabAt) throw std::runtime_error("decode failed");
		if (pos >= count || pos == failGrabAt) return false;
		grabbed = pos++;
		++grabs;
		return true;
	}
	bool retrieve(cv::OutputArray out, int = 0) override
	{
		Scope scope(*this);
		++retrieves;
		maybeGate(Retrieve);
		if (grabbed < 0 || retrieveFails) return false;
		cv::Mat(2, 2, CV_8UC3, cv::Scalar(grabbed & 255, (grabbed >> 8) & 255, 7)).copyTo(out);
		return true;
	}
	double get(int property) const override
	{
		return property == cv::CAP_PROP_FPS ? 30.0 : property == cv::CAP_PROP_FRAME_COUNT ? double(count) : 0.0;
	}
	bool isOpened() const override { return true; }

	void armGrab(long ordinal) { std::lock_guard<std::mutex> lock(m); gateGrab = ordinal; }
	void armSets(long n) { std::lock_guard<std::mutex> lock(m); gateSets = n; }
	void setStepMode(bool on) { std::lock_guard<std::mutex> lock(m); stepMode = on; }
	void setGatesOff(bool off) { std::lock_guard<std::mutex> lock(m); gatesOff = off; cv.notify_all(); }
	long seq() { std::lock_guard<std::mutex> lock(m); return blockSeq; }
	bool blockedAfter(long after) { std::lock_guard<std::mutex> lock(m); return blocked && blockSeq > after; }
	void waitBlocked(long after = -1)
	{
		std::unique_lock<std::mutex> lock(m);
		if (!cv.wait_for(lock, kHang, [&] { return blocked && blockSeq > after; })) hang("waiting for the worker to enter the capture");
	}
	void unblock() { std::lock_guard<std::mutex> lock(m); open = true; cv.notify_all(); }
};

struct Notes {
	std::mutex m;
	std::condition_variable cv;
	long n = 0;
	std::function<void()> fn() { return [this] { std::lock_guard<std::mutex> lock(m); ++n; cv.notify_all(); }; }
	void waitFor(long want, std::chrono::seconds timeout = kHang)
	{
		std::unique_lock<std::mutex> lock(m);
		if (!cv.wait_for(lock, timeout, [&] { return n >= want; })) hang("waiting for a notification");
	}
	long count() { std::lock_guard<std::mutex> lock(m); return n; }
};

struct Rig {
	FakeCapture cap;
	q1::VideoTimeline timeline; // default: not indexed, so read() uses readVideoFrameAt()
	Notes notes;
	q1::VideoSeekWorker worker; // declared last: destroyed (joined) first
	bool tookOk = false;

	~Rig()
	{
		cap.setGatesOff(true);
		worker.stop();
		check(!cap.overlap && cap.strayCalls == 0, "exclusive capture ownership", cap.strayCalls);
	}

	bool req(long index, long next, bool relative)
	{
		cap.testOwns = false;
		return worker.request(cap, timeline, index, cap.count, next, relative, notes.fn());
	}
	long take()
	{
		cv::Mat m;
		tookOk = worker.take(m);
		if (tookOk) cap.testOwns = true;
		return idOf(m);
	}
	// Request, wait for the notification, but leave the result in the mailbox.
	void reqReady(long index, long next, bool relative)
	{
		const long before = notes.count();
		req(index, next, relative);
		notes.waitFor(before + 1);
	}
	long go(long index, long next, bool relative)
	{
		reqReady(index, next, relative);
		return take();
	}
};

void absolute()
{
	Rig r;
	check(r.worker.pending() == -1 && r.worker.requested() == -1 && !r.worker.complete(), "idle state before first request");
	check(r.req(100, -1, false), "request accepted");
	r.notes.waitFor(1);
	check(r.worker.complete() && r.worker.pending() == 100 && r.worker.requested() == 100, "ready keeps target until take");
	check(r.take() == 100 && r.tookOk, "absolute request delivers its frame");
	check(r.worker.pending() == -1 && r.worker.requested() == -1 && !r.worker.complete(), "take clears the mailbox");
	cv::Mat m;
	check(!r.worker.take(m), "second take returns false");
	check(r.cap.sets == 1 && r.cap.grabs == 1 && r.cap.retrieves == 1, "absolute read: one set, one grab, one retrieve", r.cap.sets, r.cap.grabs);
	check(r.notes.count() == 1, "exactly one notification", r.notes.count());
}

void lastAbsoluteWins()
{
	Rig r;
	r.cap.armSets(2);
	r.req(100, -1, false);
	r.cap.waitBlocked();
	r.req(200, -1, false);
	r.req(300, -1, false);
	check(r.worker.pending() == 300 && !r.worker.complete(), "newest absolute target is pending");
	const long seq = r.cap.seq();
	r.cap.unblock();
	r.cap.waitBlocked(seq); // the worker is now inside the seek for 300
	check(!r.worker.complete() && r.notes.count() == 0, "a superseded result is never visible", r.notes.count());
	check(r.cap.sets == 2, "the middle request never touches the capture", r.cap.sets);
	r.cap.unblock();
	r.notes.waitFor(1);
	check(r.take() == 300, "last absolute request wins");
	check(r.notes.count() == 1, "superseded requests never notify", r.notes.count());

	// Without an index a finished-but-superseded seek leaves no trusted position.
	r.cap.armSets(1);
	r.req(400, -1, false);
	r.cap.waitBlocked(seq + 1);
	r.req(401, -1, false);
	r.cap.unblock();
	r.notes.waitFor(2);
	check(r.take() == 401, "neighbouring absolute request delivered");
	check(r.cap.sets == 4, "position after an unindexed seek is not trusted", r.cap.sets);
}

// Each request brings its own callback: a replaced request's callback must never fire.
void notificationReplaced()
{
	Rig r;
	Notes first;
	r.cap.armSets(1);
	r.cap.testOwns = false;
	check(r.worker.request(r.cap, r.timeline, 100, r.cap.count, -1, false, first.fn()), "request with its own callback accepted");
	r.cap.waitBlocked();
	r.req(200, -1, false);
	r.cap.unblock();
	const auto deadline = Clock::now() + kHang;
	while (!r.worker.complete()) {
		if (Clock::now() > deadline) hang("waiting for the replacement seek");
		std::this_thread::sleep_for(1ms);
	}
	check(r.take() == 200, "replacement request delivered");
	r.worker.stop(); // joins the worker, so whichever callback it chose has returned
	check(first.count() == 0 && r.notes.count() == 1, "only the newest request's callback is notified", first.count(), r.notes.count());
}

// The UI reads the mailbox when it is notified, so the callback must run with the worker's lock released.
void notificationOutsideLock()
{
	Rig r;
	std::promise<void> entered, release;
	const auto resume = release.get_future().share();
	r.cap.testOwns = false;
	// The callback stays inside until the test lets it go. If it gave up by itself, a worker that
	// notifies under its lock could unblock take() just before the wait below expires and pass.
	check(r.worker.request(r.cap, r.timeline, 100, r.cap.count, -1, false,
		[&entered, resume] { entered.set_value(); resume.wait(); }), "request with a blocking callback accepted");
	if (entered.get_future().wait_for(kHang) != std::future_status::ready) hang("waiting for the ready callback");
	// The callback is still running. Another thread must be able to use the worker meanwhile.
	std::promise<long> taken;
	auto result = taken.get_future();
	std::thread reader([&] { cv::Mat m; taken.set_value(r.worker.take(m) ? idOf(m) : -1); });
	// Decided while the callback is still held: take() finishes only if the lock is free.
	const bool unlocked = result.wait_for(kHang) == std::future_status::ready;
	release.set_value();
	if (!unlocked && result.wait_for(kHang) != std::future_status::ready) hang("waiting for take() after the ready callback returned");
	reader.join();
	check(unlocked, "ready callback runs with the worker lock released");
	check(result.get() == 100, "result is in the mailbox when the callback runs");
	r.cap.testOwns = true;
}

void relativeCoalescing()
{
	Rig r;
	check(r.go(10, -1, false) == 10, "seed position");
	const long sets = r.cap.sets, grabs = r.cap.grabs, retrieves = r.cap.retrieves;
	r.cap.armGrab(11);
	r.req(11, 11, true);
	r.cap.waitBlocked();
	check(r.req(12, -1, true) && r.req(13, -1, true) && r.req(14, -1, true), "repeats accepted while a step is active");
	check(r.worker.pending() == 11 && r.worker.requested() == 14 && !r.worker.complete(), "active step kept, repeats merged", r.worker.pending(), r.worker.requested());
	r.cap.unblock();
	r.notes.waitFor(2);
	check(r.worker.pending() == 11 && r.worker.requested() == 14, "deferred target survives completion", r.worker.pending(), r.worker.requested());
	check(r.take() == 11, "active step is delivered, not skipped");
	check(r.worker.pending() == -1 && r.worker.requested() == -1, "take clears the deferred target too", r.worker.requested());
	check(r.go(14, 12, true) == 14, "merged target reached");
	check(r.cap.sets == sets, "stepping forward never seeks", r.cap.sets - sets);
	check(r.cap.grabs == grabs + 4 && r.cap.retrieves == retrieves + 2, "one grab per frame, one retrieve per delivered frame", r.cap.grabs - grabs, r.cap.retrieves - retrieves);

	r.cap.armGrab(15);
	r.req(15, 15, true);
	r.cap.waitBlocked(1);
	r.req(16, -1, true);
	r.req(15, -1, true);
	check(r.worker.requested() == 15, "stepping back onto the active target clears the deferred one", r.worker.requested());
	r.cap.unblock();
	r.notes.waitFor(4);
	check(r.take() == 15, "second step delivered");
}

void absoluteDuringWalk()
{
	{
		Rig r;
		check(r.go(10, -1, false) == 10, "seed position");
		const long sets = r.cap.sets, grabs = r.cap.grabs, notes = r.notes.count();
		r.cap.armGrab(15);
		r.req(20, 11, true); // walk 11..20
		r.cap.waitBlocked();
		r.req(22, -1, false); // absolute request supersedes the walk
		check(r.worker.pending() == 22 && r.worker.requested() == 22, "absolute target replaces the step", r.worker.pending(), r.worker.requested());
		r.cap.unblock();
		r.notes.waitFor(notes + 1);
		check(r.take() == 22, "absolute target delivered");
		check(r.notes.count() == notes + 1, "cancelled walk never notifies", r.notes.count() - notes);
		check(r.cap.sets == sets, "cancelled walk position is reused (no seek)", r.cap.sets - sets);
		check(r.cap.grabs == grabs + 12, "frames 11..22 are each grabbed once", r.cap.grabs - grabs);
	}
	{
		Rig r;
		check(r.go(10, -1, false) == 10, "seed position");
		r.cap.armGrab(15);
		r.req(74, 11, true); // long walk 11..74
		r.cap.waitBlocked();
		const long grabs = r.cap.grabs, notes = r.notes.count();
		r.req(500, -1, false);
		r.cap.unblock();
		r.notes.waitFor(notes + 1);
		check(r.take() == 500, "far absolute target delivered");
		check(r.cap.grabs == grabs + 2, "a cancelled walk stops after the call in flight", r.cap.grabs - grabs);
	}
}

long setsFor(long from, long to, bool relative)
{
	Rig r;
	r.go(from, -1, false);
	const long sets = r.cap.sets;
	check(r.go(to, from + 1, relative) == to, "walk limit case delivers its frame", from, to);
	return r.cap.sets - sets;
}

void walkLimits()
{
	check(setsFor(10, 10 + 64, true) == 0, "relative distance 63 walks");
	check(setsFor(10, 10 + 65, true) == 1, "relative distance 64 seeks");
	check(setsFor(10, 10 + 16, false) == 0, "absolute distance 15 walks");
	check(setsFor(10, 10 + 17, false) == 1, "absolute distance 16 seeks");
	check(setsFor(10, 5, true) == 1, "backward step seeks");
	check(setsFor(10, 10, false) == 1, "re-requesting the shown frame seeks");
	Rig r;
	r.go(10, -1, false);
	const long sets = r.cap.sets;
	check(r.go(11, -1, true) == 11 && r.cap.sets == sets + 1, "unknown position seeks");
}

// States where a result is ready but the caller has not taken it yet.
void readyNotTaken()
{
	{
		Rig r;
		check(r.go(10, -1, false) == 10, "seed position");
		const long sets = r.cap.sets;
		r.reqReady(11, 11, true);
		check(r.worker.complete() && r.worker.pending() == 11, "step ready, not taken");
		r.reqReady(12, -1, false);
		check(r.take() == 12, "request over an untaken result delivers the new frame");
		check(r.cap.sets == sets, "the worker keeps its own position while a result is untaken", r.cap.sets - sets);
	}
	{
		Rig r;
		check(r.go(20, -1, false) == 20, "seed position");
		r.reqReady(21, 21, true); // frame 21 stays in the mailbox
		r.cap.failGrabAt = 30;
		r.reqReady(30, -1, false);
		check(r.take() == -1 && r.tookOk, "a failed request never delivers the previous untaken frame");
	}
	{
		Rig r;
		check(r.go(40, -1, false) == 40, "seed position");
		r.cap.retrieveFails = true;
		r.reqReady(41, 41, true);
		r.cap.retrieveFails = false;
		const long sets = r.cap.sets;
		r.reqReady(42, -1, false);
		check(r.take() == 42, "request after a failed retrieve recovers");
		check(r.cap.sets == sets + 1, "position is forgotten after a failed retrieve", r.cap.sets - sets);
	}
}

void failures()
{
	Rig r;
	check(r.go(10, -1, false) == 10, "seed position");
	r.cap.failGrabAt = 13;
	r.reqReady(15, 11, true);
	check(r.worker.complete(), "failed walk still reports");
	r.cap.failGrabAt = -1;
	long sets = r.cap.sets;
	r.reqReady(14, 999, false); // not taken yet: the failed walk must not leave a position behind
	check(r.take() == 14, "request after a failed walk recovers");
	check(r.cap.sets == sets + 1, "position is forgotten after a failed walk", r.cap.sets - sets);

	r.cap.failGrabAt = 16;
	check(r.go(17, 15, true) == -1 && r.tookOk, "failed decode is delivered as an empty frame");
	r.cap.failGrabAt = -1;

	r.cap.throwGrabAt = 21;
	check(r.go(21, -1, false) == -1 && r.tookOk, "exception is delivered as an empty frame");
	r.cap.throwGrabAt = -1;
	check(r.go(30, -1, false) == 30, "worker survives an exception");

	r.cap.retrieveFails = true;
	check(r.go(31, 31, true) == -1 && r.tookOk, "failed retrieve is delivered as an empty frame");
	r.cap.retrieveFails = false;
	sets = r.cap.sets;
	check(r.go(32, -1, false) == 32 && r.cap.sets == sets + 1, "worker recovers after a failed retrieve");
}

void lastFrame()
{
	Rig r;
	check(r.go(r.cap.count - 1, -1, false) == r.cap.count - 1, "last frame without an index");
	check(r.go(0, -1, false) == 0, "first frame");
	r.cap.testOwns = false;
	check(r.worker.request(r.cap, r.timeline, 1099, 1100, -1, false, r.notes.fn()),
		"request estimated end beyond actual EOF");
	r.notes.waitFor(3);
	check(r.take() == r.cap.count - 1, "overestimated frame count still delivers actual last frame");
}

// Enter the shutdown call on a separate thread. The exact number of
// grabs after release checks cancellation independently of the join wait.
template<class Shutdown>
void joinBlocked(FakeCapture& cap, Shutdown shutdown)
{
	std::promise<void> entering;
	auto done = std::async(std::launch::async, [&] {
		entering.set_value();
		shutdown();
	});
	if (entering.get_future().wait_for(kHang) != std::future_status::ready) hang("starting shutdown");
	check(done.wait_for(100ms) == std::future_status::timeout, "shutdown waits for the capture");
	cap.unblock();
	if (done.wait_for(kHang) != std::future_status::ready) hang("joining blocked worker");
	done.get();
	cap.testOwns = true;
}

void stopping()
{
	{
		FakeCapture next;
		q1::VideoTimeline timeline;
		Rig r;
		r.reqReady(90, -1, false);
		r.worker.stop();
		r.cap.testOwns = true;
		r.cap.release();
		cv::Mat stale;
		check(!r.worker.take(stale), "close discards an unpresented frame");
		next.testOwns = false;
		check(r.worker.request(next, timeline, 0, next.count, 0, true, r.notes.fn()), "open replacement capture");
		r.notes.waitFor(2);
		check(r.take() == 0 && next.grabs == 1 && !r.cap.strayCalls, "new source starts on its own first frame");
		next.testOwns = true;
	}
	{
		Rig r;
		r.worker.stop(); // never started
		check(r.go(5, -1, false) == 5, "request after stop on a fresh worker");
		r.worker.stop(); // idle
		check(r.worker.pending() == -1 && !r.worker.complete(), "idle stop leaves an empty mailbox");
		check(r.go(6, -1, false) == 6, "worker restarts after stop");
	}
	{
		Rig r;
		check(r.go(10, -1, false) == 10, "seed position");
		r.cap.armGrab(15);
		r.req(74, 11, true); // long walk 11..74
		r.cap.waitBlocked();
		const long grabs = r.cap.grabs;
		joinBlocked(r.cap, [&] { r.worker.stop(); });
		const long notes = r.notes.count();
		cv::Mat m;
		check(r.worker.pending() == -1 && r.worker.requested() == -1 && !r.worker.complete() && !r.worker.take(m), "stop discards the request");
		check(r.cap.grabs == grabs + 1, "stop cancels the walk after the call in flight", r.cap.grabs - grabs);
		check(notes == 1, "a stopped request never notifies", notes);
		check(r.go(7, -1, false) == 7, "worker restarts after a stop during work");
		check(r.cap.strayCalls == 0 && !r.cap.overlap, "capture never used outside ownership", r.cap.strayCalls);
	}
	{
		FakeCapture cap;
		q1::VideoTimeline timeline;
		Notes notes;
		auto worker = std::make_unique<q1::VideoSeekWorker>();
		cap.armSets(1);
		cap.testOwns = false;
		check(worker->request(cap, timeline, 100, cap.count, -1, false, notes.fn()), "start before destruction");
		cap.waitBlocked();
		joinBlocked(cap, [&] { worker.reset(); });
		check(!cap.inside && !cap.overlap && !cap.strayCalls && !notes.count(), "destructor joins without publishing");
	}
}

// Seeded schedule explorer: the worker is parked at every capture call and advances only
// when the test grants one call, so a seed always replays the same interleaving.
void fuzz(unsigned seed, int operations)
{
	Rig r;
	std::mt19937 rng(seed);
	auto pick = [&](long n) { return long(rng() % unsigned(n)); };
	long cur = 0, next = -1, want = 0;
	bool bad = false, outstanding = false, stepping = false;
	long target = -1, deferred = -1; // model of the mailbox
	check(r.go(0, -1, false) == 0, "fuzz seed position");
	next = 1;
	r.cap.setStepMode(true);
	long grantedSeq = r.cap.seq();
	auto fail = [&](const char* what, long a, long b) {
		if (!bad) printf("FAIL: fuzz seed %u: %s (%ld, %ld)\n", seed, what, a, b);
		bad = true;
	};
	auto settle = [&] {
		if (r.worker.pending() < 0) return;
		const auto deadline = Clock::now() + kHang;
		while (!r.worker.complete() && !r.cap.blockedAfter(grantedSeq)) {
			if (Clock::now() > deadline) hang("fuzz settle");
			std::this_thread::yield();
		}
		if (r.worker.complete()) {
			if (r.cap.blockedAfter(grantedSeq)) fail("worker is inside the capture while a result is marked ready", r.worker.pending(), 0);
		}
	};
	auto model = [&] {
		const long p = outstanding ? target : -1, q = outstanding ? (deferred >= 0 ? deferred : target) : -1;
		if (r.worker.pending() != p) fail("pending() differs from the model", r.worker.pending(), p);
		if (r.worker.requested() != q) fail("requested() differs from the model", r.worker.requested(), q);
	};
	auto request = [&](long index, bool relative) {
		const long n = next;
		next = -1;
		r.req(index, n, relative);
		if (relative && stepping && outstanding) deferred = index == target ? -1 : index;
		else { outstanding = true; stepping = relative; target = index; deferred = -1; }
		model();
		settle();
	};
	auto poll = [&] {
		if (r.worker.pending() < 0 || !r.worker.complete()) return;
		const long shown = r.worker.pending(), requested = r.worker.requested();
		const long id = r.take();
		if (!r.tookOk || id != shown) fail("delivered frame differs from its target", id, shown);
		outstanding = false;
		deferred = -1;
		model();
		cur = shown;
		next = shown + 1;
		if (requested != shown) request(requested, true);
	};
	for (int i = 0; i < operations && !bad; ++i) {
		const long op = pick(100);
		if (op < 42) {
			if (r.cap.blockedAfter(grantedSeq)) {
				grantedSeq = r.cap.seq();
				r.cap.unblock();
				settle();
			}
		} else if (op < 56) {
			want = pick(r.cap.count);
			request(want, false);
		} else if (op < 82) {
			const long base = r.worker.pending() >= 0 ? r.worker.requested() : cur;
			const long step = base + (pick(4) ? 1 : -1);
			if (step >= 0 && step < r.cap.count) {
				want = step;
				request(step, true);
			}
		} else if (op < 97) {
			poll();
		} else {
			r.cap.setGatesOff(true);
			r.worker.stop();
			r.cap.setGatesOff(false);
			r.cap.testOwns = true;
			grantedSeq = r.cap.seq();
			outstanding = false;
			deferred = -1;
			next = -1;
			want = cur;
			model();
		}
	}
	r.cap.setGatesOff(true);
	const auto deadline = Clock::now() + kHang;
	while (r.worker.pending() >= 0 && !bad) {
		poll();
		if (Clock::now() > deadline) hang("fuzz drain");
		std::this_thread::yield();
	}
	check(!bad, "fuzz: mailbox and delivered frames match the model", seed);
	check(bad || cur == want, "fuzz: settles on the last requested frame", cur, want);
	check(r.cap.strayCalls == 0, "fuzz: capture untouched while the caller owns it", r.cap.strayCalls);
	check(!r.cap.overlap, "fuzz: capture never used by two threads at once");
}

// ---- real files -----------------------------------------------------------

struct CountingCapture : cv::VideoCapture {
	std::atomic<long> sets{0}, grabs{0};
	bool grab() override { ++grabs; return cv::VideoCapture::grab(); }
	bool set(int property, double value) override
	{
		if (property == cv::CAP_PROP_POS_FRAMES) ++sets;
		return cv::VideoCapture::set(property, value);
	}
};

uint64_t hashOf(const cv::Mat& m)
{
	uint64_t h = 1469598103934665603ull ^ (uint64_t(m.rows) << 32 | uint32_t(m.cols));
	const size_t bytes = size_t(m.cols) * m.elemSize();
	for (int y = 0; y < m.rows; ++y) {
		const uchar* p = m.ptr(y);
		for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
	}
	return h;
}

void cancelCfrWalk(const std::wstring& path, const q1::VideoTimeline& timeline,
	const std::vector<uint64_t>& ref)
{
	struct GatedCapture : CountingCapture {
		std::promise<void> entered, resume;
		bool grab() override
		{
			if (grabs == 4) {
				entered.set_value();
				resume.get_future().wait();
			}
			return CountingCapture::grab();
		}
	} cap;
	if (!q1::openVideoCaptureW(cap, path)) { check(false, "open CFR cancellation fixture"); return; }
	Notes notes;
	q1::VideoSeekWorker worker;
	const long count = long(ref.size());
	auto entered = cap.entered.get_future();
	check(worker.request(cap, timeline, 119, count, -1, false, notes.fn()), "start deep CFR seek");
	const auto deadline = Clock::now() + kHang;
	while (!worker.complete() && entered.wait_for(1ms) != std::future_status::ready)
		if (Clock::now() > deadline) hang("waiting for fifth CFR grab");
	const bool interrupted = !worker.complete();
	check(interrupted, "CFR seek can be interrupted before reaching frame 119");
	if (!interrupted) return;
	check(worker.request(cap, timeline, 3, count, -1, false, notes.fn()), "replace CFR seek");
	cap.resume.set_value();
	notes.waitFor(1);
	cv::Mat frame;
	check(worker.pending() == 3 && worker.take(frame) && !frame.empty() && hashOf(frame) == ref[3],
		"only the replacement CFR frame is delivered");
	worker.stop();
	// Five grabs including the interrupted one, then frames 0..3.
	check(notes.count() == 1 && cap.grabs == 9 && cap.sets == 2, "no stale CFR walk or notification", cap.grabs, cap.sets);
}

// Records the frame number of the last direct seek.
struct HintCapture : CountingCapture {
	double hint = -1;
	bool set(int property, double value) override
	{
		if (property == cv::CAP_PROP_POS_FRAMES) hint = value;
		return CountingCapture::set(property, value);
	}
};

// 23.976 fps, sync sample every 48 frames. The frame number of sync sample 240 recomputed from its
// timestamp rounds up to 241, which would aim the direct seek one frame past the request and fall back
// to walking from the previous sync sample. The sample's own ordinal must be used instead.
void cfrHintRounding(const std::wstring& path, const q1::VideoTimeline& timeline, const std::vector<uint64_t>& ref)
{
	HintCapture cap;
	if (!q1::openVideoCaptureW(cap, path)) { check(false, "open CFR rounding fixture"); return; }
	const long key = 240, index = key + 17;
	const double fps = cap.get(cv::CAP_PROP_FPS), keyMs = key * 1001.0 / 24.0;
	check(std::ceil(keyMs * fps / 1000) == key + 1, "fixture frame rate reproduces the timestamp rounding hazard", long(fps * 1000));
	cv::Mat frame;
	check(timeline.read(cap, frame, index) && !frame.empty() && hashOf(frame) == ref[index],
		"CFR read 17 frames past a sync sample shows the exact frame");
	check(cap.sets == 1 && cap.hint == index, "CFR hint uses the sync sample's ordinal: one direct seek", cap.sets, long(cap.hint));
}

// Open GOP: sync frames 48 and 96 each have two leading B-frames, shown before the sync frame but decoded
// after it. A direct seek finds the sync sample by decode position, so it already lands on frame 96 when
// asked for 110 (96 + 16 - 2), not only at 112. One frame earlier it would land on frame 48 and decode the
// whole GOP inside OpenCV, so that request must still take the cancellable walk from the previous sync sample.
void openGopLead(const std::wstring& path, const q1::VideoTimeline& timeline, const std::vector<uint64_t>& ref)
{
	const long key = 96, previousKey = 48, lead = 2;
	for (long index = key + 16 - lead - 1; index <= key + 16; ++index) {
		HintCapture cap;
		if (!q1::openVideoCaptureW(cap, path)) { check(false, "open the open-GOP fixture"); return; }
		cv::Mat frame;
		check(timeline.read(cap, frame, index) && !frame.empty() && hashOf(frame) == ref[index],
			"open-GOP read near a sync sample shows the exact frame", index);
		if (index < key + 16 - lead)
			check(cap.sets == 1 && cap.hint == previousKey + 17,
				"before the leading-frame range the walk starts at the previous sync sample", index, long(cap.hint));
		else
			check(cap.sets == 1 && cap.grabs == 1 && cap.hint == index,
				"a sync sample with leading frames is reached by one direct seek", index, long(cap.hint));
	}
}

void realFile(const std::wstring& path, long expected)
{
	const std::wstring name = path.substr(path.find_last_of(L"\\/") + 1);
	printf("Testing %ls\n", name.c_str());
	std::vector<uint64_t> ref;
	{
		cv::VideoCapture seq;
		if (!q1::openVideoCaptureW(seq, path)) { check(false, "open video"); return; }
		cv::Mat f;
		while (seq.read(f) && !f.empty()) ref.push_back(hashOf(f));
	}
	const long n = long(ref.size());
	CountingCapture cap;
	check(n == expected, "sequential frame count", n, expected);
	if (n != expected || !q1::openVideoCaptureW(cap, path)) { check(false, "decode video"); return; }
	q1::VideoTimeline timeline;
	timeline.open(path, n);
	check(timeline.indexed(), "fixture timeline indexed");
	if (name == L"cfr-gop.mp4") cancelCfrWalk(path, timeline, ref);
	if (name == L"cfr-23976-gop48.mp4") cfrHintRounding(path, timeline, ref);
	if (name == L"cfr-open-gop48.mp4") openGopLead(path, timeline, ref);
	Notes notes;
	long wrong = 0, wrongNext = 0, stepSeeks = 0, steps = 0, seeks = 0, empty = 0;
	const auto start = Clock::now();
	{
		q1::VideoSeekWorker worker;
		auto run = [&](long index, long next, bool relative, cv::Mat& out) {
			const long before = notes.count();
			if (!worker.request(cap, timeline, index, n, next, relative, notes.fn())) return false;
			notes.waitFor(before + 1, 60s);
			return worker.take(out);
		};
		std::vector<long> order;
		const long stride = n > 240 ? n / 120 : 1;
		for (long i = 0; i < n; i += stride) order.push_back(i);
		if (order.back() != n - 1) order.push_back(n - 1);
		std::mt19937 rng(163);
		std::shuffle(order.begin(), order.end(), rng);
		for (long index : order) {
			cv::Mat m;
			if (!run(index, -1, false, m) || m.empty()) { ++empty; continue; }
			++seeks;
			if (hashOf(m) != ref[index]) ++wrong;
			if (index + 1 >= n) continue;
			const long before = cap.sets;
			cv::Mat following;
			if (!run(index + 1, index + 1, true, following) || following.empty()) { ++empty; continue; }
			++steps;
			if (hashOf(following) != ref[index + 1]) ++wrongNext;
			stepSeeks += cap.sets - before;
		}
	}
	const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
	printf("%-22ls frames=%ld indexed=%d seeks=%ld wrong=%ld | next-frame steps=%ld wrong=%ld seeks_during_steps=%ld | empty=%ld | %lld ms\n",
		name.c_str(), n, int(timeline.indexed()), seeks, wrong, steps, wrongNext, stepSeeks, empty, ms);
	check(wrong == 0, "real file: absolute seeks show the exact frame", wrong);
	check(wrongNext == 0, "real file: the following step shows the exact next frame", wrongNext);
	check(empty == 0, "real file: no empty results", empty);
	if (timeline.indexed()) check(stepSeeks == 0, "real file: stepping after a seek never seeks again", stepSeeks);
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	const auto start = Clock::now();
	auto elapsed = [&] { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count(); };
	absolute();
	lastAbsoluteWins();
	notificationReplaced();
	notificationOutsideLock();
	relativeCoalescing();
	walkLimits();
	if (failed) return 1;
	absoluteDuringWalk();
	readyNotTaken();
	failures();
	lastFrame();
	stopping();
	const int scenarioChecks = passed + failed;
	const long long scenarioMs = elapsed();
	for (unsigned seed = 1; seed <= 200; ++seed) fuzz(seed, 400);
	printf("scenario checks=%d in %lld ms, schedule explorer 200 seeds x 400 ops in %lld ms\n", scenarioChecks, scenarioMs, elapsed() - scenarioMs);
	if (argc == 1) {
		// Run from the repository root. Never silently skip missing fixtures.
		const struct { const wchar_t* name; long frames; } fixtures[] = {
			{L"audio-first-vfr.mp4", 20}, {L"cfr-gop.mp4", 150}, {L"cfr-23976-gop48.mp4", 264},
			{L"cfr-open-gop48.mp4", 144},
			{L"seek-vfr.mp4", 90}, {L"seek-vfr-reverse.mp4", 90},
			{L"vfr-gte.mp4", 390}, {L"vfr-lt.mp4", 390},
			{L"vfr-idle-middle.mp4", 7320}, {L"vfr-single-gop.mp4", 1220}
		};
		for (const auto& fixture : fixtures)
			realFile(std::wstring(L"Tests/fixtures/") + fixture.name, fixture.frames);
	} else if (argc != 2 || std::wstring(argv[1]) != L"--fake-only") {
		printf("Usage: VideoSeekWorkerTests.exe [--fake-only]\n");
		return 1;
	}
	printf("Total: %lld ms\n", elapsed());
	printf("%s: %d passed, %d failed\n", failed ? "FAILED" : "ALL PASSED", passed, failed);
	return failed ? 1 : 0;
}

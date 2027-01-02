#include "PlaybackClock.h"
#include "VideoSeekWorker.h"
#include "../Viewer/AudioSeek.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <process.h>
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

void audioSeekSlices()
{
	using q1::audioSeekSlice;
	check(audioSeekSlice(10000000, 0, 48000, 1024).skipFrames == 1024, "audio: discard an early buffer");
	check(audioSeekSlice(10000000, 9990000, 48000, 1024).skipFrames == 48, "audio: trim to sample boundary");
	check(audioSeekSlice(10000001, 10000000, 48000, 1024).skipFrames == 1, "audio: round up partial sample");
	check(audioSeekSlice(10000000, 10100000, 48000, 1024).silenceFrames == 480, "audio: preserve delayed stream gap");
	check(audioSeekSlice(0, 0, 44100, 1024).skipFrames == 0, "audio: do not trim aligned sample");
	std::vector<int64_t> attempts;
	check(q1::seekAudioBeforeTarget(45000000, [&](int64_t pos) { attempts.push_back(pos); return pos <= 35000000; }) &&
		attempts == std::vector<int64_t>({45000000, 35000000}), "audio: retry from an earlier position");
	attempts.clear();
	check(!q1::seekAudioBeforeTarget(10000000, [&](int64_t pos) { attempts.push_back(pos); return false; }) &&
		attempts == std::vector<int64_t>({10000000, 0}), "audio: stop retrying after zero");
}

enum class AudioFixture { Standard, Flash, FiniteEdit, ChirpCut, OffsetCut, MultiCut, Partial, PartialNoB, Gap, End };
void audioEditBoundaries();

void audioSeekFixture(const wchar_t* path, AudioFixture kind = AudioFixture::Standard)
{
	wprintf(L"Audio fixture: %ls\n", path);
	using Microsoft::WRL::ComPtr;
	ComPtr<IMFSourceReader> reader;
	if (FAILED(MFCreateSourceReaderFromURL(path, nullptr, &reader))) { check(false, "audio: open fixture"); return; }
	reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
	reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
	ComPtr<IMFMediaType> type;
	if (FAILED(MFCreateMediaType(&type))) { check(false, "audio: create type"); return; }
	type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
	type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
	if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type.Get()))) { check(false, "audio: configure PCM"); return; }
	ComPtr<IMFMediaType> output;
	reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &output);
	UINT32 rate = 0, channels = 0, bits = 0;
	if (!output || FAILED(output->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
		FAILED(output->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
		FAILED(output->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) || rate != 48000 || channels != 1 || bits != 16) {
		check(false, "audio: fixture PCM format"); return;
	}
	q1::VideoTimeline timeline;
	timeline.open(path, 150);
	const double edited = timeline.audioPrerollSeconds();
	std::atomic<bool> running{true};
	auto read = [&](double seconds, size_t count) {
		q1::AudioSeekReader pcm(reader.Get(), rate, 2, 0, edited);
		std::vector<short> result;
		std::vector<BYTE> block;
		if (!pcm.seek(seconds, running)) return result;
		while (result.size() < count && pcm.read(block, running)) {
			const size_t old = result.size();
			result.resize(old + block.size() / 2);
			memcpy(result.data() + old, block.data(), block.size());
		}
		return result;
	};
	if (kind == AudioFixture::Gap || kind == AudioFixture::End) {
		check(timeline.indexed() && edited > 0, "audio: edited boundary fixture indexed");
		const auto samples = read(0, 4096);
		if (kind == AudioFixture::End)
			check(samples.empty(), "audio: no PCM remains when the edit reaches EOF", long(samples.size()));
		else
			check(samples.size() >= 620 && samples[319] != 0 &&
				std::all_of(samples.begin() + 320, samples.begin() + 620, [](short v) { return v == 0; }),
				"audio: preserve 320 samples followed by a 300-sample gap");
		return;
	}
	if (kind == AudioFixture::PartialNoB) {
		const double start = timeline.audioSeconds(0);
		check(timeline.indexed() && std::abs(start - 15688.0 / 15360) < 1e-6, "audio: video starts before the first audio fragment");
		const auto samples = read(start, 4800);
		const auto first = read(1.024, 4096);
		check(samples.size() >= 4800 && first.size() >= 4096 &&
			std::all_of(samples.begin(), samples.begin() + 127, [](short v) { return v == 0; }) &&
			std::equal(first.begin(), first.begin() + 4096, samples.begin() + 127),
			"audio: retry initial EOF and preserve the 127-frame delay", long(samples.size()));
		return;
	}
	if (kind == AudioFixture::Partial) {
		check(timeline.indexed() && std::abs(timeline.audioSeconds(0) - (2 + 2.0 / 30)) < 1e-6,
			"audio: retain the fragment clock when the file starts at the third fragment");
	}
	if (kind != AudioFixture::Standard && kind != AudioFixture::Partial) {
		const bool finite = kind == AudioFixture::FiniteEdit;
		check(timeline.indexed() && (edited > 0) != finite, "audio: only open-ended edits use the edited clock");
		const double start = timeline.audioSeconds(0);
		if (kind == AudioFixture::Flash || finite) {
			check(std::abs(start + 1.0 / 6 - (finite ? 11584.0 / rate : 0)) < 1e-6, "audio: use the correct clock for the edit duration");
			cv::VideoCapture capture;
			if (!q1::openVideoCaptureW(capture, path)) { check(false, "audio: open flash video"); return; }
			std::vector<double> flashes;
			cv::Mat frame;
			for (long i = 0; capture.read(frame); ++i)
				if (frame.at<cv::Vec3b>(0, 0)[0] > 200) flashes.push_back(timeline.seconds(i));
			check(flashes.size() == 6, "audio: decoded six flashes", long(flashes.size()));
			if (flashes.size() != 6) return;
			for (double position : {0., 0.1, 0.2, 0.5, 1.1, 2.5, 0.}) {
				const auto samples = read(timeline.audioSeconds(position), 48000);
				const auto pulse = std::find_if(samples.begin(), samples.end(), [](short v) { return std::abs(v) > 3000; });
				const auto flash = std::lower_bound(flashes.begin(), flashes.end(), position);
				if (flash == flashes.end()) { check(false, "audio: missing flash"); return; }
				const double expected = *flash - position;
				const double actual = (pulse - samples.begin()) / 48000.0;
				printf("audio: position %.3f pulse %.6f expected %.6f\n", position, actual, expected);
				check(pulse != samples.end() && std::abs(actual - expected) < 0.002, "audio: pulse matches the flash after the cut");
			}
		} else {
			// Use the fixture's edit minus the first tfdt, not the clamped MF timestamps.
			const size_t cut = kind == AudioFixture::MultiCut ? 0xd140 :
				kind == AudioFixture::OffsetCut ? 0x6d40 - 4800 : 0x6d40;
			check(std::llround(edited * rate) == cut, "audio: only the remaining trim is decoded");
			std::vector<short> raw;
			while (raw.size() < cut + 4800) {
				DWORD flags = 0; ComPtr<IMFSample> sample;
				if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample)) || !sample) break;
				ComPtr<IMFMediaBuffer> buffer; BYTE* bytes = nullptr; DWORD length = 0;
				if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&bytes, nullptr, &length))) break;
				const auto old = raw.size();
				raw.resize(old + length / 2);
				memcpy(raw.data() + old, bytes, length);
				buffer->Unlock();
			}
			const auto fromZero = read(0, 48000);
			check(raw.size() >= cut + 4800 && fromZero.size() >= 4800 &&
				std::equal(fromZero.begin(), fromZero.begin() + 4800, raw.begin() + cut),
				"audio: PCM starts at the edit and remains continuous across the boundary");
			const size_t tail = 1024 - cut % 1024;
			const auto boundary = read(double(tail) / rate, 4800);
			check(fromZero.size() >= tail + 4800 && boundary.size() >= 4800 &&
				std::equal(boundary.begin(), boundary.begin() + 4800, fromZero.begin() + tail),
				"audio: the last clamped packet contributes exactly its valid tail");
			const auto middle = read(0.005, 4800);
			check(middle.size() >= 4800 && fromZero.size() >= 5040 &&
				std::equal(middle.begin(), middle.begin() + 4800, fromZero.begin() + 240),
				"audio: seek inside the last clamped packet");
		}
		return;
	}
	std::vector<short> reference;
	for (;;) {
		DWORD flags = 0; LONGLONG ts = 0; ComPtr<IMFSample> sample;
		if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &ts, &sample)) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
		if (!sample) continue;
		ComPtr<IMFMediaBuffer> buffer; BYTE* bytes = nullptr; DWORD length = 0;
		if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&bytes, nullptr, &length))) { check(false, "audio: decode reference"); return; }
		if (ts < 0 || ts > 100000000) { buffer->Unlock(); check(false, "audio: fixture timestamp range"); return; }
		const auto position = static_cast<size_t>(std::llround(ts * rate / 10000000.0));
		reference.resize((std::max)(reference.size(), position + length / 2), 0);
		memcpy(reference.data() + position, bytes, length);
		buffer->Unlock();
	}
	for (LONGLONG relative : {11000000LL, 18000000LL, 21000000LL, 33000000LL, 42000000LL, 11000000LL}) {
		if (kind == AudioFixture::Partial && relative > 21000000) continue;
		const LONGLONG target = relative + std::llround(timeline.audioSeconds(0) * 1e7);
		const auto actual = read(target / 1e7, 4800);
		if (actual.size() < 4800) { check(false, "audio: decode after seek"); continue; }
		const auto offset = std::llround(target * rate / 10000000.0);
		if (offset < 0 || size_t(offset) + actual.size() > reference.size()) { check(false, "audio: reference range"); continue; }
		// AAC overlap at a seek depends on the decoder's previous packet.
		// Check the steady-state signal separately from the first AAC block.
		double first = 0, best = 1e30;
		int lag = 0;
		for (size_t i = 0; i < 1024; ++i) first += std::abs(int(actual[i]) - int(reference[size_t(offset) + i]));
		for (int shift = -480; shift <= 480; ++shift) {
			const auto at = offset + shift;
			if (at < 0 || size_t(at) + 4800 > reference.size()) continue;
			double error = 0;
			for (size_t i = 1024; i < 4800; ++i) error += std::abs(int(actual[i]) - int(reference[size_t(at) + i]));
			if (error < best) { best = error; lag = shift; }
		}
		// Use the same alignment for every window: a damaged prefix must not
		// be able to choose a different lag from the rest of the signal.
		double aligned = 0, worst = 0;
		for (size_t block = 0; block < 1024; block += 128) {
			double error = 0;
			for (size_t i = block; i < block + 128; ++i)
				error += std::abs(int(actual[i]) - int(reference[size_t(offset + lag) + i]));
			aligned += error;
			worst = (std::max)(worst, error / 128);
		}
		printf("audio target %.3f first %.3f aligned first %.3f worst 128 %.3f steady %.3f lag %d\n",
			target / 1e7, first / 1024, aligned / 1024, worst, best / 3776, lag);
		check(worst < 100, "audio: every first-block window agrees with sequential decode", long(worst));
		check(std::any_of(actual.begin(), actual.begin() + 1024, [](short v) { return std::abs(v) > 3000; }),
			"audio: first AAC block contains the signal");
		check(std::abs(lag) <= 1 && best / 3776 < 100, "audio: seek PCM agrees with sequential decode", lag, long(best / 3776));
	}
}

void audioSeekIntegration()
{
	const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) { check(false, "audio: Media Foundation startup"); if (SUCCEEDED(com)) CoUninitialize(); return; }
	audioSeekFixture(L"Tests/fixtures/audio-seek-reference.mp4");
	audioSeekFixture(L"Tests/fixtures/audio-seek-fragmented.mp4");
	audioSeekFixture(L"Tests/fixtures/audio-seek-cut.mp4", AudioFixture::Flash);
	audioSeekFixture(L"Tests/fixtures/audio-seek-duration.mp4", AudioFixture::FiniteEdit);
	audioSeekFixture(L"Tests/fixtures/audio-seek-part.mp4", AudioFixture::Partial);
	audioSeekFixture(L"Tests/fixtures/audio-seek-part-no-b.mp4", AudioFixture::PartialNoB);
	audioSeekFixture(L"Tests/fixtures/audio-seek-chirp-cut.mp4", AudioFixture::ChirpCut);
	audioEditBoundaries();
	audioSeekFixture(L"Tests/fixtures/audio-seek-audio-delay.mp4");
	q1::VideoTimeline delayed;
	delayed.open(L"Tests/fixtures/audio-seek-video-delay.mp4", 150);
	check(delayed.indexed() && std::abs(delayed.audioSeconds(0) - 0.5) < 1e-6, "audio: delayed video maps to the audio timeline");
	if (delayed.indexed())
		audioSeekFixture(L"Tests/fixtures/audio-seek-video-delay.mp4");
	MFShutdown();
	if (SUCCEEDED(com)) CoUninitialize();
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
	double frameMs = 0; // VideoTimeline::read() checks the timestamp of every frame it grabs
	std::atomic<long> sets{0}, grabs{0}, retrieves{0};
	std::atomic<int> inside{0};
	std::atomic<bool> overlap{false}, testOwns{true}, retrieveFails{false};
	std::atomic<long> strayCalls{0}, failGrabAt{-1}, throwGrabAt{-1}, dropAt{-1};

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
		if (pos == dropAt) ++pos; // the decoder leaves this frame out and shows the next one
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
		return property == cv::CAP_PROP_FPS ? 30.0 : property == cv::CAP_PROP_FRAME_COUNT ? double(count) :
			property == cv::CAP_PROP_POS_MSEC ? grabbed * frameMs : 0.0;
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

const std::wstring kGop60 = L"Tests/fixtures/cfr-gop.mp4"; // 150 frames, sync frames 0, 60 and 120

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

	// Use the timeline of a constant 30 fps fixture. The frames stay fake, no codec is involved.
	void index(const std::wstring& path, long frames)
	{
		timeline.open(path, frames);
		check(timeline.indexed(), "fixture timeline indexed for the fake capture");
		cap.count = frames;
		cap.frameMs = 1000.0 / 30;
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

// Without an index the cost of a seek is unknown, so fixed limits decide. longBacklog() has the indexed cases.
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
void fuzz(unsigned seed, int operations, bool backlog = false)
{
	Rig r;
	if (backlog) r.index(kGop60, 150);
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
			const long step = base + (pick(4) ? backlog ? 1 + pick(120) : 1 : -1);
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

// ---- backlogs of 64 or more steps on an indexed file ----------------------

// Sync frames 0, 60 and 120. OpenCV starts 16 frames before the frame it seeks to, so a seek to 76..135 decodes from 60
// and one to 136 or later from 120. Steps walk any distance as long as that start is not ahead of the capture.
void longBacklog()
{
	const struct { long next, target; bool relative, walks; const char* what; } cases[] = {
		{60, 135, true, true, "a seek would start on the frame the capture stands at"},
		{59, 135, true, false, "a seek would start one frame ahead of the capture"},
		{60, 136, true, false, "the next sync frame is close enough to the target"},
		{71, 135, true, true, "distance 64 inside one GOP"},
		{0, 75, true, true, "first GOP"},
		{0, 76, true, false, "second GOP reached by a seek"},
		{74, 137, true, true, "distance 63 walks even past a sync frame"},
		{73, 137, true, false, "distance 64 past a sync frame"},
		{60, 135, false, false, "an absolute jump keeps its own limit"},
		{120, 135, false, true, "absolute distance 15"},
		{119, 135, false, false, "absolute distance 16"},
	};
	for (const auto& c : cases) {
		Rig r;
		r.index(kGop60, 150);
		if (c.next) check(r.go(c.next - 1, -1, false) == c.next - 1, "seed position", c.next);
		long sets = r.cap.sets, grabs = r.cap.grabs, retrieves = r.cap.retrieves;
		check(r.go(c.target, c.next, c.relative) == c.target, "backlog shows the frame it ends on", c.next, c.target);
		check((r.cap.sets == sets) == c.walks, c.what, c.next, c.target);
		if (c.walks) check(r.cap.grabs == grabs + c.target - c.next + 1 && r.cap.retrieves == retrieves + 1,
			"a walk grabs every frame once and retrieves only the last", r.cap.grabs - grabs, r.cap.retrieves - retrieves);
		sets = r.cap.sets, grabs = r.cap.grabs;
		check(r.go(c.target + 1, c.target + 1, true) == c.target + 1 && r.cap.sets == sets && r.cap.grabs == grabs + 1,
			"the step after a backlog continues from its last frame", c.next, c.target);
	}
}

// A long walk must stay as easy to replace as a short one.
void absoluteDuringBacklog()
{
	for (const bool ahead : {false, true}) {
		Rig r;
		r.index(kGop60, 150);
		check(r.go(59, -1, false) == 59, "seed position");
		r.cap.armGrab(100);
		r.req(135, 60, true); // 76 frames
		r.cap.waitBlocked();
		const long target = ahead ? 110 : 20, sets = r.cap.sets, grabs = r.cap.grabs, notes = r.notes.count();
		check(sets == 1, "the backlog is being walked", sets);
		r.req(target, -1, false);
		check(r.worker.pending() == target && r.worker.requested() == target, "absolute target replaces the backlog", r.worker.pending(), r.worker.requested());
		r.cap.unblock();
		r.notes.waitFor(notes + 1);
		check(r.take() == target && r.notes.count() == notes + 1, "only the absolute target is delivered", target);
		// The grab in flight, then either the 10 frames up to 110 or a seek to 0 and the 21 frames up to 20.
		check(r.cap.sets == sets + (ahead ? 0 : 1) && r.cap.grabs == grabs + (ahead ? 11 : 22),
			"the walk stops after the call in flight", r.cap.sets - sets, r.cap.grabs - grabs);
		const long after = r.cap.sets;
		check(r.go(target + 1, target + 1, true) == target + 1 && r.cap.sets == after, "stepping continues from the absolute target", target);
	}
	// The walk is finished but its frame not taken yet: the absolute request starts at the position the walk ended on.
	Rig r;
	r.index(kGop60, 150);
	check(r.go(59, -1, false) == 59, "seed position");
	r.reqReady(135, 60, true);
	const long sets = r.cap.sets, grabs = r.cap.grabs;
	check(r.go(140, -1, false) == 140 && r.cap.sets == sets && r.cap.grabs == grabs + 5,
		"a finished walk hands back the frame after its target", r.cap.sets - sets, r.cap.grabs - grabs);
}

// A walk counts frames, read() goes by their timestamps and retries. A long walk stands in for read(), so it must end on
// the same frame when frame 100, on its way, makes one grab() fail or is left out by the decoder without any error.
void damagedBacklog()
{
	for (const bool dropped : {false, true}) for (const long next : {60L, 71L}) { // 71: the shortest long walk
		Rig r;
		r.index(kGop60, 150);
		check(r.go(next - 1, -1, false) == next - 1, "seed position", next);
		(dropped ? r.cap.dropAt : r.cap.failGrabAt) = 100;
		// read() gets past the dropped frame at once. A grab that always fails stops it from 77 and from 0, but not at 135.
		const long expected = r.cap.sets + (dropped ? 1 : 3);
		check(r.go(135, next, true) == 135, dropped ? "a long walk past a dropped frame ends on the requested frame" :
			"a long walk past a failed grab ends on the requested frame", next);
		check(r.cap.sets == expected, "a long walk that went wrong falls back to read()", next, r.cap.sets - expected);
		check(r.go(136, 136, true) == 136 && r.cap.sets == expected, "the step after the fallback continues from it", next);
	}
	{
		Rig r;
		r.index(kGop60, 150);
		check(r.go(71, -1, false) == 71, "seed position");
		r.cap.failGrabAt = 100;
		const long sets = r.cap.sets;
		check(r.go(135, 72, true) == -1 && r.tookOk && r.cap.sets == sets, "distance 63: a failed grab is still reported at once", r.cap.sets - sets);
	}
	// The walk is replaced after it lost a frame: the absolute request must not continue from its count.
	Rig r;
	r.index(kGop60, 150);
	check(r.go(59, -1, false) == 59, "seed position");
	r.cap.dropAt = 80;
	r.cap.armGrab(100);
	const long notes = r.notes.count();
	r.req(135, 60, true);
	r.cap.waitBlocked();
	r.req(105, -1, false);
	r.cap.unblock();
	r.notes.waitFor(notes + 1);
	const long shown = r.take();
	check(shown == 105, "an absolute request over a walk that lost a frame shows its own frame", shown);
}

void seekStarts()
{
	const FakeCapture cap; // reports 30 fps
	q1::VideoTimeline timeline;
	check(timeline.seekStart(cap, 100) == -1, "no index, no known start");
	// A variable-rate seek is not aimed at a sync frame less than 17 frames before the target.
	timeline.open(L"Tests/fixtures/vfr-gte.mp4", 390); // sync frame every 60 frames
	check(timeline.seekStart(cap, 76) == 0 && timeline.seekStart(cap, 77) == 60, "variable-rate seek start", timeline.seekStart(cap, 76), timeline.seekStart(cap, 77));
	check(timeline.seekStart(cap, -1) == -1 && timeline.seekStart(cap, 390) == -1, "no such frame, no known start");
	// Nor at one whose seek would need a frame number past the last: at 30 fps that rules out all sync frames after 20.
	timeline.open(L"Tests/fixtures/seek-vfr-reverse.mp4", 90); // sync frame every 10 frames
	check(timeline.seekStart(cap, 89) == 20, "variable-rate seek start near the end of the file", timeline.seekStart(cap, 89));
}

// ---- presentation times ---------------------------------------------------

void sameTime(double actual, double expected, const char* what)
{
	check(std::abs(actual - expected) < 1e-6, what, std::lround(actual * 1e6), std::lround(expected * 1e6));
}

std::string be(uint64_t value, int bytes)
{
	std::string s;
	while (bytes--) s += char(value >> (8 * bytes));
	return s;
}

std::string box(const char* type, const std::string& body) { return be(body.size() + 8, 4) + type + body; }

struct Edit { uint64_t duration; int64_t start; };
std::string editList(int version, const std::vector<Edit>& edits)
{
	const int width = version ? 8 : 4;
	std::string list = be(uint64_t(version) << 24, 4) + be(edits.size(), 4);
	for (const auto& e : edits) list += be(e.duration, width) + be(uint64_t(e.start), width) + be(65536, 4);
	return box("edts", box("elst", list));
}

// Opens a header-only MP4: four frames shown at 40, 80, 120 and 160 ms of track time, decoded in the order
// 1 4 2 3 with the last decoded one lasting 500 ms, and a 48 kHz audio track. The movie timescale is 1000.
// The second decoded frame is shown `offset` ms after its decode time of 40 ms.
void openHeader(q1::VideoTimeline& timeline, const std::string& videoEdits, const std::string& audioEdits, long count = 4,
	int offset = 120, uint32_t lastStep = 500)
{
	auto track = [](const char* kind, uint32_t scale, const std::string& edits, const std::string& table) {
		return box("trak", edits + box("mdia", box("mdhd", be(0, 12) + be(scale, 4) + be(0, 8)) +
			box("hdlr", be(0, 8) + kind + be(0, 13)) + box("minf", box("stbl", table))));
	};
	const std::string frames =
		box("stts", be(0, 4) + be(2, 4) + be(3, 4) + be(40, 4) + be(1, 4) + be(lastStep, 4)) +
		box("ctts", be(0, 4) + be(3, 4) + be(1, 4) + be(40, 4) + be(1, 4) + be(uint32_t(offset), 4) + be(2, 4) + be(0, 4));
	const std::string movie = box("moov", box("mvhd", be(0, 12) + be(1000, 4) + be(0, 8)) +
		track("vide", 1000, videoEdits, frames) + track("soun", 48000, audioEdits, ""));
	const auto path = std::filesystem::temp_directory_path() /
		(L"VideoSeekWorkerTests" + std::to_wstring(_getpid()) + L".mp4");
	std::ofstream(path, std::ios::binary) << movie;
	timeline.open(path.wstring(), count);
	std::filesystem::remove(path);
}

void headerTimes()
{
	const double priming = 1024 / 48000.0;
	q1::VideoTimeline usual, late, plain, other;
	openHeader(usual, editList(0, { {620, 40} }), editList(0, { {620, 1024} }));
	check(usual.indexed() && usual.count() == 4, "header-only file is indexed", usual.count());
	sameTime(usual.seconds(0), 0, "the first displayed frame is at 0");
	sameTime(usual.seconds(3), 0.12, "the last displayed frame starts at 120 ms");
	sameTime(usual.seconds(4), 0.62, "the length includes the last sample's 500 ms");
	check(usual.seconds(-1) == -1 && usual.seconds(5) == -1, "no time outside the file");
	const struct { double seconds; long ordinal; } shown[] = {
		{-1, 0}, {0, 0}, {0.0399, 0}, {0.04, 1}, {0.0799, 1}, {0.12, 3}, {0.6199, 3}, {0.62, 4}, {100, 4}
	};
	for (const auto& s : shown)
		check(usual.ordinalAt(s.seconds) == s.ordinal, "frame on screen at a time", usual.ordinalAt(s.seconds), s.ordinal);
	sameTime(usual.audioSeconds(0.1), 0.1 + priming, "the audio position skips the encoder priming");

	for (int version : {0, 1}) {
		openHeader(late, editList(version, { {620, 40} }), editList(version, { {500, -1}, {200, -1}, {620, 1024} }));
		sameTime(late.audioSeconds(0), priming - 0.7, "a delayed audio track has not begun at the first frame");
		sameTime(late.audioSeconds(1), priming + 0.3, "a delayed audio track runs behind the video by its delay");
	}
	openHeader(plain, "", "");
	sameTime(plain.seconds(4), 0.62, "without an edit list the last decode step gives the length");
	sameTime(plain.audioSeconds(0), 0.04, "without edit lists the first frame is 40 ms into both tracks");
	openHeader(other, "", "", 5);
	check(!other.indexed() && other.count() == 0 && other.seconds(0) == -1 && other.ordinalAt(0) == -1,
		"a file without an index has no times", other.count(), other.ordinalAt(0));

	// How long the last displayed frame stays: the edit list knows, the last decode step (500 ms) is only a guess.
	const struct { uint64_t edit; int offset; double length; const char* what; } lengths[] = {
		{5000, 120, 5, "an edit longer than the decode steps gives the length"},
		{130, 120, 0.13, "a shorter edit gives the length"},
		{621, 120, 0.62, "an edit rounded to its own timescale does not replace the exact length"},
		{100, 120, 0.62, "an edit that ends before the last frame begins gives no length"},
		{0, 120, 0.62, "an edit without a duration gives no length"},
		{470, 420, 0.47, "an edit gives the length when the last frame begins late"},
		{620, 420, 0.92, "an edit that only adds up the decode steps gives no length"}
	};
	for (const auto& l : lengths) {
		for (int version : {0, 1}) {
			q1::VideoTimeline edited;
			openHeader(edited, editList(version, { {l.edit, 40} }), "", 4, l.offset);
			sameTime(edited.seconds(4), l.length, l.what);
		}
	}
	q1::VideoTimeline early, backwards;
	openHeader(early, "", "", 4, -20);
	sameTime(early.seconds(1), 0.02, "a version-0 composition offset below zero shows its frame first");
	sameTime(early.seconds(3), 0.1, "and the other frames keep their times");
	openHeader(backwards, "", "", 4, 120, 0x80000000u);
	check(!backwards.indexed(), "a decode step below zero leaves the file without an index");
}

void fixtureTimes()
{
	// Frame rate of the constant-rate files, and the length in the track header.
	const struct { const wchar_t* name; long frames; double fps, length; } fixtures[] = {
		{L"cfr-gop.mp4", 150, 30, 5}, {L"cfr-23976-gop48.mp4", 264, 24000 / 1001.0, 11.011},
		{L"cfr-open-gop48.mp4", 144, 30, 4.8}, {L"cfr-negative-offsets.mp4", 120, 30, 4},
		{L"audio-first-vfr.mp4", 20, 0, 1.866667},
		{L"seek-vfr.mp4", 90, 0, 3.916667}, {L"seek-vfr-reverse.mp4", 90, 0, 4},
		{L"vfr-gte.mp4", 390, 0, 11.816667}, {L"vfr-lt.mp4", 390, 0, 12},
		{L"vfr-idle-middle.mp4", 7320, 0, 240}, {L"vfr-single-gop.mp4", 1220, 0, 39.016667}
	};
	for (const auto& fixture : fixtures) {
		const std::wstring name = fixture.name;
		q1::VideoTimeline timeline;
		timeline.open(L"Tests/fixtures/" + name, fixture.frames);
		check(timeline.count() == fixture.frames, "every fixture frame has a time", timeline.count(), fixture.frames);
		sameTime(timeline.seconds(fixture.frames), fixture.length, "fixture length includes the last sample");
		long wrongTime = 0, wrongFrame = 0;
		for (long i = 0; i < timeline.count(); ++i) {
			const double t = timeline.seconds(i);
			if (fixture.fps && std::abs(t - i / fixture.fps) > 1e-6) ++wrongTime;
			if (timeline.ordinalAt(t) != i || timeline.ordinalAt((t + timeline.seconds(i + 1)) / 2) != i) ++wrongFrame;
		}
		check(wrongTime == 0, "constant rate: a frame's time is frame / fps", wrongTime);
		check(wrongFrame == 0, "a frame is on screen from its own time until the next one", wrongFrame);
		if (name == L"vfr-idle-middle.mp4") {
			sameTime(timeline.seconds(3600), 60, "the 60 Hz part ends after a minute");
			sameTime(timeline.seconds(3601), 61, "the 1 Hz part follows");
			sameTime(timeline.seconds(3736), 180.266667, "frame 3736 is at 3 minutes, not at 3736 / average fps");
			check(timeline.ordinalAt(100.5) == 3640, "frame on screen inside the 1 Hz part", timeline.ordinalAt(100.5));
		}
		if (name == L"audio-first-vfr.mp4")
			sameTime(timeline.audioSeconds(0), 1024 / 8000.0, "audio-first file: the position skips the priming");
	}
	// Fragmented files and edit lists. `reported` is the number of frames that the capture claims. The first frame of a
	// fragmented file is `sound` seconds after the first audio sample: the reorder delay, or the empty edit in front.
	const struct { const wchar_t* name; long reported, frames; double length, sound; } others[] = {
		{L"frag-cfr.mp4", 90, 90, 3, 2 / 30.0}, {L"frag-vfr-audio.mp4", 93, 90, 404 / 90.0, 8 / 90.0},
		{L"frag-vfr-short.mp4", 90, 90, 404 / 90.0, 0}, {L"frag-vfr-sidx.mp4", 132, 90, 404 / 90.0, 8 / 90.0},
		{L"frag-vfr-gap.mp4", 93, 66, 404 / 90.0, 0}, {L"edit-delay-vfr.mp4", 90, 90, 4.5, 0.5},
		// Video starts 500 ms into the movie; the audio edit skips one AAC packet.
		{L"edit-delay-aac.mp4", 60, 60, 2, 0.5 + 1024.0 / 48000},
		{L"edit-trim-vfr.mp4", 90, 70, 316 / 90.0, 0}, {L"edit-two.mp4", 90, 60, 2, 0},
		{L"edit-trim-negative-offsets.mp4", 70, 54, 2.3, 0}
	};
	for (const auto& fixture : others) {
		q1::VideoTimeline timeline;
		timeline.open(std::wstring(L"Tests/fixtures/") + fixture.name, fixture.reported);
		check(timeline.count() == fixture.frames, "every frame that is shown has a time", timeline.count(), fixture.frames);
		sameTime(timeline.seconds(fixture.frames), fixture.length, "the length follows the fragments or the edit list");
		sameTime(timeline.audioSeconds(0), fixture.sound, "the first frame lies where the movie timeline puts it");
		if (wcscmp(fixture.name, L"edit-delay-aac.mp4") == 0)
			sameTime(timeline.audioSeconds(timeline.seconds(30)), 1.5 + 1024.0 / 48000,
				"seeking to one second preserves the video delay and audio priming");
		long wrong = 0;
		for (long i = 0; i < timeline.count(); ++i) wrong += timeline.ordinalAt(timeline.seconds(i)) != i;
		check(wrong == 0, "a frame is on screen from its own time on", wrong);
	}
	q1::VideoTimeline other;
	other.open(L"Tests/VideoSeekWorkerTests.cpp", 10);
	check(!other.indexed() && other.seconds(0) == -1 && other.ordinalAt(1) == -1, "a file that is no MP4 has no times");
}

// ---- playback schedule ----------------------------------------------------

void due(const q1::PlaybackClock& clock, double elapsed, long expected, const char* what)
{
	check(clock.due(elapsed) == expected, what, clock.due(elapsed), expected);
}

// Input without presentation times: exactly the evenly spaced schedule it always had.
void evenSchedule()
{
	q1::PlaybackClock clock;
	clock.rate = 25;
	clock.start(10, 3.0);
	due(clock, 0, 10, "even: the first frame is on screen at once");
	due(clock, 0.0399, 10, "even: the next frame is not due early");
	due(clock, 0.0401, 11, "even: one frame every 40 ms");
	due(clock, 100, 2510, "even: the schedule has no end of its own");
	clock.rate = 50;
	due(clock, 0.0401, 12, "even: twice the rate");
}

void timelineSchedule()
{
	q1::VideoTimeline idle, constant;
	idle.open(L"Tests/fixtures/vfr-idle-middle.mp4", 7320); // 60 s at 60 Hz, 2 min at 1 Hz, 1 min at 60 Hz
	constant.open(L"Tests/fixtures/cfr-gop.mp4", 150);
	if (!idle.indexed() || !constant.indexed()) { check(false, "schedule fixtures are indexed"); return; }
	const double frame = 1 / 60.0;
	q1::PlaybackClock clock;
	clock.timeline = &idle;
	clock.rate = 1;

	clock.start(0);
	due(clock, 0, 0, "the first frame is on screen at once");
	due(clock, 10, 600, "60 Hz part runs at 60 Hz");
	due(clock, 60.9, 3600, "a frame of the 1 Hz part stays for its second");
	due(clock, 61.1, 3601, "the next one follows after it");
	due(clock, 180.267, 3736, "frame 3736 is due after 3 minutes");
	due(clock, 239.99, 7319, "the last frame stays for its own duration");
	due(clock, 240.01, LONG_MAX, "after it the end marker is due");

	// Seeks and drops: the schedule depends on the start and the clock, never on what was shown.
	clock.start(3718);
	due(clock, 0.99, 3718, "after a seek into the 1 Hz part the frame stays for its second");
	due(clock, 2 + 10.5 * frame, 3730, "back in the 60 Hz part frames speed up again");
	due(clock, 2 + 40.5 * frame, 3760, "a late caller is told the newest due frame and drops the others");

	// Pause and resume inside a frame that lasts a second.
	clock.start(3600);
	const double paused = clock.seconds(0.7);
	sameTime(paused, 60.7, "position at the pause");
	clock.start(3600, paused);
	due(clock, 0.29, 3600, "resume waits for the rest of the second");
	due(clock, 0.31, 3601, "and not for a whole one");
	clock.start(3600, 62.5);
	due(clock, 0, 3601, "a frame that was still on screen after its time has nothing left");
	due(clock, 0.99, 3601, "and playback goes on from its end");
	clock.start(3601, paused);
	sameTime(clock.seconds(0), 61, "a frame that did not contain the pause starts at its beginning");
	clock.start(0, -1);
	due(clock, 0.9 * frame, 0, "no pause position: from the beginning");

	// Rate changes restart the clock at the frame on screen.
	clock.rate = 2;
	clock.start(3600);
	due(clock, 0.49, 3600, "double speed: half a second per frame of the 1 Hz part");
	due(clock, 0.51, 3601, "double speed: next frame");
	sameTime(clock.seconds(10), 80, "double speed covers 20 s in 10 s");
	clock.rate = 0.5;
	clock.start(0);
	due(clock, 1.01, 30, "half speed: 30 frames per second in the 60 Hz part");

	// A constant rate gives the schedule it always had.
	q1::PlaybackClock even, timed;
	even.rate = 30;
	timed.timeline = &constant;
	timed.rate = 1;
	long different = 0;
	for (long start : {0L, 7L, 149L}) {
		even.start(start);
		timed.start(start);
		for (double t = 0.0005; start + t * 30 < 150; t += 0.001) if (even.due(t) != timed.due(t)) ++different;
	}
	check(different == 0, "constant rate: same schedule as frame / fps", different);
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

// Records the frame number of the last direct seek. `rate` scales the frame rate it reports.
struct HintCapture : CountingCapture {
	double hint = -1, rate = 1;
	bool set(int property, double value) override
	{
		if (property == cv::CAP_PROP_POS_FRAMES) hint = value;
		return CountingCapture::set(property, value);
	}
	double get(int property) const override
	{
		const double value = CountingCapture::get(property);
		return property == cv::CAP_PROP_FPS ? value * rate : value;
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
// after it. A direct seek finds the sync sample by decode time, so it already lands on frame 96 when asked
// for 110 (96 + 16 - 2), not only at 112. One frame earlier the seek would select frame 48 and decode that
// whole GOP inside OpenCV, so that request must still take the cancellable walk from the previous sync sample.
// The same goes for a fragmented file without an edit list, where every frame is decoded two frames early.
// These checks see which seek is chosen and that the frame is exact, not where FFmpeg lands.
void openGopLead(const std::wstring& path, const q1::VideoTimeline& timeline, const std::vector<uint64_t>& ref,
	const long key = 96, const long previousKey = 48, const long lead = 2)
{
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
				"a target in the leading-frame range takes one direct seek", index, long(cap.hint));
	}
	// OpenCV derives the seek time from the frame rate it reports and rounds it to a tick (512 per frame
	// here). Were that rate off by a quarter tick or more at the target, the seek could fall just before
	// the sync sample, so the range is given up. Only the reported rate changes: the seeks still land.
	for (double driftTicks : {0.1, 5.0, -5.0}) {
		for (long index : {key + 14, key + 15, key + 16}) {
			HintCapture cap;
			if (!q1::openVideoCaptureW(cap, path)) { check(false, "open the open-GOP fixture"); return; }
			cap.rate = 1 + driftTicks / 512 / index;
			cv::Mat frame;
			check(timeline.read(cap, frame, index) && !frame.empty() && hashOf(frame) == ref[index],
				"open-GOP read at a drifting frame rate shows the exact frame", index);
			const bool direct = std::abs(driftTicks) < 0.25 || index == key + 16;
			check(cap.sets == 1 && cap.hint == (direct ? index : previousKey + 17),
				direct ? "a drift well below a tick, and the +16 seek at any rate, stay direct"
					: "an inexact frame rate gives up the leading-frame range", index, long(cap.hint));
		}
	}
}

// ---- index-only files -----------------------------------------------------

// Just enough of an MP4 for VideoTimeline::open: one constant-rate video track in which each sync frame
// after the first has leading frames, shown before the sync frame but decoded after it.
struct IndexSpec {
	long frames = 144, gop = 48;
	std::vector<long> leads{2};                // per sync frame after the first; the last entry repeats
	uint32_t scale = 15360, step = 512;        // ticks per second and per frame
	uint32_t decodeStep = 0;                   // decode duration of every sample, when it is not `step`
	long oddAt = -1;                           // one sample whose decode duration is `oddStep` instead
	uint32_t oddStep = 0;
	long startDelay = 0;                       // frames added to the reorder delay the leading frames need;
	                                           // below zero some frames are shown before they are decoded
	bool editList = true;                      // without one, presentation starts later by the whole delay
	bool rollGroup = false, syncGroup = false, cutGroup = false; // sample group descriptions, written in this order
	bool strayTail = false;                    // four bytes after the last box of the sample table
};

std::filesystem::path writeIndex(const IndexSpec& spec)
{
	static int serial = 0;
	auto be = [](uint32_t v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
	auto box = [&](const char* type, const std::string& body) { return be(uint32_t(body.size() + 8)) + type + body; };
	auto leadOf = [&](long key) {
		const size_t n = size_t(key / spec.gop);
		return n ? spec.leads[(std::min)(n, spec.leads.size()) - 1] : 0L;
	};
	// Decode order: each sync frame, then its leading frames, then the rest of its GOP.
	std::vector<long> shown;
	std::string sync;
	uint32_t syncCount = 0;
	for (long key = 0; key < spec.frames; key += spec.gop) {
		sync += be(uint32_t(shown.size() + 1));
		++syncCount;
		shown.push_back(key);
		for (long i = key - leadOf(key); i < key; ++i) shown.push_back(i);
		const long next = key + spec.gop, end = next < spec.frames ? next - leadOf(next) : spec.frames;
		for (long i = key + 1; i < end; ++i) shown.push_back(i);
	}
	const uint32_t count = uint32_t(shown.size());
	std::vector<int64_t> decode(count, 0);
	std::string durations;
	for (uint32_t i = 0; i < count; ++i) {
		const uint32_t duration = long(i) == spec.oddAt ? spec.oddStep : spec.decodeStep ? spec.decodeStep : spec.step;
		durations += be(1) + be(duration);
		if (i + 1 < count) decode[i + 1] = decode[i] + duration;
	}
	// The delay keeps every composition offset non-negative; an edit list takes it out again.
	int64_t delay = int64_t(spec.startDelay) * spec.step;
	for (uint32_t i = 0; i < count; ++i)
		delay = (std::max)(delay, decode[i] - int64_t(shown[i]) * spec.step + int64_t(spec.startDelay) * spec.step);
	std::string offsets;
	for (uint32_t i = 0; i < count; ++i)
		offsets += be(1) + be(uint32_t(int64_t(shown[i]) * spec.step + delay - decode[i]));
	std::string table = box("stts", be(0) + be(count) + durations) +
		box("ctts", be(spec.startDelay < 0 ? 1u << 24 : 0) + be(count) + offsets) + box("stss", be(0) + be(syncCount) + sync);
	if (spec.rollGroup) table += box("sgpd", be(1u << 24) + "roll" + be(2) + be(1) + std::string(2, '\0'));
	if (spec.syncGroup) table += box("sgpd", be(1u << 24) + "sync" + be(1) + be(1) + std::string(1, '\x15'));
	if (spec.cutGroup) table += box("sgpd", be(1u << 24)); // ends before its grouping type
	if (spec.strayTail) table += std::string(4, '\0');
	const uint32_t duration = count * spec.step;
	const std::string media = box("hdlr", be(0) + be(0) + "vide" + std::string(13, '\0')) +
		box("mdhd", be(0) + be(0) + be(0) + be(spec.scale) + be(duration) + be(0)) + box("minf", box("stbl", table));
	const std::string edit = box("edts", box("elst", be(0) + be(1) + be(duration) + be(uint32_t(delay)) + be(65536)));
	const std::string movie = box("moov", box("trak", (spec.editList ? edit : std::string()) + box("mdia", media)));
	const auto path = std::filesystem::temp_directory_path() / (L"q1view-seek-index-" +
		std::to_wstring(_getpid()) + L"-" + std::to_wstring(++serial) + L".mp4");
	std::ofstream file(path, std::ios::binary);
	file.write(movie.data(), std::streamsize(movie.size()));
	file.close();
	if (file.fail()) check(false, "write an index-only file", serial);
	return path;
}

// A capture without a codec for an index-only file: frame i is shown at i * step ticks, and a seek
// lands exactly where it is aimed. `fps` is only what the capture reports.
struct TimedCapture : cv::VideoCapture {
	double fps = 0, scale = 0;
	long count = 0, step = 0, pos = 0, grabbed = -1, sets = 0;
	double hint = -1;
	bool set(int property, double value) override
	{
		if (property != cv::CAP_PROP_POS_FRAMES || value < 0 || value >= count) return false;
		++sets;
		hint = value;
		pos = long(value);
		grabbed = -1;
		return true;
	}
	bool grab() override
	{
		if (pos >= count) return false;
		grabbed = pos++;
		return true;
	}
	bool retrieve(cv::OutputArray out, int = 0) override
	{
		if (grabbed < 0) return false;
		cv::Mat(2, 2, CV_8UC3, cv::Scalar(grabbed & 255, (grabbed >> 8) & 255, 7)).copyTo(out);
		return true;
	}
	double get(int property) const override
	{
		if (property == cv::CAP_PROP_FPS) return fps;
		return property == cv::CAP_PROP_POS_MSEC ? double(int64_t(grabbed) * step) * 1000.0 / scale : 0.0;
	}
	bool isOpened() const override { return true; }
};

// The frame number of the one seek that reads `index` from a timeline opened on `spec`, or -1 if the
// read fails, delivers another frame or seeks more than once. Only the plan is seen here, not where
// FFmpeg would land. `rate` scales the reported frame rate; `reuse` is a timeline to open again.
long indexPlan(const IndexSpec& spec, long index, double rate = 1, q1::VideoTimeline* reuse = nullptr)
{
	const auto path = writeIndex(spec);
	q1::VideoTimeline fresh;
	q1::VideoTimeline& timeline = reuse ? *reuse : fresh;
	timeline.open(path.wstring(), spec.frames);
	std::error_code ignored;
	std::filesystem::remove(path, ignored);
	TimedCapture cap;
	cap.count = spec.frames;
	cap.step = long(spec.step);
	cap.scale = spec.scale;
	cap.fps = double(spec.scale) / spec.step * rate;
	cv::Mat frame;
	if (!timeline.indexed() || !timeline.read(cap, frame, index) || idOf(frame) != index || cap.sets != 1) return -1;
	const long start = timeline.seekStart(cap, index);
	const long anchor = start + 17 + (spec.syncGroup && spec.editList && rate == 1 ? 1 : 0);
	check(cap.hint == (start == 0 ? 0 : (std::min)(index, anchor)), "index-only file: seekStart() names the sync frame of the seek", index, start);
	return long(cap.hint);
}

// Without a leading-frame shortcut, walk from the previous sync sample's anchor through +15.
// Explicit sync groups use +18 instead of +17 on the regular, exact-rate path.
void indexPlans()
{
	const IndexSpec base; // 30 fps, sync frames 0, 48 and 96, two leading frames each
	check(indexPlan(base, 109) == 65 && indexPlan(base, 110) == 110 && indexPlan(base, 112) == 112,
		"index-only file: the leading-frame range starts at +14", indexPlan(base, 109), indexPlan(base, 110));
	// Each sync frame has its own count: 62 is 48 + 14 and 110 is 96 + 14.
	IndexSpec late = base, early = base;
	late.leads = {0, 2};
	early.leads = {2, 0};
	check(indexPlan(late, 62) == 0 && indexPlan(late, 110) == 110,
		"index-only file: only the later sync frame has leading frames", indexPlan(late, 62), indexPlan(late, 110));
	check(indexPlan(early, 62) == 62 && indexPlan(early, 110) == 65,
		"index-only file: only the earlier sync frame has leading frames", indexPlan(early, 62), indexPlan(early, 110));
	// A timeline that is opened again forgets the previous file's counts.
	IndexSpec closed = base;
	closed.leads = {0};
	q1::VideoTimeline reopened;
	const long first = indexPlan(base, 110, 1, &reopened), second = indexPlan(closed, 110, 1, &reopened);
	check(first == 110 && second == 65, "index-only file: reopening a timeline drops the old leading frames", first, second);
	// The seek time is rounded to a tick, so a drift counts by how many ticks a frame has: 0.00006 frame
	// at frame 110 is 0.03 tick of 512, but 0.36 tick when a frame is 6000 ticks (15 fps at 90 kHz).
	IndexSpec coarse = base;
	coarse.scale = 90000;
	coarse.step = 6000;
	const double drift = 1 + 6e-5 / 110;
	check(indexPlan(base, 110, drift) == 110, "index-only file: a drift far below a tick keeps the range", indexPlan(base, 110, drift));
	check(indexPlan(coarse, 110) == 110 && indexPlan(coarse, 110, drift) == 65 && indexPlan(coarse, 112, drift) == 112,
		"index-only file: rate drift is judged in ticks, not in frames", indexPlan(coarse, 110), indexPlan(coarse, 110, drift));
	check(indexPlan(base, 110, 1 + 1e-4) == 65 && indexPlan(base, 110, 1 - 1e-4) == 65 && indexPlan(base, 112, 1 + 1e-4) == 112,
		"index-only file: a rate that is off either way gives up the range", indexPlan(base, 110, 1 + 1e-4), indexPlan(base, 110, 1 - 1e-4));
	// With 16 leading frames the range would reach the sync frame itself, but OpenCV seeks again from
	// further back when the first frame it decodes is already the target.
	IndexSpec deep = base;
	deep.leads = {16};
	check(indexPlan(deep, 96) == 65 && indexPlan(deep, 97) == 97,
		"index-only file: a sync frame is never its own direct-seek target", indexPlan(deep, 96), indexPlan(deep, 97));
	// FFmpeg does not land on a sync sample marked as an open-GOP key sample for a request near its own
	// time. Only a 'sync' group description marks a file, wherever it stands among the others; a sample
	// table that cannot be walked to its end is treated the same way, and so is a group description
	// that ends before its grouping type.
	IndexSpec rolled = base, marked = base, torn = base, cut = base;
	rolled.rollGroup = true;
	marked.rollGroup = marked.syncGroup = true;
	torn.strayTail = true;
	cut.cutGroup = true;
	check(indexPlan(rolled, 110) == 110, "index-only file: another sample group keeps the range", indexPlan(rolled, 110));
	check(indexPlan(marked, 110) == 66 && indexPlan(marked, 112) == 112,
		"index-only file: a 'sync' sample group gives up the range", indexPlan(marked, 110), indexPlan(marked, 112));
	check(indexPlan(marked, 113) == 113 && indexPlan(marked, 114) == 114 && indexPlan(marked, 115) == 114,
		"index-only file: delay the marked anchor without overshooting +17");
	check(indexPlan(marked, 115, 1.01) == 113, "index-only file: keep the old anchor for a drifting rate");
	check(indexPlan(marked, 115, 1, &reopened) == 114 && indexPlan(closed, 115, 1, &reopened) == 113,
		"index-only file: reopening clears the marked anchor");
	check(indexPlan(torn, 110) == 65 && indexPlan(torn, 112) == 112,
		"index-only file: an unreadable end of the sample table gives up the range", indexPlan(torn, 110), indexPlan(torn, 112));
	check(indexPlan(cut, 110) == 65 && indexPlan(cut, 112) == 112,
		"index-only file: a group description without its grouping type gives up the range", indexPlan(cut, 110), indexPlan(cut, 112));
	// Leading frames are counted in samples, which is decode time only while every decode step equals
	// the presentation step: one odd step anywhere, or an even but different decode rate, will not do.
	// The last sample's own duration is not a step between two samples.
	IndexSpec oddEarly = base, oddLast = base, oddTail = base, stretched = base;
	oddEarly.oddAt = 1;
	oddLast.oddAt = base.frames - 2;
	oddTail.oddAt = base.frames - 1;
	oddEarly.oddStep = oddLast.oddStep = oddTail.oddStep = stretched.decodeStep = 1024;
	check(indexPlan(oddEarly, 110) == 65 && indexPlan(oddEarly, 112) == 112,
		"index-only file: an odd decode step gives up the range", indexPlan(oddEarly, 110), indexPlan(oddEarly, 112));
	check(indexPlan(oddLast, 110) == 65, "index-only file: the last decode step counts too", indexPlan(oddLast, 110));
	check(indexPlan(oddTail, 110) == 110, "index-only file: the last sample's duration is not a decode step", indexPlan(oddTail, 110));
	check(indexPlan(stretched, 110) == 65 && indexPlan(stretched, 112) == 112,
		"index-only file: a decode rate unlike the presentation rate gives up the range", indexPlan(stretched, 110), indexPlan(stretched, 112));
	// Without an edit list FFmpeg compares decode times with a request that is later by the start delay.
	// In 16-frame GOPs whose sync frames have 15 leading frames, a delay of two frames lets the range of
	// sync frame 32 select sync frame 48, so it is given up there; one frame of delay still fits, and
	// the last sync frame has no such neighbour.
	IndexSpec tight;
	tight.frames = 64;
	tight.gop = 16;
	tight.leads = {15};
	tight.startDelay = 1;
	IndexSpec bare = tight, snug = tight;
	bare.editList = snug.editList = false;
	snug.startDelay = 0;
	check(indexPlan(tight, 47) == 47 && indexPlan(tight, 63) == 63,
		"index-only file: a short GOP with an edit list keeps the range", indexPlan(tight, 47), indexPlan(tight, 63));
	check(indexPlan(snug, 47) == 47,
		"index-only file: a short GOP without an edit list keeps the range while its delay fits", indexPlan(snug, 47));
	check(indexPlan(bare, 31) == 0 && indexPlan(bare, 47) == 33 && indexPlan(bare, 63) == 63,
		"index-only file: a short GOP without an edit list gives up the range", indexPlan(bare, 31), indexPlan(bare, 47));
	// Without an edit list a first presentation time below zero makes every request earlier instead,
	// so the start of the range would fall into the previous GOP.
	IndexSpec ahead = base;
	ahead.editList = false;
	ahead.startDelay = -2;
	check(indexPlan(ahead, 110) == 65 && indexPlan(ahead, 112) == 112,
		"index-only file: a negative start without an edit list gives up the range", indexPlan(ahead, 110), indexPlan(ahead, 112));
}

// The worker trusts seekStart() to describe what read() does. Compare it, for every frame of a file, with the first frame
// number that read() seeks to: 0, the target itself, or 17 past the sync frame (in OpenCV's numbering, which goes by time).
void seekStartMatchesRead(const q1::VideoTimeline& timeline, const std::vector<double>& times, double fps)
{
	struct PlanCapture : cv::VideoCapture { // refuses every seek, so read() only shows what it would try
		double fps = 0, first = -1;
		bool set(int, double value) override { if (first < 0) first = value; return false; }
		double get(int property) const override { return property == cv::CAP_PROP_FPS ? fps : 0.0; }
	} cap;
	cap.fps = fps;
	long wrong = 0, where = -1;
	for (long i = 0; i < long(times.size()); ++i) {
		cv::Mat m;
		cap.first = -1;
		// Given up after the first seek: a failed read would refute a supplementary index.
		timeline.read(cap, m, i, [&] { return cap.first >= 0; });
		const long start = timeline.seekStart(cap, i);
		if (start == 0 ? cap.first == 0 : start > 0 && (i - start <= 16 ? cap.first == i :
			std::abs(cap.first - 17 - times[start] * fps / 1000) <= 1)) continue;
		if (!wrong++) where = i;
	}
	check(wrong == 0, "real file: seekStart() names the sync frame that read() seeks to first", wrong, where);
}

// ---- supplementary index: fragmented files and edit lists -------------------

// A decoder whose clock runs ahead of the container's from some point on.
struct ShiftedCapture : CountingCapture {
	double from = 0, shift = 0;
	double get(int property) const override
	{
		const double value = CountingCapture::get(property);
		return property == cv::CAP_PROP_POS_MSEC && value >= from ? value + shift : value;
	}
};

// The index is worked out from the container alone. Once the decoder contradicts it, no ordinal is known
// any more: the file is read as if it had never been indexed.
void contradictedIndex(const std::wstring& path, long reported, const std::vector<uint64_t>& ref, double interval)
{
	const long n = long(ref.size());
	// Shifted by a whole frame, the timestamps still look right but belong to the neighbouring frames.
	const struct { double from, shift; } clocks[] = {{0, 0.25}, {0, interval}, {1000, 0.25}};
	for (const auto& clock : clocks) for (const long index : {n - 20, n - 1}) {
		ShiftedCapture cap;
		cv::VideoCapture plain;
		if (!q1::openVideoCaptureW(cap, path) || !q1::openVideoCaptureW(plain, path)) { check(false, "open contradicted file"); return; }
		cap.from = clock.from;
		cap.shift = clock.shift;
		q1::VideoTimeline timeline;
		timeline.open(path, reported);
		check(timeline.indexed(), "index is offered before its first use");
		cv::Mat frame, usual;
		long count = timeline.count();
		const bool read = timeline.read(cap, frame, index) && !frame.empty();
		check(!timeline.indexed(), "a contradicted index is given up", long(clock.from), index);
		check(timeline.startUnknown() == !clock.from, "frame 0 is in doubt only if the check of the start failed", long(clock.from), index);
		check(timeline.reported() == reported, "the capture's own count is at hand again", timeline.reported(), reported);
		const bool expected = index == n - 1 ? q1::readLastVideoFrame(plain, usual, count) : q1::readVideoFrameAt(plain, usual, index);
		check(read && expected && hashOf(frame) == hashOf(usual), "the read falls back to the one without an index", long(clock.from), index);
	}
	// Cancelling a read says nothing about the index.
	CountingCapture cap;
	if (!q1::openVideoCaptureW(cap, path)) { check(false, "open cancelled file"); return; }
	q1::VideoTimeline timeline;
	timeline.open(path, reported);
	cv::Mat frame;
	check(!timeline.read(cap, frame, n - 5, [] { return true; }) && timeline.indexed(), "a cancelled read keeps the index");
	check(!timeline.read(cap, frame, n) && !timeline.read(cap, frame, -1) && timeline.indexed(), "a position outside the file keeps the index");
	check(timeline.read(cap, frame, n - 5) && hashOf(frame) == ref[n - 5] && !timeline.startUnknown(), "the index still finds the exact frame");
	struct UnavailableCapture : CountingCapture {
		bool failStart = true, failPixels = false;
		bool grab() override { return !failStart && CountingCapture::grab(); }
		bool retrieve(cv::OutputArray out, int stream = 0) override {
			return !failPixels && CountingCapture::retrieve(out, stream);
		}
	} unavailable;
	if (!q1::openVideoCaptureW(unavailable, path)) { check(false, "open temporarily unavailable file"); return; }
	timeline.open(path, reported);
	check(!timeline.read(unavailable, frame, 1) && timeline.indexed(), "a failed initial grab leaves the index unconfirmed");
	unavailable.failStart = false;
	unavailable.failPixels = true;
	check(!timeline.read(unavailable, frame, 1) && timeline.indexed(), "a failed retrieve at the right timestamp keeps the index");
	unavailable.failPixels = false;
	check(timeline.read(unavailable, frame, 1) && hashOf(frame) == ref[1], "a later read recovers the same frame");
}

// A decoder that loses the frames of a stretch of time.
struct LosingCapture : CountingCapture {
	double from = 0, to = 0;
	bool grab() override
	{
		bool ok = CountingCapture::grab();
		while (ok && get(cv::CAP_PROP_POS_MSEC) >= from && get(cv::CAP_PROP_POS_MSEC) < to) ok = CountingCapture::grab();
		return ok;
	}
};

// The second edit of this file starts at frame 30, after about one second. If the decoder loses frames where two
// edits meet, the timestamps of the later frames still look right although their ordinals are not.
void lostBetweenEdits(const std::wstring& path, long reported, const std::vector<uint64_t>& ref)
{
	struct InterruptedCapture : CountingCapture {
		bool interrupt = true;
		bool grab() override
		{
			if (interrupt && grabs > 0 && std::abs(get(cv::CAP_PROP_POS_MSEC) - 2900.0 / 3) < 0.0001) {
				interrupt = false;
				return false;
			}
			return CountingCapture::grab();
		}
	} interrupted;
	if (!q1::openVideoCaptureW(interrupted, path)) { check(false, "open interrupted edit list"); return; }
	q1::VideoTimeline retry;
	retry.open(path, reported);
	cv::Mat result;
	check(!retry.read(interrupted, result, 55) && !interrupted.interrupt && retry.indexed(),
		"a failed grab at the edit boundary does not refute the index");
	check(retry.read(interrupted, result, 55) && hashOf(result) == ref[55] && retry.indexed(),
		"the next read retries the interrupted edit boundary");
	LosingCapture cap;
	CountingCapture sound;
	if (!q1::openVideoCaptureW(cap, path) || !q1::openVideoCaptureW(sound, path)) { check(false, "open file with two edits"); return; }
	cap.from = 1000;
	cap.to = 1200;
	cv::Mat frame;
	{
		q1::VideoTimeline timeline;
		timeline.open(path, reported);
		check(timeline.read(cap, frame, 29) && hashOf(frame) == ref[29] && timeline.indexed(), "the first edit is not affected");
		timeline.read(cap, frame, 55);
		check(!timeline.indexed(), "frames lost between two edits are noticed");
	}
	q1::VideoTimeline timeline;
	timeline.open(path, reported);
	check(timeline.read(sound, frame, 55) && hashOf(frame) == ref[55] && timeline.indexed(), "a sound joint keeps the index");
	const long before = sound.sets;
	check(timeline.read(sound, frame, 57) && hashOf(frame) == ref[57] && sound.sets == before + 1, "a joint is checked once only", sound.sets, before);
}

// Opens changed copies of a fixture.
struct PatchedFile {
	std::vector<char> good;
	std::filesystem::path copy;
	explicit PatchedFile(const std::wstring& path)
		: copy(std::filesystem::temp_directory_path() / ("q1view-seek-" + std::to_string(Clock::now().time_since_epoch().count()) + ".mp4"))
	{
		std::ifstream in(std::filesystem::path(path), std::ios::binary);
		good.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	}
	~PatchedFile()
	{
		std::error_code ignored;
		std::filesystem::remove(copy, ignored);
	}
	// Position of the type field of the nth box of that type, or 0.
	size_t find(const char* type, int nth = 0) const
	{
		auto at = std::search(good.begin(), good.end(), type, type + 4);
		while (nth-- && at != good.end()) at = std::search(at + 4, good.end(), type, type + 4);
		return at == good.end() ? 0 : size_t(at - good.begin());
	}
	bool open(const std::vector<char>& bytes, q1::VideoTimeline& timeline, long count) const
	{
		{
			std::ofstream out(copy, std::ios::binary | std::ios::trunc);
			out.write(bytes.data(), std::streamsize(bytes.size()));
			if (!out) return false;
		}
		timeline.open(copy.wstring(), count);
		return true;
	}
};

void audioEditBoundaries()
{
	const PatchedFile file(L"Tests/fixtures/audio-seek-chirp-cut.mp4");
	const auto edit = file.find("elst", 1), second = file.find("moof", 1), audio = file.find("tfdt", 3);
	if (!edit || !second || !audio || audio + 16 > file.good.size() || edit + 20 > second) {
		check(false, "audio: locate edit and second fragment"); return;
	}
	auto bytes = file.good;
	q1::VideoTimeline timeline;
	// Move every audio fragment forward by 100 ms without changing its PCM.
	for (int n = 1; const auto at = file.find("tfdt", n); n += 2) {
		if (at + 16 > bytes.size()) { check(false, "audio: tfdt range"); return; }
		unsigned ticks = 0;
		for (size_t i = 12; i < 16; ++i) ticks = ticks * 256 + static_cast<unsigned char>(bytes[at + i]);
		ticks += 4800;
		for (size_t i = 16; i > 12; --i) { bytes[at + i - 1] = char(ticks); ticks >>= 8; }
	}
	if (file.open(bytes, timeline, 150)) audioSeekFixture(file.copy.c_str(), AudioFixture::OffsetCut);
	else check(false, "audio: write offset fixture");
	bytes = file.good;
	bytes[edit + 18] = char(0xd1);
	if (file.open(bytes, timeline, 150)) audioSeekFixture(file.copy.c_str(), AudioFixture::MultiCut);
	else check(false, "audio: write multi-fragment fixture");
	bytes = file.good;
	// First fragment: 48 * 1024 samples. End the edit 320 samples before
	// its end and move the second audio fragment forward by 300 samples.
	bytes[edit + 18] = char(0xbe); bytes[edit + 19] = char(0xc0);
	bytes[audio + 14] = char(0xc1); bytes[audio + 15] = 0x2c;
	if (file.open(bytes, timeline, 150)) audioSeekFixture(file.copy.c_str(), AudioFixture::Gap);
	else check(false, "audio: write gap fixture");
	bytes.resize(second - 4);
	bytes[edit + 18] = char(0xc0); bytes[edit + 19] = 0;
	if (file.open(bytes, timeline, 150)) audioSeekFixture(file.copy.c_str(), AudioFixture::End);
	else check(false, "audio: write EOF fixture");
}

void damagedSample(const std::wstring& path, long reported, const std::vector<uint64_t>& ref, bool consecutive)
{
	const PatchedFile file(path);
	auto bytes = file.good;
	// The eighth fragment's trun lists duration, size and composition offset per sample.
	// Corrupt only its second sample (presentation frame 57), not the timing table.
	const size_t run = file.find("trun", 7), data = file.find("mdat", 7);
	auto sizeAt = [&](size_t pos) {
		const auto* p = reinterpret_cast<const unsigned char*>(bytes.data() + pos);
		return size_t(p[0]) << 24 | size_t(p[1]) << 16 | size_t(p[2]) << 8 | p[3];
	};
	if (!run || !data || run + 36 > bytes.size() || data + 4 > bytes.size() ||
		sizeAt(run + 4) != 0xb01 || sizeAt(run + 20) != 93 || sizeAt(run + 32) != 209 ||
		data + 4 + 93 + 209 > bytes.size()) {
		check(false, "locate the damaged sample in the fragment"); return;
	}
	const size_t start = data + 4 + 93;
	if (!consecutive) std::fill_n(bytes.begin() + start, 209, char(0xff));
	q1::VideoTimeline timeline;
	LosingCapture cap;
	if (!file.open(bytes, timeline, reported) || !timeline.indexed() || !q1::openVideoCaptureW(cap, file.copy.wstring())) {
		check(false, "open the damaged fragment"); return;
	}
	// Two corrupt packets can stop OpenCV entirely. Model a decoder that
	// continues with the next intact picture after four missing samples.
	if (consecutive) {
		cap.from = timeline.seconds(57) * 1000 - 0.001;
		cap.to = timeline.seconds(60) * 1000 + 0.001;
	}
	q1::VideoSeekWorker worker;
	Notes notes;
	long delivered = -1;
	auto read = [&](long index, long next, int direction = 0) {
		cv::Mat frame;
		const long before = notes.count();
		if (!worker.request(cap, timeline, index, timeline.count(), next, direction || next >= 0, notes.fn(), direction)) return frame;
		notes.waitFor(before + 1, 60s);
		check(worker.take(frame, &delivered), "take the damaged-file seek result");
		return frame;
	};
	auto prefix = [&] {
		long correct = 0;
		for (long i = 0; i < 29; ++i) {
			const auto frame = read(i, -1);
			if (!frame.empty() && hashOf(frame) == ref[i]) ++correct;
		}
		return correct;
	};
	check(prefix() == 29, "the intact prefix is exact before the damaged sample");
	check(!read(56, -1).empty(), "reach the frame before the damaged sample");
	check(read(57, 57).empty(), "a short step never shows frame 58 as missing frame 57");
	check(read(57, -1).empty(), "an absolute seek to the missing frame fails locally");
	check(timeline.indexed() && timeline.count() == long(ref.size()), "damaged samples preserve the index and count");
	const long after = consecutive ? 61 : 58;
	const auto next = read(57, -1, 1);
	check(!next.empty() && delivered == after && timeline.isAt(cap, after), "a repeated right arrow crosses the gap", delivered, after);
	const auto previous = read(after - 1, after + 1, -1);
	check(!previous.empty() && delivered == 56 && hashOf(previous) == ref[56], "a left arrow crosses the gap in reverse", delivered);
	const auto forward = read(57, 57, 1);
	check(!forward.empty() && delivered == after && hashOf(forward) == hashOf(next), "a single right arrow crosses the gap from a short walk");
	if (consecutive) check(hashOf(forward) == ref[after], "the frame after four lost samples matches the intact video");
	const long correct = prefix();
	check(correct == 29, "the intact prefix remains exact after the damaged sample", correct);
	check(read(57, -1).empty() && timeline.indexed(), "an absolute seek never substitutes a neighbour");
}

// Cut and corrupted copies must neither crash nor hang the box parser.
void damagedFile(const std::wstring& path, long count)
{
	const PatchedFile file(path);
	const auto& good = file.good;
	q1::VideoTimeline timeline;
	check(good.size() > 1000 && file.open(good, timeline, count) && timeline.indexed(), "an intact copy is indexed");
	const long all = timeline.count();
	long complete = 0, unwritten = 0, tooMany = 0;
	for (size_t size = 16; size + 8 < good.size(); size += good.size() / 20) {
		if (!file.open({good.begin(), good.begin() + size}, timeline, count)) ++unwritten;
		if (timeline.indexed() && timeline.count() >= all) ++complete;
	}
	check(!complete, "a cut file never claims all its frames", complete);
	std::vector<size_t> metadata;
	for (const char* type : {"moov", "moof"})
		for (int nth = 0; const size_t at = file.find(type, nth); ++nth) {
			const auto* p = reinterpret_cast<const unsigned char*>(good.data()) + at - 4;
			const size_t size = size_t(p[0]) << 24 | size_t(p[1]) << 16 | size_t(p[2]) << 8 | p[3];
			for (size_t i = 0; i < size && at - 4 + i < good.size(); ++i) metadata.push_back(at - 4 + i);
		}
	std::mt19937 rng(158);
	for (int round = 0; round < 60; ++round) {
		auto bytes = good;
		for (unsigned changes = 1 + rng() % 3; changes; --changes)
			bytes[metadata[rng() % metadata.size()]] = char(rng() % 3 ? rng() : 0xff);
		if (!file.open(bytes, timeline, count)) ++unwritten;
		if (timeline.count() > 4000000) ++tooMany;
	}
	check(!tooMany && !unwritten, "corrupted metadata stays within the frame limit", tooMany, unwritten);
}

// FFmpeg plays these shapes in a way that the index does not follow, or not at all: they must stay unindexed.
void refusedFiles()
{
	const struct { const wchar_t* name; const char* type; int nth; size_t at; std::vector<unsigned char> bytes; const char* what; } cases[] = {
		{L"frag-cfr.mp4", "tfdt", 2, 8, {0, 0, 0, 0, 0, 0, 0, 100}, "a fragment that overlaps earlier ones"},
		{L"frag-vfr-short.mp4", "moof", 1, 0, {'f', 'r', 'e', 'e'}, "a fragment that is missing in the middle of a GOP"},
		{L"frag-vfr-short.mp4", "trun", 1, 52, {0, 0, 0, 0, 0, 0, 0, 69, 0, 0, 0x0f, 0xa0, 0, 0, 0x13, 0x88}, "two samples with the same decode time"},
		{L"frag-cfr.mp4", "tfdt", 1, 0, {'f', 'r', 'e', 'e'}, "a fragment without a decode time"},
		{L"frag-cfr.mp4", "trex", 0, 12, {0, 0, 0, 2}, "a second sample description"},
		{L"frag-vfr-audio.mp4", "tfhd", 1, 8, {0, 0, 0, 9}, "a fragment of a track that is not listed"},
		{L"frag-cfr.mp4", "trun", 0, 5, {0, 0, 0, 0x7f, 0x7f, 0x7f, 0x7f}, "a run of two billion samples without fields"},
		{L"edit-two.mp4", "elst", 0, 20, {0, 2}, "an edit played at double speed"},
		{L"edit-two.mp4", "elst", 0, 28, {0xff, 0xff, 0xff, 0xff}, "an empty edit after the first normal one"},
		{L"edit-two.mp4", "elst", 0, 12, {0, 0, 0x03, 0xde, 0, 0, 0x3c, 0}, "an edit whose last frames come after the first ones of the next"},
	};
	for (const auto& c : cases) {
		const PatchedFile file(std::wstring(L"Tests/fixtures/") + c.name);
		auto bytes = file.good;
		const size_t at = file.find(c.type, c.nth) + c.at;
		if (at == c.at || at + c.bytes.size() > bytes.size()) { check(false, c.what); continue; }
		std::copy(c.bytes.begin(), c.bytes.end(), bytes.begin() + at);
		q1::VideoTimeline timeline;
		check(file.open(file.good, timeline, 90) && timeline.indexed(), "the unchanged file is indexed");
		check(file.open(bytes, timeline, 90) && !timeline.indexed(), c.what);
	}
}

// With a segment index in front, FFmpeg reads the later fragments on demand. In two layouts it then shows wrong frames
// with the right timestamps: such a file must stay unindexed. The same fragments without the segment index are fine.
void segmentIndexes()
{
	const PatchedFile file(L"Tests/fixtures/frag-vfr-sidx.mp4"); // 4 fragments, each with a reference of its own
	const auto& good = file.good;
	const size_t index = file.find("sidx"), count = index + 32, references = count + 4, first = file.find("trun", 0), third = file.find("trun", 2);
	if (!index || !first || !third) { check(false, "find the segment index and the fragments"); return; }
	auto get = [](const std::vector<char>& bytes, size_t at) {
		uint32_t value = 0;
		for (size_t i = 0; i < 4; ++i) value = value << 8 | uint8_t(bytes[at + i]);
		return value;
	};
	auto put = [](std::vector<char>& bytes, size_t at, uint32_t value) {
		for (size_t i = 0; i < 4; ++i) bytes[at + i] = char(value >> (24 - 8 * i));
	};
	check(get(good, count) == 4, "the fixture's segment index has four references", long(get(good, count)));
	auto grouped = good, sinking = good, low = good;
	// The first of three references covers two fragments: add up size and duration, then move the others up.
	put(grouped, count, 3);
	for (const size_t field : {0, 4}) put(grouped, references + field, get(good, references + field) + get(good, references + 12 + field));
	std::copy(good.begin() + references + 24, good.begin() + references + 48, grouped.begin() + references + 12);
	// A sample of the third fragment is shown before it is decoded. In `low` one of the first fragment is, too.
	const size_t offset = 20 + 5 * 12 + 8; // in a run whose samples have a duration, a size and a composition offset
	put(sinking, third + offset, uint32_t(-500));
	put(low, third + offset, uint32_t(-500));
	put(low, first + offset, uint32_t(-500));
	const struct { const std::vector<char>& bytes; bool indexed; const char* what; } cases[] = {
		{grouped, false, "a reference that covers two fragments leaves the file unindexed"},
		{sinking, false, "a composition offset below those of the first fragment leaves the file unindexed"},
		{low, true, "a composition offset that the first fragment has already does not matter"},
	};
	for (const auto& c : cases) {
		q1::VideoTimeline timeline;
		check(file.open(c.bytes, timeline, 90) && timeline.indexed() == c.indexed, c.what);
		auto plain = c.bytes;
		std::copy_n("free", 4, plain.begin() + index);
		check(file.open(plain, timeline, 90) && timeline.count() == 90, "without the segment index the same fragments are indexed", timeline.count());
	}
}

void realFile(const std::wstring& path, long expected, bool supplementary = false)
{
	const std::wstring name = path.substr(path.find_last_of(L"\\/") + 1);
	printf("Testing %ls\n", name.c_str());
	std::vector<uint64_t> ref;
	std::vector<double> times;
	{
		cv::VideoCapture seq;
		if (!q1::openVideoCaptureW(seq, path)) { check(false, "open video"); return; }
		cv::Mat f;
		while (seq.read(f) && !f.empty()) {
			ref.push_back(hashOf(f));
			times.push_back(seq.get(cv::CAP_PROP_POS_MSEC));
		}
	}
	const long n = long(ref.size());
	CountingCapture cap;
	check(n == expected, "sequential frame count", n, expected);
	if (n != expected || !q1::openVideoCaptureW(cap, path)) { check(false, "decode video"); return; }
	q1::VideoTimeline timeline;
	// The applications pass on what the capture reports, which is only an estimate for these files.
	const long reported = supplementary ? long(cap.get(cv::CAP_PROP_FRAME_COUNT)) : n;
	timeline.open(path, reported);
	check(timeline.indexed(), "fixture timeline indexed");
	if (supplementary) {
		check(timeline.count() == n, "supplementary index lists exactly the frames that are decoded", timeline.count(), n);
		if (!timeline.indexed() || timeline.count() != n) return;
		cv::Mat first, last;
		check(timeline.read(cap, first, 1) && hashOf(first) == ref[1], "supplementary index finds the second frame");
		contradictedIndex(path, reported, ref, cap.get(cv::CAP_PROP_POS_MSEC));
		check(timeline.read(cap, last, n - 1) && hashOf(last) == ref[n - 1], "supplementary index finds the last frame");
	}
	seekStartMatchesRead(timeline, times, cap.get(cv::CAP_PROP_FPS));
	if (name == L"cfr-gop.mp4") cancelCfrWalk(path, timeline, ref);
	if (name == L"mkv-vfr.mkv") {
		// Interrupt a walk after the decoder has advanced, then seek again
		// on the same capture. A cancelled walk must not refute the index.
		const long before = cap.grabs;
		cv::Mat frame;
		check(!timeline.read(cap, frame, 29, [&] { return cap.grabs >= before + 5; }) &&
			cap.grabs == before + 5 && timeline.indexed(), "MKV: cancel during the walk without losing the index");
		check(timeline.read(cap, frame, 29) && hashOf(frame) == ref[29] &&
			cap.grab() && cap.retrieve(frame) && hashOf(frame) == ref[30],
			"MKV: restart after cancellation and cross the rate change");
		ShiftedCapture shifted;
		cv::VideoCapture plain;
		if (!q1::openVideoCaptureW(shifted, path) || !q1::openVideoCaptureW(plain, path)) {
			check(false, "MKV: open fallback captures"); return;
		}
		q1::VideoTimeline rejected;
		rejected.open(path, reported);
		check(rejected.read(shifted, frame, 1) && hashOf(frame) == ref[1], "MKV: confirm the original clock");
		shifted.from = 3000;
		shifted.shift = 0.25;
		cv::Mat usual;
		check(rejected.read(shifted, frame, 80) && !rejected.indexed() && !rejected.startUnknown() &&
			q1::readVideoFrameAt(plain, usual, 80) && hashOf(frame) == hashOf(usual),
			"MKV: reject a changed clock and fall back to the ordinary seek");
		check(rejected.read(shifted, frame, 84) && !rejected.indexed() &&
			q1::readVideoFrameAt(plain, usual, 84) && hashOf(frame) == hashOf(usual),
			"MKV: later seeks keep using the unindexed path");
	}
	if (name == L"cfr-23976-gop48.mp4") cfrHintRounding(path, timeline, ref);
	if (name == L"cfr-open-gop48.mp4") openGopLead(path, timeline, ref);
	if (name == L"cfr-open-gop-sync.mp4") {
		for (long index : {76, 77, 78, 79, 120, 137, 138, 139}) {
			HintCapture probe;
			if (!q1::openVideoCaptureW(probe, path)) { check(false, "open marked HEVC"); return; }
			const long hint = index == 120 ? 78 : (std::min)(index, index < 120 ? 78L : 138L);
			cv::Mat frame;
			check(timeline.read(probe, frame, index) && hashOf(frame) == ref[index] &&
				probe.sets == 1 && probe.hint == hint && probe.grabs == index - hint + 1,
				"marked HEVC: exact frame and one bounded walk", index, long(probe.hint));
		}
	}
	if (name == L"frag-cfr.mp4") openGopLead(path, timeline, ref, 48, 24, 2);
	if (name == L"edit-two.mp4") lostBetweenEdits(path, reported, ref);
	if (name == L"frag-vfr-short.mp4") {
		damagedSample(path, reported, ref, false);
		damagedSample(path, reported, ref, true);
	}
	Notes notes;
	long wrong = 0, wrongNext = 0, stepSeeks = 0, steps = 0, seeks = 0, empty = 0;
	long backlogs = 0, walked = 0, wrongBacklog = 0, wrongPlan = 0;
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
		// A backlog of steps: the frame it ends on and the one after it, whether the worker walks or seeks.
		for (const long distance : {64L, 90L, 200L}) for (long next = 1; next + distance + 1 < n; next += n / 4 + 7) {
			const long index = next + distance, seekStart = timeline.seekStart(cap, index);
			cv::Mat before, last, following;
			if (!run(next - 1, -1, false, before)) { ++empty; continue; }
			const long sets = cap.sets;
			if (!run(index, next, true, last) || last.empty()) { ++empty; continue; }
			const bool walk = cap.sets == sets;
			if (walk != (seekStart >= 0 && seekStart <= next)) ++wrongPlan;
			if (!run(index + 1, index + 1, true, following) || following.empty()) { ++empty; continue; }
			if (hashOf(last) != ref[index] || hashOf(following) != ref[index + 1]) ++wrongBacklog;
			++backlogs;
			walked += walk;
		}
	}
	const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
	printf("%-22ls frames=%ld indexed=%d seeks=%ld wrong=%ld | next-frame steps=%ld wrong=%ld seeks_during_steps=%ld | empty=%ld | %lld ms\n",
		name.c_str(), n, int(timeline.indexed()), seeks, wrong, steps, wrongNext, stepSeeks, empty, ms);
	printf("%-22ls backlogs of 64 or more steps=%ld walked=%ld wrong=%ld wrong_plan=%ld\n", name.c_str(), backlogs, walked, wrongBacklog, wrongPlan);
	check(wrong == 0, "real file: absolute seeks show the exact frame", wrong);
	check(wrongNext == 0, "real file: the following step shows the exact next frame", wrongNext);
	check(empty == 0, "real file: no empty results", empty);
	if (timeline.indexed()) check(stepSeeks == 0, "real file: stepping after a seek never seeks again", stepSeeks);
	check(wrongBacklog == 0, "real file: a backlog of steps ends on the exact frame and continues from it", wrongBacklog);
	check(wrongPlan == 0, "real file: a backlog is walked exactly when a seek would start at or before the capture", wrongPlan);
}

void supplementaryFiles()
{
	q1::VideoTimeline ambiguous;
	ambiguous.open(L"Tests/fixtures/unindexed-vfr.mkv", 90);
	check(!ambiguous.indexed(), "MKV: repeated presentation times cannot verify frame ordinals");
	const PatchedFile file(L"Tests/fixtures/mkv-vfr.mkv");
	const auto first = file.find("\xa3\x48\xf4\x81");
	if (!first || first + 6 >= file.good.size()) { check(false, "MKV: locate first block"); return; }
	for (const auto& change : {std::pair<size_t, char>{1, 0}, {2, 0}, {3, char(0x82)}, {5, 1}, {6, char(0x82)}, {6, 0}}) {
		auto bytes = file.good;
		bytes[first + change.first] = change.second;
		check(file.open(bytes, ambiguous, 120) && !ambiguous.indexed(),
			"MKV: reject invalid size, track, start time, lacing or missing key", long(change.first));
	}
	auto truncated = file.good;
	truncated.pop_back();
	check(file.open(truncated, ambiguous, 120) && !ambiguous.indexed(), "MKV: reject a truncated segment");
	realFile(L"Tests/fixtures/mkv-vfr.mkv", 120, true);
	q1::VideoTimeline mkv;
	mkv.open(L"Tests/fixtures/mkv-vfr.mkv", 180);
	sameTime(mkv.seconds(30), 3, "MKV: the first 30 frames span three seconds");
	sameTime(mkv.seconds(120), 6.000333333, "MKV: include the last frame's default duration");
	const struct { const wchar_t* name; long frames; } fixtures[] = {
		{L"frag-cfr.mp4", 90}, {L"frag-vfr-audio.mp4", 90}, {L"frag-vfr-short.mp4", 90}, {L"frag-vfr-sidx.mp4", 90},
		{L"frag-vfr-gap.mp4", 66},
		{L"edit-delay-vfr.mp4", 90}, {L"edit-trim-vfr.mp4", 70}, {L"edit-two.mp4", 60},
		{L"edit-delay-aac.mp4", 60},
		// Composition offsets below zero in a version-0 table together with a trimmed start.
		{L"edit-trim-negative-offsets.mp4", 54}
	};
	for (const auto& fixture : fixtures)
		realFile(std::wstring(L"Tests/fixtures/") + fixture.name, fixture.frames, true);
	refusedFiles();
	segmentIndexes();
	damagedFile(L"Tests/fixtures/frag-vfr-short.mp4", 90);
	damagedFile(L"Tests/fixtures/edit-two.mp4", 90);
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	if (argc == 2 && std::wstring(argv[1]) == L"--audio-only") { audioSeekSlices(); audioSeekIntegration(); return failed ? 1 : 0; }
	const auto start = Clock::now();
	auto elapsed = [&] { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count(); };
	absolute();
	lastAbsoluteWins();
	notificationReplaced();
	notificationOutsideLock();
	relativeCoalescing();
	walkLimits();
	headerTimes();
	audioSeekSlices();
	evenSchedule();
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
	indexPlans();
	if (argc == 1) {
		audioSeekIntegration();
		// Run from the repository root. Never silently skip missing fixtures.
		longBacklog();
		absoluteDuringBacklog();
		damagedBacklog();
		seekStarts();
		for (unsigned seed = 1; seed <= 50; ++seed) fuzz(seed, 400, true);
		fixtureTimes();
		timelineSchedule();
		const struct { const wchar_t* name; long frames; } fixtures[] = {
			{L"audio-first-vfr.mp4", 20}, {L"cfr-gop.mp4", 150}, {L"cfr-23976-gop48.mp4", 264},
			{L"cfr-open-gop48.mp4", 144},
			{L"cfr-open-gop-sync.mp4", 180},
			// Composition offsets below zero in a version-0 table, as QuickTime writes them.
			{L"cfr-negative-offsets.mp4", 120},
			{L"seek-vfr.mp4", 90}, {L"seek-vfr-reverse.mp4", 90},
			{L"vfr-gte.mp4", 390}, {L"vfr-lt.mp4", 390},
			{L"vfr-idle-middle.mp4", 7320}, {L"vfr-single-gop.mp4", 1220}
		};
		for (const auto& fixture : fixtures)
			realFile(std::wstring(L"Tests/fixtures/") + fixture.name, fixture.frames);
		supplementaryFiles();
	} else if (argc != 2 || std::wstring(argv[1]) != L"--fake-only") {
		printf("Usage: VideoSeekWorkerTests.exe [--fake-only]\n");
		return 1;
	}
	printf("Total: %lld ms\n", elapsed());
	printf("%s: %d passed, %d failed\n", failed ? "FAILED" : "ALL PASSED", passed, failed);
	return failed ? 1 : 0;
}

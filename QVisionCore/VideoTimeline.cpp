#include "QCvUtil.h"
#include "Mp4Boxes.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace q1 {
namespace {
using namespace mp4;

bool findBox(FileReader& file, Box parent, const char* type, Box& result)
{
	for (auto p = parent.payload; p < parent.End();) {
		Box child;
		if (!ReadBox(file, p, parent.End(), child)) return false;
		if (child.type == FourCC(type[0], type[1], type[2], type[3])) {
			result = child;
			return true;
		}
		p = child.End();
	}
	return false;
}

bool payload(FileReader& file, Box box, unsigned char* buf, size_t n)
{
	return n <= box.End() - box.payload && file.Read(box.payload, buf, n);
}

// Expand run lengths only after validating them against the decoder count.
bool expand(FileReader& file, Box box, std::vector<int64_t>& pts, bool composition)
{
	unsigned char header[8];
	if (!payload(file, box, header, 8) || header[0] > (composition ? 1 : 0)) return false;
	const auto runs = ReadBe32(header + 4);
	if (!runs || runs > pts.size() || runs * 8ULL + 8 > box.End() - box.payload) return false;
	std::vector<unsigned char> entries(size_t(runs) * 8);
	if (!file.Read(box.payload + 8, entries.data(), entries.size())) return false;
	size_t i = 0;
	int64_t dts = 0;
	for (size_t pos = 0; pos < entries.size(); pos += 8) {
		auto n = ReadBe32(entries.data() + pos);
		if (!n || n > pts.size() - i) return false;
		// Like FFmpeg, take composition offsets as signed in version 0 too: QuickTime files use them so.
		// A decode step that is negative as a signed number is a correction FFmpeg applies in its own way.
		const int64_t value = static_cast<int32_t>(ReadBe32(entries.data() + pos + 4));
		if (!composition && value < 0) return false;
		while (n--) {
			if (composition) pts[i++] += value;
			else {
				pts[i++] = dts;
				dts += value;
			}
		}
	}
	return i == pts.size();
}

// stss numbers are one-based decode positions, not presentation ordinals.
// Returns each sync sample's presentation tick with its zero-based decode position.
std::vector<std::pair<int64_t, long>> syncTimes(FileReader& file, Box table, const std::vector<int64_t>& pts)
{
	Box box;
	unsigned char header[8];
	if (!findBox(file, table, "stss", box) || !payload(file, box, header, 8) ||
		ReadBe32(header) != 0) return {};
	const auto count = ReadBe32(header + 4);
	if (!count || count > pts.size() || 8 + 4ULL * count != box.End() - box.payload) return {};
	std::vector<unsigned char> entries(size_t(count) * 4);
	if (!file.Read(box.payload + 8, entries.data(), entries.size())) return {};
	std::vector<std::pair<int64_t, long>> times;
	times.reserve(count);
	uint32_t previous = 0;
	for (size_t pos = 0; pos < entries.size(); pos += 4) {
		const auto sample = ReadBe32(entries.data() + pos);
		if (sample <= previous || sample > pts.size()) return {};
		times.emplace_back(pts[sample - 1], long(sample - 1));
		previous = sample;
	}
	std::sort(times.begin(), times.end());
	return times;
}

// FFmpeg does not land on an HEVC sync sample that a 'sync' sample group marks as an
// open-GOP key sample (Apple writes these) for a request before that sample's time or,
// with B-frames, just after it. A table that cannot be walked to its end counts as marked, and so does a
// group description that ends before its grouping type: only a file known to have no such group uses the range.
bool hasSyncGroup(FileReader& file, Box table)
{
	for (auto p = table.payload; p < table.End();) {
		Box child;
		unsigned char header[8];
		if (!ReadBox(file, p, table.End(), child)) return true;
		if (child.type == FourCC('s','g','p','d') && (!payload(file, child, header, 8) ||
			ReadBe32(header + 4) == FourCC('s','y','n','c'))) return true;
		p = child.End();
	}
	return false;
}

// OpenCV 4.14 FFmpeg seek subtracts 16 frames before av_seek_frame.
constexpr int seekPreroll = 16;
// Two times in ms that are no further apart than this belong to the same frame.
constexpr double timeTolerance = 0.0001;
// Duration of the last sample in decode order, in ticks: how long the last displayed frame stays unless the edit
// list says otherwise. With B-frames the stts entry of that frame itself is only the distance to the next decode.
double lastDuration(FileReader& file, Box stts)
{
	unsigned char data[4];
	if (!file.Read(stts.payload + 4, data, 4) ||
		!file.Read(stts.payload + 8ULL * ReadBe32(data) + 4, data, 4)) return 0;
	return ReadBe32(data);
}

// Ticks per second in a movie or media header, 0 if it cannot be read.
double timescale(FileReader& file, Box parent, const char* type)
{
	Box header;
	unsigned char data[24];
	return findBox(file, parent, type, header) && payload(file, header, data, 24) && data[0] <= 1 ?
		ReadBe32(data + (data[0] ? 20 : 12)) : 0;
}

// Where the movie timeline starts inside a track, in seconds after the track's first sample: the part its
// edit list skips (encoder priming) less the empty edit that delays it. Without an edit list, at the first sample.
double movieStart(FileReader& file, Box root, Box track)
{
	Box movie, media, box;
	unsigned char data[24];
	if (!findBox(file, root, "moov", movie) || !findBox(file, track, "mdia", media)) return 0;
	const double movieScale = timescale(file, movie, "mvhd"), scale = timescale(file, media, "mdhd");
	if (!movieScale || !scale || !findBox(file, track, "edts", box) || !findBox(file, box, "elst", box) ||
		!payload(file, box, data, 8) || data[0] > 1) return 0;
	const bool wide = data[0] != 0;
	const unsigned size = wide ? 20 : 12;
	const auto edits = ReadBe32(data + 4);
	double delay = 0;
	for (uint32_t i = 0; i < edits && (i + 1ULL) * size + 8 <= box.End() - box.payload; ++i) {
		if (!file.Read(box.payload + 8 + uint64_t(i) * size, data, size)) break;
		const int64_t start = wide ? int64_t(ReadBe64(data + 8)) : int32_t(ReadBe32(data + 4));
		if (start >= 0) return start / scale - delay;
		delay += (wide ? ReadBe64(data) : ReadBe32(data)) / movieScale;
	}
	return -delay;
}
}

void VideoTimeline::open(const std::wstring& path, long count)
{
	milliseconds.clear();
	syncOrdinals.clear();
	syncLeads.clear();
	frameTicks = 0;
	constantRate = false;
	lastMilliseconds = audioShift = 0;
	if (count <= 1 || count > 4000000) return;
	FileReader file(path);
	Box root, movie, track, media, handler, table, timing, offset, edit, audio;
	root.size = file.Size();
	if (!findBox(file, root, "moov", movie) || findBox(file, movie, "mvex", edit)) return;
	const double movieScale = timescale(file, movie, "mvhd");
	unsigned char data[32];
	bool found = false;
	while (findBox(file, movie, "trak", track)) {
		movie.payload = track.End();
		Box candidate;
		if (!findBox(file, track, "mdia", candidate) || !findBox(file, candidate, "hdlr", handler) ||
			!payload(file, handler, data, 12)) return;
		if (ReadBe32(data + 8) == FourCC('s','o','u','n') && !audio.size) audio = track;
		if (ReadBe32(data + 8) != FourCC('v','i','d','e')) continue;
		if (found) return;
		found = true;
		media = candidate;
		// OpenCV reports timestamps relative to stream start. A single
		// normal-rate edit must not trim any of the indexed samples.
		if (findBox(file, track, "edts", edit)) {
			if (!findBox(file, edit, "elst", edit) || !payload(file, edit, data, 20) ||
				data[0] > 1 || ReadBe32(data + 4) != 1) return;
			if (data[0] && !payload(file, edit, data, 28)) return;
			if (ReadBe32(data + (data[0] ? 24 : 16)) != 65536) return;
			offset = edit;
		}
	}
	if (!found || !findBox(file, media, "mdhd", timing) || !payload(file, timing, data, 24) ||
		data[0] > 1) return;
	const double scale = ReadBe32(data + (data[0] ? 20 : 12));
	if (!scale || !findBox(file, media, "minf", table) || !findBox(file, table, "stbl", table) ||
		!findBox(file, table, "stts", timing)) return;
	std::vector<int64_t> pts(count);
	if (!expand(file, timing, pts, false)) return;
	const double lastStep = lastDuration(file, timing), decodeLength = (pts.back() + lastStep) * 1000.0 / scale;
	// Leading frames are counted in samples, which only equals decode time at an even decode rate.
	const int64_t decodeStep = pts[1] - pts[0];
	bool evenDecode = true;
	for (long i = 2; evenDecode && i < count; ++i)
		evenDecode = pts[i] - pts[i-1] == decodeStep;
	if (findBox(file, table, "ctts", edit) && !expand(file, edit, pts, true)) return;
	const auto sync = syncTimes(file, table, pts);
	if (!std::is_sorted(pts.begin(), pts.end())) std::sort(pts.begin(), pts.end());
	if (std::adjacent_find(pts.begin(), pts.end()) != pts.end()) return;
	double editLength = 0;
	if (offset.size) {
		if (!payload(file, offset, data, 16)) return;
		if (data[0] && !payload(file, offset, data, 24)) return;
		const auto start = data[0] ? ReadBe64(data + 16) : ReadBe32(data + 12);
		if (pts.front() < 0 || start != static_cast<uint64_t>(pts.front())) return;
		if (movieScale) editLength = (data[0] ? ReadBe64(data + 8) : ReadBe32(data + 8)) * 1000.0 / movieScale;
	}
	milliseconds.reserve(count);
	for (auto t : pts) milliseconds.push_back((t - pts.front()) * 1000.0 / scale);
	lastMilliseconds = lastStep * 1000.0 / scale;
	// With B-frames the last decode step belongs to a frame that is shown earlier. The edit says when the last
	// displayed frame ends, but only to a tick of the movie timescale, so a step that agrees stays exact. An edit
	// that just adds up the decode steps, as older FFmpeg versions wrote it, knows nothing about that frame.
	const double editStay = editLength - milliseconds.back();
	auto differs = [&](double a, double b) { return std::abs(a - b) * movieScale > 1000; };
	if (editStay > 0 && differs(editStay, lastMilliseconds) && differs(editLength, decodeLength))
		lastMilliseconds = editStay;
	// An edit list starts the movie at the first frame. Without one, both tracks start at media time 0.
	audioShift = (offset.size ? 0 : pts.front() / scale) + (audio.size ? movieStart(file, root, audio) : 0);
	// Compare exact presentation ticks, not rounded milliseconds or DTS runs.
	constantRate = true;
	for (long i = 2; constantRate && i < count; ++i)
		constantRate = pts[i] - pts[i-1] == pts[1] - pts[0];
	frameTicks = double(pts[1] - pts[0]);
	// Keep CFR sync points too: a direct set(index) can decode a whole
	// GOP inside OpenCV without checking the worker's cancellation flag.
	// Leading frames are counted only where a direct seek is known to follow them. A first
	// presentation time below zero, possible without an edit list, makes every request earlier.
	const int64_t step = pts[1] - pts[0];
	const bool useLeads = constantRate && evenDecode && decodeStep == step && pts.front() >= 0 &&
		!hasSyncGroup(file, table);
	size_t k = 0;
	for (long i = 0; i < count && k < sync.size(); ++i) {
		if (pts[i] == sync[k].first) {
			syncOrdinals.push_back(i);
			// Open GOP: frames shown before this sync frame but decoded after it.
			syncLeads.push_back(useLeads ? (std::max)(0L, i - sync[k].second) : 0);
			++k;
		}
	}
	// With no edit list FFmpeg compares decode times with a request that is later by the
	// start delay. In a GOP shorter than the next sync sample's leading frames plus that
	// delay, a seek from the leading-frame range would select that next sample instead.
	const int64_t delay = offset.size ? 0 : (pts.front() + step - 1) / step;
	for (size_t n = 0; n + 1 < syncOrdinals.size(); ++n)
		if (syncOrdinals[n + 1] - syncOrdinals[n] < syncLeads[n + 1] + delay) syncLeads[n] = 0;
}

// The one rule for where a seek to index starts decoding: read() follows it and
// seekStart() reports it. Moves sync, a position in syncOrdinals, back to the next
// sync frame that can serve, or to -1 if none is left. Returns the frame number that
// makes OpenCV start there, or -1 to seek to index itself (directly, or for lack of one).
long VideoTimeline::nextAnchor(long& sync, long index, double fps) const
{
	const double last = double(milliseconds.size() - 1);
	// OpenCV turns a frame number into a seek time with its own frame rate, which also
	// counts the last sample's duration, and rounds that time to a tick. Only an exact
	// time can be aimed at the first frame that selects a sync sample.
	const bool exactRate = std::abs(milliseconds[index] * fps / 1000 - index) * frameTicks < 0.25;
	while (--sync >= 0) {
		const long key = syncOrdinals[sync];
		// Aim just past the sync timestamp so rounding won't select the prior GOP.
		const long distance = index - key;
		// At exactly +16, a direct CFR seek lands on this sync sample
		// after preroll. Skipping it would walk the entire previous GOP.
		// The sample is found by decode time, so one with N leading frames
		// (open GOP) is selected at least N frames earlier. The seek must
		// still start before the target: OpenCV seeks again from further
		// back when the first frame it decodes is already the target.
		const long lead = exactRate ? syncLeads[sync] : 0;
		if (constantRate && key && distance > 0 && distance <= seekPreroll && distance >= seekPreroll - lead) return -1;
		const double keyFrame = constantRate ? double(key) : std::ceil(milliseconds[key] * fps / 1000);
		const double candidate = keyFrame + seekPreroll + 1;
		// set() has already consumed the first 17 samples at this anchor.
		if (key && (distance <= seekPreroll || candidate > last)) continue;
		return key ? static_cast<long>(candidate) : 0;
	}
	return -1;
}

bool VideoTimeline::read(cv::VideoCapture& cap, cv::Mat& frame, long index, const SeekCancelled& cancelled) const
{
	if (!indexed()) return readVideoFrameAt(cap, frame, index, cancelled);
	if (index < 0 || size_t(index) >= milliseconds.size()) return false;
	const double target = milliseconds[index];
	const double fps = cap.get(cv::CAP_PROP_FPS);
	if (!std::isfinite(fps) || fps <= 0) return false;
	// POS_FRAMES is only a hint. Check the timestamp after grab, never
	// the synthetic position returned immediately after set().
	using Clock = std::chrono::steady_clock;
	const auto deadline = Clock::now() + std::chrono::milliseconds(500);
	auto tryHint = [&](long hint, long limit) {
		if (cancelled && cancelled()) return false;
		if (!cap.set(cv::CAP_PROP_POS_FRAMES, hint)) return false;
		double prev = -1;
		for (long step = 0; step < limit; ++step) {
			if (cancelled && cancelled()) return false;
			if (!cap.grab()) return false;
			const double t = cap.get(cv::CAP_PROP_POS_MSEC);
			if (!std::isfinite(t) || t <= prev || t > target + timeTolerance) break;
			if (std::abs(t - target) <= timeTolerance)
				return cap.retrieve(frame) && !frame.empty();
			prev = t;
		}
		return false;
	};
	const double last = double(milliseconds.size() - 1);
	long sync = long(std::upper_bound(syncOrdinals.begin(), syncOrdinals.end(), index) - syncOrdinals.begin());
	long previous = -1;
	for (int attempt = 0; attempt < 2;) {
		const long anchor = nextAnchor(sync, index, fps);
		if (anchor < 0) break;
		if (anchor == previous) continue;
		++attempt;
		// B-frame reordering can land us before the selected sync sample.
		// Limit retries after a slow failure, never an advancing decode.
		const long limit = (std::max)(1024L, index - syncOrdinals[sync] + 2);
		if (tryHint(anchor, limit)) return true;
		if (limit > 1024 && Clock::now() >= deadline) return false;
		previous = anchor;
	}
	long hint = constantRate ? index : static_cast<long>((std::min)(last, target * fps / 1000));
	for (long back = 16;; back *= 2) {
		if (hint != previous && tryHint(hint, 1024)) return true;
		if (!hint || back > 512) return false;
		hint = (std::max)(0L, hint - back);
	}
}

// The sync frame of the first seek that read() tries. If it misses, read() starts even
// earlier: index - seekStart(index) is the least a seek decodes before index.
long VideoTimeline::seekStart(const cv::VideoCapture& cap, long index) const
{
	if (index < 0 || size_t(index) >= milliseconds.size()) return -1;
	const double fps = cap.get(cv::CAP_PROP_FPS);
	if (!std::isfinite(fps) || fps <= 0) return -1;
	long sync = long(std::upper_bound(syncOrdinals.begin(), syncOrdinals.end(), index) - syncOrdinals.begin());
	nextAnchor(sync, index, fps);
	return sync < 0 ? -1 : syncOrdinals[sync];
}

bool VideoTimeline::isAt(const cv::VideoCapture& cap, long index) const
{
	return index >= 0 && size_t(index) < milliseconds.size() &&
		std::abs(cap.get(cv::CAP_PROP_POS_MSEC) - milliseconds[index]) <= timeTolerance;
}

double VideoTimeline::seconds(long ordinal) const
{
	if (!indexed() || ordinal < 0 || ordinal > count()) return -1;
	return (ordinal < count() ? milliseconds[ordinal] : milliseconds.back() + lastMilliseconds) / 1000;
}

long VideoTimeline::ordinalAt(double seconds) const
{
	if (!indexed()) return -1;
	// The tolerance keeps the rounded seconds(i) inside frame i.
	const double t = seconds * 1000 + 0.0001;
	if (t >= milliseconds.back() + lastMilliseconds) return count();
	return (std::max)(0L, static_cast<long>(
		std::upper_bound(milliseconds.begin(), milliseconds.end(), t) - milliseconds.begin()) - 1);
}

double VideoTimeline::audioSeconds(double seconds) const
{
	return seconds + audioShift;
}
}

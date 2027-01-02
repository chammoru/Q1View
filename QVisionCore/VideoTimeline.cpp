#include "QCvUtil.h"
#include "Mp4Boxes.h"
#include "MkvTimeline.h"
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
// with B-frames, just after it. An unreadable table or group type disables the leading-frame range
// but is not evidence for adjusting the anchor.
enum class SyncGroup { Absent, Marked, Unknown };

SyncGroup syncGroup(FileReader& file, Box table)
{
	for (auto p = table.payload; p < table.End();) {
		Box child;
		unsigned char header[8];
		if (!ReadBox(file, p, table.End(), child)) return SyncGroup::Unknown;
		if (child.type == FourCC('s','g','p','d')) {
			if (!payload(file, child, header, 8)) return SyncGroup::Unknown;
			if (ReadBe32(header + 4) == FourCC('s','y','n','c')) return SyncGroup::Marked;
		}
		p = child.End();
	}
	return SyncGroup::Absent;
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
double movieStart(FileReader& file, Box root, Box track, double* preroll = nullptr)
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
		if (start >= 0) {
			// MF applies a single open-ended trim, but not a finite edit, to fragmented audio.
			const auto duration = wide ? ReadBe64(data) : ReadBe32(data);
			if (preroll && edits == 1 && !duration && start > 0 && ReadBe32(data + size - 4) == 65536) {
				*preroll = start / scale;
				return 0;
			}
			return start / scale - delay;
		}
		delay += (wide ? ReadBe64(data) : ReadBe32(data)) / movieScale;
	}
	return -delay;
}

// ---- Supplementary index: fragmented files and edit lists ------------------
// These timelines are worked out the way FFmpeg's MP4 demuxer does it. Every size and count comes from
// the file and is checked before use. Anything unusual leaves the file unindexed.

constexpr long kMaxFrames = 4000000;
constexpr uint32_t kMaxEdits = 16; // every joint between two of them is decoded once
constexpr uint64_t kMaxFragmentBytes = 64 << 20;
constexpr auto kMaxScanTime = std::chrono::milliseconds(1000);

// The part of a box that has been read into memory.
struct Bytes {
	const unsigned char* p = nullptr;
	const unsigned char* end = nullptr;
	size_t size() const { return size_t(end - p); }
	bool skip(size_t n)
	{
		if (n > size()) return false;
		p += n;
		return true;
	}
	bool take(uint32_t& value)
	{
		if (size() < 4) return false;
		value = ReadBe32(p);
		return skip(4);
	}
};

bool nextBox(Bytes& parent, uint32_t& type, Bytes& child)
{
	if (parent.size() < 8) return false;
	uint64_t size = ReadBe32(parent.p), header = 8;
	if (size == 1) {
		if (parent.size() < 16) return false;
		size = ReadBe64(parent.p + 8);
		header = 16;
	} else if (!size) size = parent.size();
	if (size < header || size > parent.size()) return false;
	type = ReadBe32(parent.p + 4);
	child.p = parent.p + header;
	child.end = parent.p + size;
	return parent.skip(size_t(size));
}

// Track number in a track header, 0 if it cannot be read.
uint32_t trackId(FileReader& file, Box track)
{
	Box header;
	unsigned char data[24];
	return findBox(file, track, "tkhd", header) && payload(file, header, data, 24) && data[0] <= 1 ?
		ReadBe32(data + (data[0] ? 20 : 12)) : 0;
}

struct Track {
	Box table, sound; // sound: the first audio track
	uint32_t id = 0, scale = 0, movieScale = 0;
	struct Edit { uint64_t duration; int64_t time; };
	std::vector<Edit> edits;
	size_t empty = 0; // leading empty edits: they only delay the start
};

// Finds the only video track with its edit list. Refuses edit lists that FFmpeg does not play as written.
bool findVideo(FileReader& file, Box movie, Track& video)
{
	unsigned char data[12];
	Box track, box, media;
	video.movieScale = static_cast<uint32_t>(timescale(file, movie, "mvhd"));
	while (findBox(file, movie, "trak", track)) {
		movie.payload = track.End();
		if (!findBox(file, track, "mdia", media) || !findBox(file, media, "hdlr", box) || !payload(file, box, data, 12)) return false;
		if (ReadBe32(data + 8) == FourCC('s','o','u','n') && !video.sound.size) video.sound = track;
		if (ReadBe32(data + 8) != FourCC('v','i','d','e')) continue;
		if (video.id) return false;
		video.id = trackId(file, track);
		video.scale = static_cast<uint32_t>(timescale(file, media, "mdhd"));
		if (!video.id || !video.scale || !findBox(file, media, "minf", box) || !findBox(file, box, "stbl", video.table)) return false;
		if (!findBox(file, track, "edts", box)) continue;
		if (!video.movieScale || !findBox(file, box, "elst", box) || !payload(file, box, data, 8) || data[0] > 1) return false;
		const size_t wide = data[0] ? 8 : 4, entry = 2 * wide + 4;
		const uint32_t count = ReadBe32(data + 4);
		if (!count || count > kMaxEdits || 8 + entry * count != box.End() - box.payload) return false;
		std::vector<unsigned char> entries(entry * count);
		if (!file.Read(box.payload + 8, entries.data(), entries.size())) return false;
		for (size_t at = 0; at < entries.size(); at += entry) {
			const unsigned char* p = entries.data() + at;
			const uint64_t duration = wide == 8 ? ReadBe64(p) : ReadBe32(p);
			const int64_t time = wide == 8 ? int64_t(ReadBe64(p + wide)) : int32_t(ReadBe32(p + wide));
			if (duration > UINT32_MAX || time < -1 || time > INT64_MAX / 4 || ReadBe32(p + 2 * wide) != 65536) return false;
			if (time < 0) {
				if (video.empty != video.edits.size()) return false;
				++video.empty;
			}
			video.edits.push_back({duration, time});
		}
		if (video.empty == video.edits.size()) return false;
	}
	return video.id != 0;
}

// The samples a decoder shows, in decode order. A sync sample carries how many ticks before its own
// presentation time FFmpeg's seek, which searches decode times, already selects it.
struct Samples {
	std::vector<int64_t> pts;
	std::vector<std::pair<int64_t, int64_t>> sync;
	std::vector<long> joints; // the first frame of every edit but the first one
	int64_t start = 0; // where the first edit begins, on the clock of pts
	int64_t stay = 0; // how long the last frame stays
	int64_t audioStart = 0; // first audio tfdt, in audio ticks
	bool openKeys = false; // sync samples that FFmpeg does not always land on, see syncGroup()
};

// Collects the samples of one track from the moof boxes of a fragmented file.
struct Fragments {
	Samples& out;
	uint32_t track, sound;
	uint32_t description = 0, duration = 0, bytes = 0, flags = 0; // trex defaults
	std::vector<uint32_t> tracks; // all that have such defaults
	int64_t lastDts = INT64_MIN, nextDts = INT64_MIN; // of the last sample, and of the one that continues it
	int64_t latest = INT64_MIN, restart = INT64_MIN; // latest frame, and the sync frame after the last break
	int64_t lowest = 0; // most negative composition offset
	// Fragments listed by segment indexes ('sidx'): the start, and whether others of the same index come before it.
	std::vector<std::pair<uint64_t, bool>> segments;
	uint64_t listed = 0; // end of the last one

	bool readRun(Bytes run, uint32_t length, uint32_t size, uint32_t kind, int64_t& dts)
	{
		uint32_t has = 0, count = 0, first = kind;
		if (!run.take(has) || !run.take(count) || ((has & 1) && !run.skip(4)) || ((has & 4) && !run.take(first))) return false;
		const size_t entry = 4 * (size_t(has >> 8 & 1) + (has >> 9 & 1) + (has >> 10 & 1) + (has >> 11 & 1));
		if (count > size_t(kMaxFrames) - out.pts.size() || (entry && count > run.size() / entry)) return false;
		for (uint32_t i = 0; i < count; ++i) {
			uint32_t sample = i ? kind : first, offset = 0;
			if (has & 0x100) run.take(length);
			if (has & 0x200) run.take(size);
			if (has & 0x400) run.take(sample);
			if (has & 0x800) run.take(offset);
			// FFmpeg drops samples that overlap the previous fragment and stops at an empty one.
			if (!size || dts <= lastDts) return false;
			const int64_t composition = static_cast<int32_t>(offset), pts = dts + composition;
			lowest = (std::min)(lowest, composition);
			// Neither "non-sync sample" nor "depends on others".
			const bool sync = !(sample & 0x01010000);
			// Where the decode time jumps, and at the start, samples may be missing. The decoder shows every
			// frame in order of time only if it can start afresh there: with a sync frame that comes after all
			// earlier frames and before all later ones.
			if (dts != nextDts) {
				if (!sync || pts <= latest) return false;
				restart = pts;
			} else if (pts <= restart) return false;
			out.pts.push_back(pts);
			if (sync) out.sync.emplace_back(pts, composition - out.start);
			latest = (std::max)(latest, pts);
			lastDts = dts;
			nextDts = dts += length;
			// As in an ordinary file, the last decode step stands for the duration of the last displayed frame.
			out.stay = length;
		}
		return true;
	}

	static bool readTime(Bytes box, int64_t& time)
	{
		uint32_t has = 0;
		if (!box.take(has) || box.size() < (has >> 24 ? 8U : 4U)) return false;
		const uint64_t value = has >> 24 ? ReadBe64(box.p) : ReadBe32(box.p);
		if (value > INT64_MAX / 4) return false;
		time = int64_t(value);
		return true;
	}

	bool readFragment(Bytes moof)
	{
		uint32_t type = 0;
		Bytes traf, box;
		while (moof.size()) {
			if (!nextBox(moof, type, traf)) return false;
			if (type != FourCC('t','r','a','f')) continue;
			uint32_t id = 0, entry = description, length = duration, size = bytes, kind = flags;
			bool timed = false;
			int64_t dts = 0;
			while (traf.size()) {
				uint32_t has = 0;
				if (!nextBox(traf, type, box)) return false;
				if (type == FourCC('t','f','h','d')) {
					if (!box.take(has) || !box.take(id)) return false;
					// FFmpeg would take the samples of an unknown track for those of the previous one.
					if (std::find(tracks.begin(), tracks.end(), id) == tracks.end()) return false;
					if (id != track) {
						while (sound && id == sound && traf.size() && nextBox(traf, type, box))
							if (type == FourCC('t','f','d','t') && readTime(box, out.audioStart)) sound = 0;
						break;
					}
					if (((has & 1) && !box.skip(8)) || ((has & 2) && !box.take(entry)) || ((has & 8) && !box.take(length)) ||
						((has & 16) && !box.take(size)) || ((has & 32) && !box.take(kind)) || entry != 1) return false;
				} else if (type == FourCC('t','f','d','t')) {
					if (!readTime(box, dts)) return false;
					timed = true;
				} else if (type == FourCC('t','r','u','n')) {
					if (id != track || !timed || !readRun(box, length, size, kind, dts)) return false;
				} else if (type == FourCC('s','g','p','d')) {
					uint32_t group = 0;
					if (!box.take(has) || !box.take(group) || group == FourCC('s','y','n','c')) out.openKeys = true;
				}
			}
		}
		return true;
	}

	// Lists the fragments that a segment index refers to. Their positions count from the end of its box.
	bool readSegments(Bytes index, uint64_t at)
	{
		uint32_t has = 0, count = 0, size = 0;
		if (!index.take(has) || has >> 24 > 1) return false;
		const size_t wide = has >> 24 ? 8 : 4;
		if (index.size() < 8 + 2 * wide + 4) return false;
		at += wide == 8 ? ReadBe64(index.p + 16) : ReadBe32(index.p + 12);
		index.skip(8 + 2 * wide);
		index.take(count);
		count &= 0xffff;
		const size_t before = segments.size();
		if (before + count > size_t(kMaxFrames)) return false;
		for (uint32_t i = 0; i < count; ++i) {
			// The top bit stands for a reference to another index, which is not followed.
			if (!index.take(size) || !index.skip(8) || size >> 31) return false;
			segments.emplace_back(at, i > 0);
			at += size;
		}
		listed = (std::max)(listed, at);
		if (before && count && segments[before] < segments[before - 1]) std::sort(segments.begin(), segments.end());
		return true;
	}

	// If a segment index covers the rest of the file, FFmpeg reads all but the first of its fragments only when it gets
	// there. A seek then finds just the fragment at the start of each reference. And a composition offset below all
	// earlier ones moves the clock, mostly by whole frames, so that wrong frames come with the right timestamps.
	bool findable(uint64_t fragment, bool movesClock) const
	{
		if (fragment >= listed) return true;
		const auto next = std::upper_bound(segments.begin(), segments.end(), std::make_pair(fragment, true));
		return next != segments.begin() && (next - 1)->first == fragment && !((next - 1)->second && movesClock);
	}

	bool read(FileReader& file, Box movie, Box extends)
	{
		unsigned char data[24];
		Box box;
		for (; findBox(file, extends, "trex", box); extends.payload = box.End()) {
			if (tracks.size() == 256 || !payload(file, box, data, 24)) return false;
			const uint32_t id = ReadBe32(data + 4);
			if (id == track && std::find(tracks.begin(), tracks.end(), id) == tracks.end()) {
				description = ReadBe32(data + 8);
				duration = ReadBe32(data + 12);
				bytes = ReadBe32(data + 16);
				flags = ReadBe32(data + 20);
			}
			tracks.push_back(id);
		}
		// The file is opened on the UI thread, so a very long or slow scan is given up.
		const auto deadline = std::chrono::steady_clock::now() + kMaxScanTime;
		std::vector<unsigned char> buffer;
		for (uint64_t p = 0; p < file.Size();) {
			if (std::chrono::steady_clock::now() > deadline || !ReadBox(file, p, file.Size(), box)) return false;
			p = box.End();
			const bool index = box.type == FourCC('s','i','d','x');
			if (!index && box.type != FourCC('m','o','o','f')) continue;
			if (box.start < movie.start || p - box.payload > kMaxFragmentBytes) return false;
			buffer.resize(size_t(p - box.payload));
			if (!file.Read(box.payload, buffer.data(), buffer.size())) return false;
			Bytes content;
			content.p = buffer.data();
			content.end = content.p + buffer.size();
			if (index) {
				if (!readSegments(content, p)) return false;
				continue;
			}
			const size_t frames = out.pts.size();
			const int64_t known = lowest;
			if (!readFragment(content) || (out.pts.size() > frames && !findable(box.start, lowest < known))) return false;
		}
		return out.pts.size() > 1;
	}
};

// Plays the sample table of an ordinary file through its edit list. For every edit FFmpeg decodes from the
// sync sample before its media time, drops the frames outside the edit and restarts the clock at the first
// sample it keeps, in decode order. So the joint between two edits can be a few frames wide.
bool applyEdits(FileReader& file, const Track& video, long count, Samples& out)
{
	Box box;
	std::vector<int64_t> dts(count), pts;
	if (!findBox(file, video.table, "stts", box) || !expand(file, box, dts, false)) return false;
	const int64_t lastStep = int64_t(lastDuration(file, box));
	pts = dts;
	const bool reordered = findBox(file, video.table, "ctts", box);
	if (reordered && !expand(file, box, pts, true)) return false;
	std::vector<bool> key(count, true);
	if (findBox(file, video.table, "stss", box)) {
		const auto sync = syncTimes(file, video.table, pts);
		if (sync.empty()) return false;
		key.assign(count, false);
		for (const auto& sample : sync) key[sample.second] = true;
	}
	int64_t begin = 0, earliest = INT64_MAX;
	for (long i = 0; i < count; ++i) earliest = (std::min)(earliest, pts[i] - dts[i]);
	const int64_t shift = (std::max)(int64_t(0), -earliest);
	earliest = INT64_MAX;
	int64_t latest = INT64_MIN;
	int64_t shown = 0, end = 0, whole = 0; // of the last edit that shows a frame: its last frame, its end and its length
	long budget = 4 * kMaxFrames;
	for (size_t e = 0; e < video.edits.size(); ++e) {
		const auto& edit = video.edits[e];
		if (e < video.empty) continue;
		// The movie clock is coarser than the track clock: round to nearest like FFmpeg.
		const uint64_t ticks = (edit.duration * video.scale + video.movieScale / 2) / video.movieScale;
		if (ticks > (uint64_t(1) << 50)) return false;
		const int64_t length = int64_t(ticks);
		const int64_t from = edit.time, to = from + length;
		long first = long(std::upper_bound(dts.begin(), dts.end(), from) - dts.begin()) - 1;
		for (; first > 0 && !(key[first] && pts[first] <= from); --first)
			if (!--budget) return false;
		first = (std::max)(0L, first);
		int64_t clock = 0;
		bool started = false, leaving = false;
		const int64_t before = latest;
		if (!out.pts.empty()) out.joints.push_back(long(out.pts.size()));
		for (long i = first; i < count; ++i) {
			if (!--budget) return false;
			// The decoder shows one edit after the other only if it can start afresh in between.
			if (e > video.empty && pts[i] < pts[first]) return false;
			const int64_t next = i + 1 < count ? dts[i + 1] - dts[i] : length;
			if (pts[i] >= from && pts[i] < to) {
				if (!started) {
					clock = begin - dts[i];
					if (out.pts.empty()) out.start = from - dts[i];
					shown = pts[i];
					end = to;
					whole = length;
				}
				started = true;
				shown = (std::max)(shown, pts[i]);
				const int64_t composition = pts[i] - dts[i];
				if (out.pts.size() == size_t(kMaxFrames)) return false;
				if (pts[i] + clock <= before) return false;
				latest = (std::max)(latest, pts[i] + clock);
				out.pts.push_back(pts[i] + clock);
				if (key[i]) out.sync.emplace_back(pts[i] + clock, composition);
				earliest = (std::min)(earliest, pts[i] + clock + shift);
			}
			// Leading frames of the next sync sample can still belong to this edit.
			if (key[i] && pts[i] + next >= to) {
				if (!reordered || leaving) break;
				leaving = true;
			}
		}
		begin += length;
		if (!started) out.stay += length;
		else out.stay = 0;
	}
	for (auto& sample : out.sync) sample.second -= earliest;
	// The last frame stays until its edit ends. A step of the sample table that agrees with that is exact, because the
	// movie clock is coarser. After the last sample the rules are those of openOrdinary(): an edit that only adds up
	// the decode steps knows nothing about the last displayed frame.
	int64_t next = INT64_MAX;
	for (const int64_t t : pts) if (t > shown) next = (std::min)(next, t);
	const int64_t step = next < INT64_MAX ? next - shown : lastStep;
	const auto differs = [&](int64_t a, int64_t b) { return std::abs(double(a - b)) * video.movieScale > video.scale; };
	const bool known = differs(end - shown, step) && (next < INT64_MAX || differs(whole, dts.back() + lastStep));
	out.stay += known ? end - shown : step;
	return out.pts.size() > 1;
}
}

void VideoTimeline::open(const std::wstring& path, long count)
{
	supplementary = confirmed = false;
	joints.clear();
	verifiedJoints = 0;
	rejected = false;
	openOrdinary(path, count);
	if (milliseconds.empty()) openSupplementary(path, count);
	if (milliseconds.empty()) {
		FileReader file(path);
		mkv::Index index(file);
		if (index.read()) {
			milliseconds = std::move(index.times);
			syncOrdinals = std::move(index.keys);
			syncLeads.assign(syncOrdinals.size(), 0);
			lastMilliseconds = index.lastMs();
			supplementary = true;
		}
	}
	captureCount = count;
}

void VideoTimeline::openSupplementary(const std::wstring& path, long count)
{
	FileReader file(path);
	Box root, movie, box;
	root.size = file.Size();
	Track video;
	if (!findBox(file, root, "moov", movie) || !findVideo(file, movie, video)) return;
	Samples samples;
	unsigned char data[24];
	const bool fragmented = findBox(file, movie, "mvex", box);
	if (fragmented) {
		// FFmpeg shifts a fragmented track by its first edit only. The reported frame count covers
		// nothing but the samples listed in moov, so those files cannot be positioned beyond them.
		Box table;
		if (video.edits.size() > video.empty + 1 || !findBox(file, video.table, "stts", table) ||
			!payload(file, table, data, 8) || ReadBe32(data + 4)) return;
		if (!video.edits.empty()) samples.start = video.edits.back().time;
		Fragments fragments{samples, video.id, video.sound.size ? trackId(file, video.sound) : 0};
		if (!fragments.read(file, movie, box)) return;
	} else if (video.edits.empty() || count <= 1 || count > kMaxFrames || !applyEdits(file, video, count, samples)) return;
	auto& pts = samples.pts;
	auto& sync = samples.sync;
	std::sort(pts.begin(), pts.end());
	std::sort(sync.begin(), sync.end());
	if (std::adjacent_find(pts.begin(), pts.end()) != pts.end()) return;
	const long total = long(pts.size());
	milliseconds.reserve(total);
	for (auto t : pts) milliseconds.push_back((t - pts.front()) * 1000.0 / video.scale);
	lastMilliseconds = samples.stay * 1000.0 / video.scale;
	// The first frame is on the movie timeline after the empty edits and what its edit shows before it.
	audioShift = double(pts.front() - samples.start) / video.scale;
	for (size_t i = 0; i < video.empty; ++i) audioShift += double(video.edits[i].duration) / video.movieScale;
	if (video.sound.size) audioShift += movieStart(file, root, video.sound, fragmented ? &audioPreroll : nullptr);
	// MF timestamps include the audio tfdt, even when the first fragments are missing.
	// Only the part of the edit still present in the file needs decoding away.
	if (audioPreroll && samples.audioStart && findBox(file, video.sound, "mdia", box)) {
		const double scale = timescale(file, box, "mdhd");
		if (scale) audioPreroll = (std::max)(0.0, audioPreroll - samples.audioStart / scale);
	}
	constantRate = true;
	for (long i = 2; constantRate && i < total; ++i)
		constantRate = pts[i] - pts[i-1] == pts[1] - pts[0];
	frameTicks = double(pts[1] - pts[0]);
	// The leads follow the rules of openOrdinary(). They are measured in decode time here, so they need no
	// even decode rate, and they include the start delay of a file without an edit list.
	const bool useLeads = pts.front() >= samples.start && !samples.openKeys && syncGroup(file, video.table) == SyncGroup::Absent;
	// The first frame can always be reached, even when the edit starts between two sync samples.
	if (sync.empty() || sync.front().first != pts.front()) sync.insert(sync.begin(), {pts.front(), 0});
	for (const auto& sample : sync) {
		const auto at = std::lower_bound(pts.begin(), pts.end(), sample.first);
		syncOrdinals.push_back(long(at - pts.begin()));
		// Below zero if FFmpeg's seek selects the sample only after its presentation time.
		const long lead = long(at - std::lower_bound(pts.begin(), pts.end(), sample.first - sample.second));
		syncLeads.push_back(useLeads ? lead : (std::min)(0L, lead));
	}
	for (size_t n = 0; n + 1 < syncOrdinals.size(); ++n)
		if (syncOrdinals[n + 1] - syncOrdinals[n] < syncLeads[n + 1]) syncLeads[n] = (std::min)(0L, syncLeads[n]);
	joints = samples.joints;
	supplementary = true;
}

void VideoTimeline::openOrdinary(const std::wstring& path, long count)
{
	milliseconds.clear();
	syncOrdinals.clear();
	syncLeads.clear();
	frameTicks = 0;
	constantRate = false;
	markedSync = false;
	lastMilliseconds = audioShift = 0;
	audioPreroll = 0;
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
	const bool regular = constantRate && evenDecode && decodeStep == step && pts.front() >= 0;
	const auto group = regular ? syncGroup(file, table) : SyncGroup::Unknown;
	const bool useLeads = group == SyncGroup::Absent;
	markedSync = group == SyncGroup::Marked && offset.size;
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

double VideoTimeline::lastPosition() const
{
	return double((std::max)(captureCount, count()) - 1);
}

// The one rule for where a seek to index starts decoding: read() follows it and
// seekStart() reports it. Moves sync, a position in syncOrdinals, back to the next
// sync frame that can serve, or to -1 if none is left. Returns the frame number that
// makes OpenCV start there, or -1 to seek to index itself (directly, or for lack of one).
long VideoTimeline::nextAnchor(long& sync, long index, double fps) const
{
	const double last = lastPosition();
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
		const long lead = exactRate ? syncLeads[sync] : (std::min)(0L, syncLeads[sync]);
		if (constantRate && key && distance > 0 && distance <= seekPreroll && distance >= seekPreroll - lead) return -1;
		const double keyFrame = constantRate ? double(key) : std::ceil(milliseconds[key] * fps / 1000);
		// With a marked CRA, even a request one frame past the sync time
		// can select the preceding GOP. Do not overshoot a +17 target.
		const int extra = markedSync && exactRate ? 1 : 0;
		if (key && extra && distance == seekPreroll + 1) return -1;
		const double candidate = keyFrame + seekPreroll + 1 + extra;
		if (key && (distance <= seekPreroll || candidate > last)) continue;
		return key ? static_cast<long>(candidate) : 0;
	}
	return -1;
}

bool VideoTimeline::read(cv::VideoCapture& cap, cv::Mat& frame, long index, const SeekCancelled& cancelled,
	int direction, long* acrossGap) const
{
	if (acrossGap) *acrossGap = -1;
	if (!indexed()) return readVideoFrameAt(cap, frame, index, cancelled);
	if (!supplementary) return readIndexed(cap, frame, index, cancelled, direction, acrossGap) == ReadResult::Found;
	if (index < 0 || index >= count()) return false;
	// The decoder has to agree with a supplementary index: its first frame is at time zero, and every read
	// finds the frame's exact timestamp. Otherwise the ordinals are unknown, as if there were no index.
	if (!confirmed) {
		if ((cancelled && cancelled()) || !cap.set(cv::CAP_PROP_POS_FRAMES, 0) || !cap.grab()) return false;
		confirmed = isAt(cap, 0);
	}
	while (confirmed && verifiedJoints < joints.size() && joints[verifiedJoints] <= index) {
		const auto result = playsAcross(cap, frame, joints[verifiedJoints], cancelled);
		if (result == ReadResult::Unavailable) return false;
		if (result == ReadResult::Contradicted) break;
		++verifiedJoints;
	}
	if (confirmed && (verifiedJoints == joints.size() || joints[verifiedJoints] > index)) {
		const auto result = readIndexed(cap, frame, index, cancelled, direction, acrossGap);
		if (result != ReadResult::Contradicted) return result == ReadResult::Found;
	}
	if (cancelled && cancelled()) return false;
	rejected = true;
	long positions = captureCount > 0 ? captureCount : count();
	return index && index == count() - 1 ? readLastVideoFrame(cap, frame, positions, cancelled) :
		readVideoFrameAt(cap, frame, index, cancelled);
}

// A decoder that does not start afresh between two edits loses frames there, which would shift every later
// ordinal. Plays from the frame before the joint up to the next sync frame and compares the timestamps.
VideoTimeline::ReadResult VideoTimeline::playsAcross(cv::VideoCapture& cap, cv::Mat& frame, long joint, const SeekCancelled& cancelled) const
{
	const auto before = readIndexed(cap, frame, joint - 1, cancelled);
	if (before != ReadResult::Found) return before;
	const auto next = std::upper_bound(syncOrdinals.begin(), syncOrdinals.end(), joint);
	const long end = next == syncOrdinals.end() ? count() : *next;
	for (long i = joint; i < end; ++i) {
		if ((cancelled && cancelled()) || !cap.grab()) return ReadResult::Unavailable;
		if (!isAt(cap, i)) return ReadResult::Contradicted;
	}
	return ReadResult::Found;
}

VideoTimeline::ReadResult VideoTimeline::readIndexed(cv::VideoCapture& cap, cv::Mat& frame, long index,
	const SeekCancelled& cancelled, int direction, long* acrossGap) const
{
	if (index < 0 || size_t(index) >= milliseconds.size()) return ReadResult::Unavailable;
	const double target = milliseconds[index];
	const double fps = cap.get(cv::CAP_PROP_FPS);
	if (!std::isfinite(fps) || fps <= 0) return ReadResult::Unavailable;
	bool contradicted = false, missing = false;
	auto failure = [&] { return contradicted && !missing ? ReadResult::Contradicted : ReadResult::Unavailable; };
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
			if (!std::isfinite(t) || t <= prev) { contradicted = true; break; }
			if (std::abs(t - target) <= timeTolerance) {
				if (cap.retrieve(frame) && !frame.empty()) return true;
				missing = true;
				return false;
			}
			if (t > target + timeTolerance) {
				// Landing late alone proves nothing. A continuous walk between two
				// indexed timestamps brackets a gap, even if several samples are lost.
				auto ordinal = [&](double time) {
					const auto it = std::lower_bound(milliseconds.begin(), milliseconds.end(), time - timeTolerance);
					return it != milliseconds.end() && std::abs(*it - time) <= timeTolerance ?
						long(it - milliseconds.begin()) : -1L;
				};
				const long after = ordinal(t), before = ordinal(prev);
				if (after > index && before >= 0 && before < index) {
					missing = true;
					if (acrossGap && direction && after - before - 1 <= 64)
						*acrossGap = direction > 0 ? after : before;
				} else if (after < 0 || prev >= 0) contradicted = true;
				break;
			}
			prev = t;
		}
		return false;
	};
	const double last = lastPosition();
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
		if (tryHint(anchor, limit)) return ReadResult::Found;
		if (limit > 1024 && Clock::now() >= deadline) return failure();
		previous = anchor;
	}
	long hint = constantRate ? index : static_cast<long>((std::min)(last, target * fps / 1000));
	for (long back = 16;; back *= 2) {
		if (hint != previous && tryHint(hint, 1024)) return ReadResult::Found;
		if (!hint || back > 512) return failure();
		hint = (std::max)(0L, hint - back);
	}
}

// The sync frame of the first seek that read() tries. If it misses, read() starts even
// earlier: index - seekStart(index) is the least a seek decodes before index.
long VideoTimeline::seekStart(const cv::VideoCapture& cap, long index) const
{
	if (!indexed() || index < 0 || index >= count()) return -1;
	const double fps = cap.get(cv::CAP_PROP_FPS);
	if (!std::isfinite(fps) || fps <= 0) return -1;
	long sync = long(std::upper_bound(syncOrdinals.begin(), syncOrdinals.end(), index) - syncOrdinals.begin());
	nextAnchor(sync, index, fps);
	return sync < 0 ? -1 : syncOrdinals[sync];
}

bool VideoTimeline::isAt(const cv::VideoCapture& cap, long index) const
{
	return indexed() && index >= 0 && index < count() &&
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

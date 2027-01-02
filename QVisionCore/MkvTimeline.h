#pragma once
#include "Mp4Boxes.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace q1 { namespace mkv {

// Read only EBML headers and the first four bytes of each video block.
// Unknown sizes, lacing and ambiguous presentation order stay unindexed.
struct Element {
	uint64_t id = 0, begin = 0, end = 0;
};

class Index {
	mp4::FileReader& file;
	using Clock = std::chrono::steady_clock;
	const Clock::time_point deadline = Clock::now() + std::chrono::seconds(1);
	uint64_t scale = 1000000, duration = 0, track = 0, previous = 0;
	bool info = false, tracks = false;

	bool next(uint64_t& pos, uint64_t end, Element& e)
	{
		if (Clock::now() >= deadline || pos >= end) return false;
		unsigned char data[12];
		const auto available = (std::min<uint64_t>)(sizeof(data), end - pos);
		if (!file.Read(pos, data, size_t(available))) return false;
		auto width = [](unsigned char first) {
			int n = 1;
			while (n <= 8 && !(first & (128 >> (n - 1)))) ++n;
			return n;
		};
		const int id = width(data[0]);
		if (id > 4 || id >= available) return false;
		const int n = width(data[id]);
		if (n > 8 || id + n > available) return false;
		e.id = 0;
		for (int i = 0; i < id; ++i) e.id = e.id * 256 + data[i];
		uint64_t size = data[id] & (255 >> n);
		for (int i = 1; i < n; ++i) size = size * 256 + data[id + i];
		e.begin = pos + id + n;
		if (size == (1ULL << (7 * n)) - 1 || size > end - e.begin) return false;
		pos = e.end = e.begin + size;
		return true;
	}

	bool number(const Element& e, uint64_t& value)
	{
		unsigned char data[8];
		const auto n = e.end - e.begin;
		if (!n || n > sizeof(data) || !file.Read(e.begin, data, size_t(n))) return false;
		value = 0;
		for (size_t i = 0; i < n; ++i) value = value * 256 + data[i];
		return true;
	}

	bool matches(const Element& e, const char* name)
	{
		char data[16];
		const auto n = e.end - e.begin;
		return n <= sizeof(data) && n == std::strlen(name) &&
			file.Read(e.begin, data, size_t(n)) && !std::memcmp(data, name, size_t(n));
	}

	bool readTrack(const Element& entry)
	{
		uint64_t type = 0, numberId = 0, length = 0;
		bool avc = false, unsupported = false;
		for (auto pos = entry.begin; pos < entry.end;) {
			Element e;
			if (!next(pos, entry.end, e)) return false;
			if (e.id == 0x83 && !number(e, type)) return false;
			if (e.id == 0xd7 && !number(e, numberId)) return false;
			if (e.id == 0x23e383 && !number(e, length)) return false;
			if (e.id == 0x86) avc = matches(e, "V_MPEG4/ISO/AVC");
			if (e.id == 0x23314f || e.id == 0x537f || e.id == 0x56aa || e.id == 0x6d80) unsupported = true;
		}
		// Audio may have a different origin or codec delay. Until those are
		// mapped to the MF clock, only accept video-only files.
		if (type != 1) return false;
		if (track || !avc || unsupported || !numberId || numberId > 126 || !length || length > 10000000000ULL) return false;
		track = numberId;
		duration = length;
		return true;
	}

	bool cluster(const Element& parent)
	{
		uint64_t time = 0;
		bool timed = false;
		for (auto pos = parent.begin; pos < parent.end;) {
			Element e;
			if (!next(pos, parent.end, e)) return false;
			if (e.id == 0xe7) {
				if (timed || !number(e, time) || time > INT64_MAX - 32767) return false;
				timed = true;
			} else if (e.id == 0xa0 || e.id == 0xaf) return false;
			else if (e.id == 0xa3) {
				unsigned char b[4];
				if (!timed || e.end - e.begin <= sizeof(b) || !file.Read(e.begin, b, sizeof(b)) || !(b[0] & 128)) return false;
				if ((b[0] & 127) != track) return false;
				if (b[3] & 0x0f || times.size() >= 4000000) return false;
				const auto tick = int64_t(time) + int16_t((b[1] << 8) | b[2]);
				if (tick < 0 || uint64_t(tick) > 9007199254740992ULL / scale ||
					(times.empty() ? tick != 0 || !(b[3] & 128) : uint64_t(tick) <= previous)) return false;
				previous = tick;
				if (b[3] & 128) keys.push_back(long(times.size()));
				times.push_back(double(previous * scale) / 1e6);
			}
		}
		return timed;
	}

public:
	explicit Index(mp4::FileReader& source) : file(source) {}
	std::vector<double> times;
	std::vector<long> keys;
	double lastMs() const { return duration / 1e6; }

	bool read()
	{
		uint64_t pos = 0;
		Element header, segment;
		if (!next(pos, file.Size(), header) || header.id != 0x1a45dfa3 ||
			!next(pos, file.Size(), segment) || segment.id != 0x18538067 || pos != file.Size()) return false;
		bool matroska = false;
		for (pos = header.begin; pos < header.end;) {
			Element e;
			if (!next(pos, header.end, e)) return false;
			if (e.id == 0x4282) matroska = matches(e, "matroska");
		}
		if (!matroska) return false;
		for (pos = segment.begin; pos < segment.end;) {
			Element e;
			if (!next(pos, segment.end, e)) return false;
			if (e.id == 0x1f43b675) {
				if (!info || !track || !cluster(e)) return false;
			} else if (e.id == 0x1549a966 || e.id == 0x1654ae6b) {
				bool& found = e.id == 0x1549a966 ? info : tracks;
				if (found) return false;
				found = true;
				for (auto at = e.begin; at < e.end;) {
					Element child;
					if (!next(at, e.end, child)) return false;
					if (e.id == 0x1549a966 && child.id == 0x2ad7b1 &&
						(!number(child, scale) || !scale || scale > 1000000000)) return false;
					if (e.id == 0x1654ae6b && child.id == 0xae && !readTrack(child)) return false;
				}
			}
		}
		return times.size() > 1;
	}
};
}}

#pragma once
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

namespace q1 { namespace mp4 {
constexpr uint32_t FourCC(char a, char b, char c, char d)
{
	return (uint32_t(uint8_t(a)) << 24) | (uint32_t(uint8_t(b)) << 16) |
		(uint32_t(uint8_t(c)) << 8) | uint32_t(uint8_t(d));
}

inline uint32_t ReadBe32(const unsigned char* p)
{
	return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
		(uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

inline uint64_t ReadBe64(const unsigned char* p)
{
	return (uint64_t(ReadBe32(p)) << 32) | ReadBe32(p + 4);
}

class FileReader {
public:
	explicit FileReader(const std::wstring& path) : mFile(nullptr), mSize(0)
	{
		if (_wfopen_s(&mFile, path.c_str(), L"rb") != 0)
			return;
		if (_fseeki64(mFile, 0, SEEK_END) != 0) {
			fclose(mFile);
			mFile = nullptr;
			return;
		}
		__int64 size = _ftelli64(mFile);
		if (size < 0) {
			fclose(mFile);
			mFile = nullptr;
			return;
		}
		mSize = uint64_t(size);
	}

	~FileReader()
	{
		if (mFile)
			fclose(mFile);
	}

	bool IsOpen() const { return mFile != nullptr; }
	uint64_t Size() const { return mSize; }

	bool Read(uint64_t offset, void* destination, size_t bytes)
	{
		if (!mFile || offset > mSize || bytes > mSize - offset ||
			offset > uint64_t((std::numeric_limits<__int64>::max)()))
			return false;
		if (_fseeki64(mFile, __int64(offset), SEEK_SET) != 0)
			return false;
		return fread(destination, 1, bytes, mFile) == bytes;
	}

private:
	FILE* mFile;
	uint64_t mSize;
};

struct Box {
	uint64_t start = 0;
	uint64_t size = 0;
	uint64_t payload = 0;
	uint32_t type = 0;
	uint64_t End() const { return start + size; }
};

inline bool ReadBox(FileReader& file, uint64_t position, uint64_t parentEnd, Box& box)
{
	if (position > parentEnd || parentEnd - position < 8)
		return false;

	unsigned char header[16] = {};
	if (!file.Read(position, header, 8))
		return false;

	uint64_t size = ReadBe32(header);
	uint64_t headerSize = 8;
	if (size == 1) {
		if (parentEnd - position < 16 || !file.Read(position + 8, header + 8, 8))
			return false;
		size = ReadBe64(header + 8);
		headerSize = 16;
	} else if (size == 0) {
		size = parentEnd - position;
	}

	if (ReadBe32(header + 4) == FourCC('u', 'u', 'i', 'd'))
		headerSize += 16;
	if (size < headerSize || size > parentEnd - position)
		return false;

	box.start = position;
	box.size = size;
	box.payload = position + headerSize;
	box.type = ReadBe32(header + 4);
	return true;
}
}}

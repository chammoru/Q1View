#include <opencv2/imgproc/imgproc.hpp>
#include <QCommon.h>
#include "QCvUtil.h"
#include "QHeifUtil.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <limits>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace std;
using namespace cv;

namespace q1 {

static string narrowAscii(const wstring &text)
{
	string narrow;
	narrow.reserve(text.size());
	for (wchar_t ch : text)
		narrow.push_back(static_cast<char>(ch));
	return narrow;
}

string narrowUtf8(const wstring &text)
{
#ifdef _WIN32
	if (text.empty())
		return string();

	int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, NULL, 0, NULL, NULL);
	if (needed <= 0)
		return string();

	string narrow(static_cast<size_t>(needed), '\0');
	int written = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, &narrow[0],
									  needed, NULL, NULL);
	if (written <= 0)
		return string();
	if (!narrow.empty() && narrow.back() == '\0')
		narrow.resize(narrow.size() - 1);
	return narrow;
#else
	return narrowAscii(text);
#endif
}

// Match the still-image formats supported by the bundled OpenCV codecs
// and libheif. Never use the suffix as a gate for renamed images.
static bool hasImageSignature(const vector<uchar>& data)
{
	const auto starts = [&](const char* bytes, size_t count) {
		return data.size() >= count && std::memcmp(data.data(), bytes, count) == 0;
	};
	if (starts("RIFF", 4))
		return data.size() >= 16 && !std::memcmp(data.data() + 8, "WEBPVP8", 7);
	if (data.size() >= 3 && data[0] == 'P' && std::strchr("1234567Ff", data[1]) &&
		data[1] && data[2] && std::strchr(" \t\r\n\v\f#", data[2]))
		return true;

	return starts("\xff\xd8\xff", 3) || starts("\x89PNG\r\n\x1a\n", 8) ||
		starts("BM", 2) || starts("II*\0", 4) || starts("MM\0*", 4) ||
		starts("II+\0", 4) || starts("MM\0+", 4) ||
		starts("\0\0\0\x0c" "jP  \r\n\x87\n", 12) || starts("\xff\x4f\xff\x51", 4) ||
		starts("\x59\xa6\x6a\x95", 4) || starts("\x76\x2f\x31\x01", 4) ||
		starts("#?RADIANCE", 10) || starts("#?RGBE", 6) || isHeifBuffer(data);
}

static bool readImageFileW(const wstring &filename, vector<uchar> &data)
{
#ifdef _WIN32
	unique_ptr<FILE, decltype(&fclose)> file(_wfopen(filename.c_str(), L"rb"), fclose);
#else
	unique_ptr<FILE, decltype(&fclose)> file(fopen(narrowAscii(filename).c_str(), "rb"), fclose);
#endif
	if (!file)
		return false;

	constexpr size_t probeBytes = 4096;
	data.resize(probeBytes);
	data.resize(fread(data.data(), 1, probeBytes, file.get()));
	if (ferror(file.get()) || !hasImageSignature(data))
		return false;
	if (data.size() < probeBytes)
		return true;

#ifdef _WIN32
	if (_fseeki64(file.get(), 0, SEEK_END) != 0) return false;
	const auto size = _ftelli64(file.get());
	if (_fseeki64(file.get(), probeBytes, SEEK_SET) != 0) return false;
#else
	if (fseek(file.get(), 0, SEEK_END) != 0) return false;
	const auto size = ftell(file.get());
	if (fseek(file.get(), probeBytes, SEEK_SET) != 0) return false;
#endif
	if (size < static_cast<decltype(size)>(probeBytes) || size > (std::numeric_limits<int>::max)())
		return false;

	data.resize(static_cast<size_t>(size));
	const size_t remaining = data.size() - probeBytes;
	return fread(data.data() + probeBytes, 1, remaining, file.get()) == remaining;
}

static bool writeFileW(const wstring &filename, const vector<uchar> &data)
{
#ifdef _WIN32
	FILE *file = _wfopen(filename.c_str(), L"wb");
#else
	string filenameA = narrowAscii(filename);
	FILE *file = fopen(filenameA.c_str(), "wb");
#endif
	if (file == NULL)
		return false;

	size_t writeSize = fwrite(&data[0], sizeof(uchar), data.size(), file);
	fclose(file);

	return writeSize == data.size();
}

bool matWrite(const string &filename, const Mat &M)
{
	Mat _M = M.isContinuous() ? M : M.clone();
	FILE *file = fopen(filename.c_str(), "wb");
	if (file == NULL || _M.empty())
		return false;
	fwrite("Q1Mat", sizeof(char), 5, file);
	int headData[3] = {_M.cols, _M.rows, _M.type()};
	fwrite(headData, sizeof(int), 3, file);
	const uchar *data = _M.data;
	for (int i = 0; i < _M.rows; i++) { // gradual writing is safer
		fwrite(data, sizeof(uchar), _M.step, file);
		data += _M.step;
	}
	fclose(file);
	return true;
}

bool matRead(const string &filename, Mat &M)
{
	FILE *f = fopen(filename.c_str(), "rb");
	if (f == NULL)
		return false;
	char buf[8];
	size_t read = fread(buf, sizeof(char), 5, f);
	CV_Assert(read == 5);
	if (strncmp(buf, "Q1Mat", 5) != 0 && strncmp(buf, "CmMat", 5)) {
		printf("Invalidate cv::Mat data file %s\n", filename.c_str());
		return false;
	}
	int headData[3]; // Width, height, type
	read = fread(headData, sizeof(int), 3, f);
	CV_Assert(read == 3);
	M.create(headData[1], headData[0], headData[2]);
	uchar *data = M.data;
	for (int i = 0; i < M.rows; i++) {
		read = fread(data, sizeof(char), M.step, f);
		data += M.step;
	}
	fclose(f);
	return true;
}

Mat imreadW(const wstring &filename, int flags)
{
	vector<uchar> data;
	if (!readImageFileW(filename, data))
		return Mat();

	Mat image = imdecode(data, flags);
	if (!image.empty())
		return image;

	return imdecodeHeif(data, flags);
}

bool imwriteW(const wstring &filename, const Mat &img, const vector<int> &params)
{
	size_t extPos = filename.find_last_of(L'.');
	if (extPos == wstring::npos)
		return false;

	wstring wext = filename.substr(extPos);
	string ext = narrowAscii(wext);

	vector<uchar> data;
	if (!imencode(ext, img, data, params))
		return false;

	return writeFileW(filename, data);
}

bool openVideoCaptureW(VideoCapture &capture, const wstring &filename)
{
	string filenameUtf8 = narrowUtf8(filename);
	if (filenameUtf8.empty())
		return false;

	capture.release();
	if (capture.open(filenameUtf8, CAP_FFMPEG) && capture.isOpened())
		return true;

	capture.release();
	return capture.open(filenameUtf8) && capture.isOpened();
}

// A successful set() can leave the decoder past EOF on VFR input. Retry
// from earlier anchors, bounding the extra grabs on the UI thread. Only
// an anchor at zero guarantees the requested ordinal.
bool readVideoFrameAt(VideoCapture& capture, Mat& frame, long index, const SeekCancelled& cancelled)
{
	if (index < 0) return false;
	for (long back : {0L, 16L, 64L, 128L}) {
		if (cancelled && cancelled()) return false;
		const long start = index > back ? index - back : 0;
		if (capture.set(CAP_PROP_POS_FRAMES, start)) {
			long remaining = index - start;
			while (remaining && capture.grab()) {
				if (cancelled && cancelled()) return false;
				--remaining;
			}
			if (!remaining && capture.grab())
				return capture.retrieve(frame) && !frame.empty();
		}
		if (!start) break;
	}
	return false;
}

// FFmpeg converts frame indices to timestamps using average FPS. On VFR
// inputs even a successful seek can land before or beyond the final frame.
bool readLastVideoFrame(VideoCapture& capture, Mat& frame, long& count, const SeekCancelled& cancelled)
{
	if (count <= 0) return false;
	for (long span = 32;;) {
		if (cancelled && cancelled()) return false;
		const long start = count > span ? count - span : 0;
		if (capture.set(CAP_PROP_POS_FRAMES, start)) {
			Mat current, last;
			long decoded = 0;
			while (capture.grab()) {
				if (cancelled && cancelled()) return false;
				if (!capture.retrieve(current) || current.empty()) return false;
				std::swap(last, current);
				++decoded;
			}
			if (decoded) {
				if (!start) count = decoded;
				last.copyTo(frame);
				return true;
			}
		}
		if (!start) return false;
		span = span > count / 2 ? count : span * 2;
	}
}

double calIoU(const Vec4i &bb, const Vec4i &bbgt)
{
	int bi[4];
	bi[0] = MAX(bb[0], bbgt[0]);
	bi[1] = MAX(bb[1], bbgt[1]);
	bi[2] = MIN(bb[2], bbgt[2]);
	bi[3] = MIN(bb[3], bbgt[3]);

	double iw = bi[2] - bi[0] + 1;
	double ih = bi[3] - bi[1] + 1;

	if (iw <= 0 || ih <= 0)
		return 0;

	double ua = (bb[2] - bb[0] + 1) * (bb[3] - bb[1] + 1)
		+ (bbgt[2] - bbgt[0] + 1) * (bbgt[3] - bbgt[1] + 1)
		- iw * ih;

	return iw * ih / ua;
}

void putTxtW(Mat &img, const string &msg, const Point &loc,
					  float scale, int oTick, int iTick)
{
	putText(img, msg, loc, FONT_HERSHEY_SIMPLEX, scale, Scalar::all(0x00), oTick, LINE_AA);
	putText(img, msg, loc, FONT_HERSHEY_SIMPLEX, scale, Scalar::all(0xff), iTick, LINE_AA);
}

// for transparent png
Mat createTransImg(const Mat &orig, const Mat &mask)
{
	Mat alpha, trans;
	threshold(mask, alpha, 0, 255, THRESH_BINARY);

	Mat rgb[3];
	split(orig, rgb);
	Mat rgba[4] = {rgb[0], rgb[1], rgb[2], alpha};
	merge(rgba, 4, trans);
	return trans;
}

void fillBox(Mat &img, const Scalar &color, const Rect &rt, bool blending)
{
	Mat cloned;
	if (blending)
		cloned = img.clone();

	rectangle(img, rt, color, FILLED);

	if (blending)
		addWeighted(img, 0.5, cloned, 0.5, 0, img);
}

void drawBox(Mat &img, const Scalar &color, const Rect &rt, int nLines, bool blending)
{
	CV_Assert(nLines >= QCV_BOX_LINE1 || nLines <= QCV_BOX_LINE5);

	Mat cloned;
	if (blending)
		cloned = img.clone();

	switch (nLines) {
	case QCV_BOX_LINE5:
	{
		Rect rt5O(rt.x - 2, rt.y - 2, rt.width + 4, rt.height + 4);
		Rect rt5I(rt.x + 2, rt.y + 2, rt.width - 4, rt.height - 4);
		rectangle(img, rt5O, color, 1);
		rectangle(img, rt5I, color, 1);
		// fall through
	}
	case QCV_BOX_LINE3:
	{
		Rect rt3O(rt.x - 1, rt.y - 1, rt.width + 2, rt.height + 2);
		Rect rt3I(rt.x + 1, rt.y + 1, rt.width - 2, rt.height - 2);
		rectangle(img, rt3O, color, 1);
		rectangle(img, rt3I, color, 1);
		// fall through
	}
	case QCV_BOX_LINE1:
		rectangle(img, rt, color                   , 1);
		break;
	}

	if (blending)
		addWeighted(img, 0.5, cloned, 0.5, 0, img);
}

void drawBox(Mat &img, const Scalar &color, const Vec4i &bb, int nLines, bool blending)
{
	drawBox(img, color, vec4i2Rect(bb), nLines, blending);
}

/*!
 * From OpenCV (structued_edge_detection.cpp)
 * The function filters src with triangle filter with radius equal rad
 *
 * \param src : source image to filter
 * \param rad : radius of filtering kernel
 * \return filtering result
 */
void convTri(const Mat &src, Mat &dst, const float rad)
{
	if (rad == 0.f) {
		src.copyTo(dst);
	} else {
		vector<float> kernelXY;
		if (rad <= 1) {
			const float p = 12.0f / rad / (rad + 2) - 2;
			kernelXY.resize(3);
			kernelXY[0] = kernelXY[2] = 1 / (p + 2);
			kernelXY[1] = p / (p + 2);
		} else {
			int iRad = (int)rad;
			float nrml = QSQR(rad + 1.0f);
			kernelXY.resize(2*iRad + 1);
			for (int i = 0; i < rad; i++)
				kernelXY[i] = kernelXY[2*iRad - i] = (i + 1) / nrml;
			kernelXY[iRad] = (rad + 1) / nrml;
		}
		Mat _src = src.isContinuous() ? src : src.clone();
		sepFilter2D(_src, dst, -1, kernelXY, kernelXY, Point(-1, -1), 0, BORDER_REFLECT);
	}
}

Mat rotate_aligned3b_090(const Mat &src)
{
	if (src.empty())
		return Mat();
	int srcH = src.rows;
	int srcW = src.cols;
	Mat dst_aligned4(srcW, ROUNDUP_DWORD(srcH), src.type());

	for (int y = 0; y < srcH; y++) {
		for (int x = 0; x < srcW; x++) {
			dst_aligned4.at<Vec3b>(x, srcH - y - 1) = src.at<Vec3b>(y, x);
		}
	}
	return dst_aligned4;
}

Mat rotate_aligned3b_180(const Mat &src)
{
	if (src.empty())
		return Mat();
	int srcH = src.rows;
	int srcW = src.cols;
	Mat dst_aligned(srcH, ROUNDUP_DWORD(srcW), src.type());

	for (int y = 0; y < srcH; y++) {
		for (int x = 0; x < srcW; x++) {
			dst_aligned.at<Vec3b>(srcH - y - 1, srcW - x - 1) = src.at<Vec3b>(y, x);
		}
	}
	return dst_aligned;
}

Mat rotate_aligned3b_270(const Mat &src)
{
	if (src.empty())
		return Mat();
	int srcH = src.rows;
	int srcW = src.cols;
	Mat dst_aligned4(srcW, ROUNDUP_DWORD(srcH), src.type());

	for (int y = 0; y < srcH; y++) {
		for (int x = 0; x < srcW; x++) {
			dst_aligned4.at<Vec3b>(srcW - x - 1, y) = src.at<Vec3b>(y, x);
		}
	}
	return dst_aligned4;
}

} // namespace q1

#ifndef __CVUTIL_H__
#define __CVUTIL_H__

#include <opencv2/core/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>

#include <string>
#include <functional>
#include <vector>

namespace q1 {

bool matWrite(const std::string &filename, const cv::Mat &M);
bool matRead(const std::string &filename, cv::Mat &M);
std::string narrowUtf8(const std::wstring &text);
cv::Mat imreadW(const std::wstring &filename, int flags = cv::IMREAD_COLOR);
bool imwriteW(const std::wstring &filename, const cv::Mat &img,
			  const std::vector<int> &params = std::vector<int>());
bool openVideoCaptureW(cv::VideoCapture &capture, const std::wstring &filename);
using SeekCancelled = std::function<bool()>;
bool readVideoFrameAt(cv::VideoCapture& capture, cv::Mat& frame, long index, const SeekCancelled& cancelled = {});
class VideoTimeline {
public:
	void open(const std::wstring& path, long count);
	bool indexed() const { return !milliseconds.empty(); }
	bool read(cv::VideoCapture& capture, cv::Mat& frame, long index, const SeekCancelled& cancelled = {}) const;
	// Sync frame that read(index) starts decoding from, -1 if unknown.
	long seekStart(const cv::VideoCapture& capture, long index) const;
	// The frame that capture grabbed last is frame index, judged by its timestamp as in read().
	bool isAt(const cv::VideoCapture& capture, long index) const;
	// Presentation times in seconds, known only for an indexed file. Time 0 is the first displayed frame and
	// seconds(count()) is the end of the last one: the total duration. -1 if the file has no index.
	long count() const { return static_cast<long>(milliseconds.size()); }
	double seconds(long ordinal) const;
	// Frame on screen at that time: the last one that has begun, count() once the last one is over.
	long ordinalAt(double seconds) const;
	// Where the sound for that time lies in the first audio track, counted from the track's first sample
	// without its edit list. Negative while the track has not begun.
	double audioSeconds(double seconds) const;
private:
	long nextAnchor(long& sync, long index, double fps) const;
	std::vector<double> milliseconds;
	std::vector<long> syncOrdinals;
	std::vector<long> syncLeads; // leading frames of each syncOrdinals entry
	double frameTicks = 0; // ticks per frame at a constant rate
	bool constantRate = false;
	double lastMilliseconds = 0; // how long the last frame stays
	double audioShift = 0;
};
bool readLastVideoFrame(cv::VideoCapture& capture, cv::Mat& frame, long& count, const SeekCancelled& cancelled = {});

double calIoU(const cv::Vec4i &bb, const cv::Vec4i &bbgt);
void putTxtW(cv::Mat &img, const std::string &msg, const cv::Point &loc,
			  float scale, int oTick, int iTick);

#define QCV_BOX_LINE5 5
#define QCV_BOX_LINE3 3
#define QCV_BOX_LINE1 1

static inline cv::Rect vec4i2Rect(const cv::Vec4i &bb)
{
	return cv::Rect(cv::Point(bb[0], bb[1]), cv::Point(bb[2] + 1, bb[3] + 1));
}

static inline cv::Vec4i vec4ishift(const cv::Vec4i &bb, const cv::Point2i &off)
{
	return 	cv::Vec4i(bb[0] + off.x, bb[1] + off.y, bb[2] + off.x, bb[3] + off.y);
}

void fillBox(cv::Mat &img, const cv::Scalar &color, const cv::Rect &rt, bool blending);
void drawBox(cv::Mat &img, const cv::Scalar &color, const cv::Rect &rt,
			  int nLines = QCV_BOX_LINE5, bool blending = false);
void drawBox(cv::Mat &img, const cv::Scalar &color, const cv::Vec4i &bb,
			  int nLines = QCV_BOX_LINE5, bool blending = false);

// for transparent png
cv::Mat createTransImg(const cv::Mat &orig, const cv::Mat &mask);

/*!
 * From OpenCV (structued_edge_detection.cpp)
 * The function filters src with triangle filter with radius equal rad
 *
 * \param src : source image to filter
 * \param rad : radius of filtering kernel
 * \return filtering result
 */
void convTri(const cv::Mat &src, cv::Mat &dst, const float rad);
cv::Mat convTri(const cv::Mat &src, const float rad);

cv::Mat rotate_aligned3b_090(const cv::Mat &src);
cv::Mat rotate_aligned3b_180(const cv::Mat &src);
cv::Mat rotate_aligned3b_270(const cv::Mat &src);

} // namespace q1

#endif /* __CVUTIL_H__ */

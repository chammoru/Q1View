#ifndef __CVUTIL_H__
#define __CVUTIL_H__

#include <opencv2/core/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>

#include <atomic>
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
	bool indexed() const { return !milliseconds.empty() && !rejected; }
	// For an arrow step, report the far side of a confirmed gap on failure.
	bool read(cv::VideoCapture& capture, cv::Mat& frame, long index, const SeekCancelled& cancelled = {},
		int direction = 0, long* acrossGap = nullptr) const;
	// Sync frame that read(index) starts decoding from, -1 if unknown.
	long seekStart(const cv::VideoCapture& capture, long index) const;
	// The frame that capture grabbed last is frame index, judged by its timestamp as in read().
	bool isAt(const cv::VideoCapture& capture, long index) const;
	// Exact number of frames of an indexed file. The capture's own count is an estimate for fragmented files and
	// includes the frames that an edit list leaves out.
	long count() const { return static_cast<long>(milliseconds.size()); }
	// The capture's own count, as passed to open(). Frames found by the average frame rate need that many positions
	// to cover the whole file, so go back to it once read() has given the index up.
	long reported() const { return captureCount; }
	// The index was given up because a seek to frame 0 does not end at time zero: it may show a later frame.
	bool startUnknown() const { return rejected && !confirmed; }
	// Presentation times in seconds, known only for an indexed file. Time 0 is the first displayed frame and
	// seconds(count()) is the end of the last one: the total duration. -1 if the file has no index.
	double seconds(long ordinal) const;
	// Frame on screen at that time: the last one that has begun, count() once the last one is over.
	long ordinalAt(double seconds) const;
	// Media Foundation audio clock. Negative while the track has not begun.
	double audioSeconds(double seconds) const;
	double audioPrerollSeconds() const { return audioPreroll; }
private:
	void openOrdinary(const std::wstring& path, long count);
	void openSupplementary(const std::wstring& path, long count);
	enum class ReadResult { Found, Unavailable, Contradicted };
	ReadResult readIndexed(cv::VideoCapture& capture, cv::Mat& frame, long index, const SeekCancelled& cancelled,
		int direction = 0, long* acrossGap = nullptr) const;
	ReadResult playsAcross(cv::VideoCapture& capture, cv::Mat& frame, long joint, const SeekCancelled& cancelled) const;
	long nextAnchor(long& sync, long index, double fps) const;
	double lastPosition() const; // the last one that the capture accepts
	std::vector<double> milliseconds;
	std::vector<long> syncOrdinals;
	std::vector<long> syncLeads; // leading frames of each syncOrdinals entry
	std::vector<long> joints; // first frame of every later edit of an edit list
	double frameTicks = 0; // ticks per frame at a constant rate
	bool constantRate = false;
	bool markedSync = false; // ordinary CFR with an explicit sync sample group
	double lastMilliseconds = 0; // how long the last frame stays
	double audioShift = 0;
	double audioPreroll = 0;
	bool supplementary = false;
	long captureCount = 0;
	// Only read() changes these, so the thread that owns the capture. indexed() may be called from any thread.
	mutable bool confirmed = false;
	mutable size_t verifiedJoints = 0;
	mutable std::atomic<bool> rejected{false};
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

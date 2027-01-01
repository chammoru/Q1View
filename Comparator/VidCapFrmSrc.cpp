#include "stdafx.h"
#include "VidCapFrmSrc.h"
#include "QImageStr.h"
#include "QCvUtil.h"
#include "QDebug.h"

#include <opencv2/imgproc/imgproc.hpp>

using namespace cv;

VidCapFrmSrc::VidCapFrmSrc(SQPane* pane)
: FrmSrc(pane, true)
, mSrcW(-1)
, mSrcH(-1)
{}

VidCapFrmSrc::~VidCapFrmSrc()
{
	seek.stop();
}

bool VidCapFrmSrc::Open(const CString& filePath, const struct qcsc_info* sortedCscInfo,
	int srcW, int srcH, int dstW, int dstH)
{
	seek.stop();
	if (!q1::openVideoCaptureW(mVidCap, filePath.GetString()))
		return false;

	mSrcW = static_cast<int>(mVidCap.get(cv::CAP_PROP_FRAME_WIDTH));
	mSrcH = static_cast<int>(mVidCap.get(cv::CAP_PROP_FRAME_HEIGHT));
	mDstW = dstW;
	mDstH = dstH;
	mFrames = static_cast<long>(mVidCap.get(CAP_PROP_FRAME_COUNT));
	mFps = mVidCap.get(CAP_PROP_FPS);
	mTimeline.open(filePath.GetString(), mFrames);
	mCountIndexed = mTimeline.indexed();
	if (mCountIndexed) mFrames = mTimeline.count();
	mPath = filePath;
	mResume = -1;
	mNext = 0;
	mFromStart = true;
	mState = State::Read;

	return true;
}

// Starts over with a new capture: it begins with the first frame even if a seek to frame 0 shows another one.
bool VidCapFrmSrc::Reopen()
{
	seek.stop();
	if (!q1::openVideoCaptureW(mVidCap, mPath.GetString())) return false;
	mFrames = max(mFrames, mTimeline.count());
	mResume = -1;
	mNext = 0;
	mFromStart = true;
	mState = State::Read;
	return true;
}

int VidCapFrmSrc::GetFrameNum()
{
	return mFrames;
}

void VidCapFrmSrc::Release()
{
	seek.stop();
	if (IsAvailable())
		mVidCap.release();

	mSrcW = -1;
	mSrcH = -1;
}

bool VidCapFrmSrc::GetResolution(CString& pathName, int* w, int* h)
{
	VideoCapture vidCap;
	if (!q1::openVideoCaptureW(vidCap, pathName.GetString()))
		return false;

	*w = static_cast<int>(vidCap.get(cv::CAP_PROP_FRAME_WIDTH));
	*h = static_cast<int>(vidCap.get(cv::CAP_PROP_FRAME_HEIGHT));
	vidCap.release();

	return true;
}

const struct qcsc_info* VidCapFrmSrc::GetColorSpace(const CString& pathName,
	const struct qcsc_info* sortedCscInfo, bool doResize)
{
	UNREFERENCED_PARAMETER(doResize);

	VideoCapture vidCap;
	if (!q1::openVideoCaptureW(vidCap, pathName.GetString()))
		return NULL;

	vidCap.release();
	return q1::image_find_cs(sortedCscInfo, "bgr888");
}

bool VidCapFrmSrc::IsAvailable()
{
	return mSrcW >= 0;
}

bool VidCapFrmSrc::RequestSeek(long index, bool relative, std::function<void()> notify)
{
	const long next = mState == State::Read ? mNext : -1;
	const bool continuing = relative && seek.pending() >= 0;
	if (!seek.request(mVidCap, mTimeline, index, mFrames, next, relative, std::move(notify))) return false;
	if (continuing && mNext == seek.pending()) return true;
	mNext = seek.pending();
	mState = State::Seek;
	mFromStart = mNext == 0 || (mFromStart && next == mNext);
	return true;
}

bool VidCapFrmSrc::FillSceneBuf(BYTE* origBuf)
{
	Mat dst(mDstH, mDstW, CV_8UC3, origBuf);
	Mat src;
	if (mState == State::Drained) return false;
	if (mState == State::Failed) {
		if (mResume < 0 || mResume >= mFrames) return false;
		mNext = mResume;
		mFromStart = false;
		mState = State::Seek;
	}
	const bool seeking = mState == State::Seek;
	mState = State::Failed;
	const bool seekEnd = seeking && mNext > 0 && mNext == mFrames - 1;
	if (seeking) {
		long estimate = mFrames;
		const bool loaded = seek.pending() >= 0 ? seek.take(src) :
			seekEnd && !mTimeline.indexed() ? q1::readLastVideoFrame(mVidCap, src, estimate) :
			mTimeline.read(mVidCap, src, mNext);
		if (mCountIndexed && !mTimeline.indexed()) {
			// The decoder has just refuted the index. Its frame count could cut off the end of the file.
			mCountIndexed = false;
			if (mTimeline.reported() > 0) mFrames = mTimeline.reported();
			mNext = seekEnd ? mFrames - 1 : min(mNext, mFrames - 1);
		}
		if (!mNext && mTimeline.startUnknown()) mFromStart = false;
		if (!loaded || src.empty()) return false;
	} else {
		if (!mVidCap.grab()) {
			if (mNext > 0) {
				mState = State::Drained;
				if (mFromStart && mNext < mFrames) {
					mFrames = mNext;
					mCountIndexed = false; // counted
				}
			}
			return false;
		}
		if (!mVidCap.retrieve(src) || src.empty()) return false;
	}
	if (src.type() != CV_8UC3) return false;
	if (src.size() != dst.size()) resize(src, dst, dst.size());
	else src.copyTo(dst);
	mState = seekEnd ? State::Drained : State::Read;
	++mNext;
	mResume = mNext;
	return true;
}

long VidCapFrmSrc::GetNextFrameID()
{
	return Failed() && mResume >= 0 ? mResume : mNext;
}

bool VidCapFrmSrc::SetNextFrameID(long frameID)
{
	if (frameID < 0 || (mFrames > 0 && frameID >= mFrames)) return false;
	if (frameID == mNext && mState == State::Read &&
		(mFromStart || frameID != mFrames - 1)) return true;
	mState = State::Seek;
	mFromStart = frameID == 0;
	mNext = frameID;
	return true;
}

bool VidCapFrmSrc::SkipScanFrame()
{
	if (mState != State::Read || !mFromStart || !mVidCap.grab()) return false;
	++mNext;
	return true;
}

double VidCapFrmSrc::GetFps()
{
	return mFps;
}

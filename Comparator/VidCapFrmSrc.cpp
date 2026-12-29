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
}

bool VidCapFrmSrc::Open(const CString& filePath, const struct qcsc_info* sortedCscInfo,
	int srcW, int srcH, int dstW, int dstH)
{
	if (!q1::openVideoCaptureW(mVidCap, filePath.GetString()))
		return false;

	mSrcW = static_cast<int>(mVidCap.get(cv::CAP_PROP_FRAME_WIDTH));
	mSrcH = static_cast<int>(mVidCap.get(cv::CAP_PROP_FRAME_HEIGHT));
	mDstW = dstW;
	mDstH = dstH;
	mFrames = static_cast<long>(mVidCap.get(CAP_PROP_FRAME_COUNT));
	mNext = 0;
	mFromStart = true;
	mSeekEnd = false;

	return true;
}

int VidCapFrmSrc::GetFrameNum()
{
	return mFrames;
}

void VidCapFrmSrc::Release()
{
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
	return  mVidCap.isOpened();
}

bool VidCapFrmSrc::FillSceneBuf(BYTE* origBuf)
{
	Mat dst(mDstH, mDstW, CV_8UC3, origBuf);
	Mat src;
	if (mSeekEnd) {
		mSeekEnd = false;
		long estimate = mFrames;
		if (!q1::readLastVideoFrame(mVidCap, src, estimate)) return false;
		mNext = mFrames - 1;
	} else if (!mVidCap.read(src) || src.empty()) {
		if (mFromStart && mNext > 0 && mNext < mFrames) mFrames = mNext;
		if (!mFromStart) mNext = mFrames;
		return false;
	} else if (!mFromStart && mNext == mFrames - 1) {
		// The pane stops requesting frames at its nominal end. Deliver the actual tail.
		Mat extra;
		while (mVidCap.read(extra)) std::swap(src, extra);
	}
	if (src.type() != CV_8UC3) return false;
	if (src.size() != dst.size()) resize(src, dst, dst.size());
	else src.copyTo(dst);
	++mNext;
	return true;
}

long VidCapFrmSrc::GetNextFrameID()
{
	return mNext;
}

bool VidCapFrmSrc::SetNextFrameID(long frameID)
{
	if (frameID < 0 || (mFrames > 0 && frameID >= mFrames)) return false;
	if (frameID == mNext) return true;
	mSeekEnd = frameID == mFrames - 1;
	if (!mSeekEnd && !mVidCap.set(CAP_PROP_POS_FRAMES, frameID)) return false;
	mFromStart = frameID == 0;
	mNext = frameID;
	return true;
}

double VidCapFrmSrc::GetFps()
{
	return mVidCap.get(cv::CAP_PROP_FPS);
}

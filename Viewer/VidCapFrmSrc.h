#pragma once

#include "FrmSrc.h"

#include <opencv2/core/core.hpp>

#include "QCvUtil.h"
#include "VideoSeekWorker.h"
#include "QDebug.h"
#include "HdrToneMap.h"
#include "VidCapThread.h"
#include "VideoColorInfo.h"
#include "VideoOrientation.h"

#include <algorithm>
#include <cmath>
#include <string>

class VidCapFrmSrc : public FrmSrc {
public:
	VidCapFrmSrc(CViewerDoc *pDoc)
	: FrmSrc(true), mNextFrame(-1), mMetadataRotation(0), mToneMapHlg(false)
	{
		mVidCapThread = new VidCapThread(pDoc->mBufferPool, pDoc->mBufferQueue,
		mVidCap, mToneMapHlg, &pDoc->mPlayFrameID, pDoc->mBgr888Processor);
	}

	virtual ~VidCapFrmSrc()
	{
		Release();
		delete mVidCapThread;
	}

	virtual inline bool Open(CString &filePath)
	{
		mToneMapHlg = ::GetEnvironmentVariableW(
			L"Q1VIEW_DISABLE_HLG_TONE_MAP", nullptr, 0) == 0 &&
			q1::IsBt2020HlgVideo(filePath.GetString());
		if (!q1::openVideoCaptureW(mVidCap, filePath.GetString())) {
			mToneMapHlg = false;
			return false;
		}
		if (mToneMapHlg)
			q1::PrepareOpenCvHlgToSdrLut();
		if (mToneMapHlg)
			LOGINF("%s", "BT.2020 HLG to SDR tone mapping active");
		// Newer OpenCV versions can apply container orientation themselves.
		// Keep decoded pixels in coded orientation because Q1View applies the
		// same metadata through its own rotation pipeline below.
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 5)
		mVidCap.set(cv::CAP_PROP_ORIENTATION_AUTO, 0);
#endif
		
		mNextFrame = 0;
		mMetadataRotation = 0;
		q1::ReadVideoDisplayRotation(filePath.GetString(), mMetadataRotation);

		mFrames = static_cast<long>(mVidCap.get(cv::CAP_PROP_FRAME_COUNT));
		mTimeline.open(filePath.GetString(), mFrames);
		mCountIndexed = mTimeline.indexed();
		if (mCountIndexed) mFrames = mTimeline.count();

		return true;
	}

	virtual inline void ConfigureDoc(CViewerDoc *pDoc)
	{
		const int sourceW = static_cast<int>(mVidCap.get(cv::CAP_PROP_FRAME_WIDTH));
		const int sourceH = static_cast<int>(mVidCap.get(cv::CAP_PROP_FRAME_HEIGHT));
		pDoc->mOrigW = sourceW;
		pDoc->mOrigH = sourceH;
		pDoc->mW = sourceW;
		pDoc->mH = sourceH;
		pDoc->mRot = static_cast<QROTATION>((mMetadataRotation / 90) % QROT_MAX);
		if (pDoc->mRot == QROT_090 || pDoc->mRot == QROT_270)
			QSWAP(pDoc->mW, pDoc->mH);

		pDoc->mColorSpace = QIMAGE_CS_BGR888;
		pDoc->mCsc2Rgb888 = qimage_bgr888_to_bgr888;
		pDoc->mCsLoadInfo = qimage_rgb888_load_info;
		pDoc->mSampleNativePixel = nullptr;

		pDoc->mFps = mVidCap.get(cv::CAP_PROP_FPS);
		pDoc->mHasTimingFps = pDoc->mFps > 0.0 && std::isfinite(pDoc->mFps);
		pDoc->mTimeline = &mTimeline;
		pDoc->mSourceFps = pDoc->mHasTimingFps ? pDoc->mFps : VIEWER_DEF_FPS;
	}

	q1::VideoSeekWorker seek;
	bool startSeek(long id, bool relative, std::function<void()> notify, int direction) {
		const long next = mNextFrame;
		mNextFrame = -1;
		return seek.request(mVidCap, mTimeline, id, mFrames, next, relative, std::move(notify), direction);
	}
	bool needsPosition(long current) const { return mNextFrame != current + 1; }

	virtual inline bool LoadOrigBuf(CViewerDoc *pDoc, BYTE *buf)
	{
		if (seek.pending() >= 0 && (seek.pending() != pDoc->mCurFrameID || !seek.complete()))
			return false;
		const bool seekEnd = pDoc->mCurFrameID == mFrames - 1 && pDoc->mCurFrameID > 0;

		int w = pDoc->mW, h = pDoc->mH;
		if (pDoc->mRot == QROT_090 || pDoc->mRot == QROT_270)
			QSWAP(w, h);

		cv::Mat matTemp(h, w, CV_8UC3, buf, w * (size_t)QIMG_DST_RGB_BYTES);
		long estimate = mFrames;
		long delivered = pDoc->mCurFrameID;
		const bool read = seek.pending() >= 0 ? seek.take(matTemp, &delivered) :
			seekEnd && !mTimeline.indexed() ? q1::readLastVideoFrame(mVidCap, matTemp, estimate) :
			pDoc->mCurFrameID == mNextFrame ? mVidCap.read(matTemp) :
			mTimeline.read(mVidCap, matTemp, pDoc->mCurFrameID);
		if (mCountIndexed && !mTimeline.indexed()) {
			// The decoder has just refuted the index. Its frame count could cut off the end of the file.
			mCountIndexed = false;
			if (mTimeline.reported() > 0) mFrames = mTimeline.reported();
			pDoc->mFrames = mFrames;
			pDoc->mCurFrameID = (std::min)(pDoc->mCurFrameID, mFrames - 1);
		}
		bool ok = read && !matTemp.empty() &&
			matTemp.cols == w && matTemp.rows == h && matTemp.type() == CV_8UC3;
		if (!ok) {
			mNextFrame = -1;
			return false;
		}
		const size_t stride = size_t(w) * QIMG_DST_RGB_BYTES;
		if (matTemp.data != buf || matTemp.step != stride) {
			for (int y = 0; y < h; ++y)
				memcpy(buf + size_t(y) * stride, matTemp.ptr(y), stride);
		}
		if (mToneMapHlg) {
			cv::parallel_for_(cv::Range(0, h), [&](const cv::Range& range) {
				q1::ToneMapOpenCvHlgBgrRows(buf, w, buf, w, w,
					range.start, range.end);
			});
		}

		if (delivered != pDoc->mCurFrameID && mTimeline.indexed()) pDoc->mCurFrameID = delivered;
		if (seekEnd) {
			pDoc->mFrames = mFrames;
			pDoc->mCurFrameID = mFrames - 1;
		}
		mNextFrame = pDoc->mCurFrameID + 1;

		return true;
	}

	virtual inline long CalNumFrame(CViewerDoc *pDoc)
	{
		return mFrames;
	}

	virtual inline bool SetFramePos(CViewerDoc *pDoc, long id)
	{
		// The worker may have read ahead. Reposition lazily on the next load
		// or resume, not when pausing just before another seek.
		if (id != mNextFrame) mNextFrame = -1;
		return id >= 0 && id < mFrames;
	}

	virtual inline bool Play(CViewerDoc *pDoc)
	{
		if (needsPosition(pDoc->mCurFrameID)) return false;
		mNextFrame = -1;
		bool ok = mVidCapThread->setup(pDoc);
		ASSERT(ok);
		if (!ok)
			return false;
		mVidCapThread->run();

		return true;
	}

	virtual bool isVideo() const override { return true; }
	bool EndPlayback(long count) override {
		if (!mVidCapThread->drained()) return false;
		if (count > 0 && count < mFrames) {
			mFrames = count;
			mCountIndexed = false; // counted
		}
		mNextFrame = -1;
		return true;
	}
	virtual bool usesHlgToneMapping() const override { return mToneMapHlg; }

	virtual inline void Stop()
	{
		mVidCapThread->requestExitAndWait();
		mVidCapThread->LogPlaybackTrace();
	}

	virtual inline void Release()
	{
		seek.stop();
		mVidCap.release();
		mNextFrame = -1;
		mMetadataRotation = 0;
		mToneMapHlg = false;
	}

private:
	q1::VideoTimeline mTimeline;
	cv::VideoCapture mVidCap;
	long mNextFrame;
	long mFrames;
	bool mCountIndexed = false; // mFrames comes from the index of mTimeline
	int mMetadataRotation;
	bool mToneMapHlg;
	VidCapThread *mVidCapThread;
};

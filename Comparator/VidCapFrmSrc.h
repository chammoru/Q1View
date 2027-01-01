#pragma once
#include <opencv2/core/core.hpp>
#include <opencv2/highgui/highgui.hpp>
#include "FrmSrc.h"
#include "QCvUtil.h"
#include "VideoSeekWorker.h"

class VidCapFrmSrc : public FrmSrc
{
public:
	VidCapFrmSrc(SQPane* pane);

	virtual ~VidCapFrmSrc();
	virtual bool Open(const CString& filePath, const struct qcsc_info* sortedCscInfo,
		int srcW, int srcH, int dstW, int dstH);
	virtual int GetFrameNum();
	virtual void Release();
	virtual bool GetResolution(CString& pathName, int* w, int* h);
	virtual const struct qcsc_info* GetColorSpace(const CString& pathName,
		const struct qcsc_info* sortedCscInfo, bool doResize);
	virtual bool IsAvailable();
	virtual bool FillSceneBuf(BYTE* origBuf);
	virtual long GetNextFrameID();
	virtual bool SetNextFrameID(long frameID);
	virtual double GetFps();
	bool Drained() const { return mState == State::Drained; }
	bool Failed() const { return mState == State::Failed; }
	bool FromStart() const { return mFromStart; }
	bool OrdinalKnown() const { return mFromStart || mTimeline.indexed(); }
	bool Reopen();
	bool HasUncountedTail() const { return !mFromStart && mState == State::Read; }
	bool SkipScanFrame();
	bool RequestSeek(long index, bool relative, std::function<void()> notify);
	q1::VideoSeekWorker seek;

private:
	enum class State { Read, Seek, Drained, Failed };
	cv::VideoCapture mVidCap;
	q1::VideoTimeline mTimeline;
	long mResume = -1;
	CString mPath;
	long mFrames = 0;
	bool mCountIndexed = false; // mFrames comes from the index of mTimeline
	long mNext = 0;
	double mFps = 0;
	State mState = State::Read;
	bool mFromStart = true;
	int mSrcW, mSrcH, mDstW, mDstH;
};

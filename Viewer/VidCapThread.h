#pragma once

#include <opencv2/core/core.hpp>
#include <opencv2/highgui/highgui.hpp>

#include "FrmProvideThread.h"

class VidCapThread : public FrmProvideThread
{
public:
	VidCapThread(SBufferPool * pBufferPool,
					SSafeCQ<BufferInfo> *pBufferQueue,
					cv::VideoCapture &vidCap,
					bool &toneMapHlg,
					long *pPlayFrameID,
					q1::ImageProcessor *pBgr888Processor);

	virtual ~VidCapThread();

	bool setupDetail(CViewerDoc *pDoc);
	void sendQuitMsg(long frameID);
	bool loadOrigBuf(long frameID, BYTE *buf);
	bool supportsDirectRgbLoad() const { return true; }
	bool supportsDirectRgbLoadWithRotation() const { return mToneMapHlg; }
	bool loadRgbBuf(long frameID, BYTE *buf);
	void cancelFrameReservation(long frameID);
	bool drained() const { return mDrained; }

private:
	bool readFrame(cv::Mat& frame);
	bool mDrained = false;
	cv::VideoCapture &mVidCap;
	bool &mToneMapHlg;
};

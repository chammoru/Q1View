#pragma once
#include <vector>
#include <atomic>
#include <memory>

struct ImageSequence {
	std::vector<CString> files;
	long anchor = 0;
};
#include <opencv2/core/core.hpp>
#include <opencv2/highgui/highgui.hpp>
#include "FrmSrc.h"

class MatFrmSrc : public FrmSrc
{
public:
	MatFrmSrc(SQPane *pane);

	virtual ~MatFrmSrc();
	static bool IsStillImagePath(const CString& pathName);
	static ImageSequence DiscoverSequence(const CString& path, int width, int height,
		const std::shared_ptr<std::atomic_bool>& cancelled);
	void AttachSequence(std::shared_ptr<const ImageSequence> sequence);
	virtual bool Open(const CString& filePath, const struct qcsc_info* sortedCscInfo,
		int srcW, int srcH, int dstW, int dstH);
	virtual int GetFrameNum();
	virtual void Release();
	virtual bool GetResolution(CString &pathName, int* w, int* h);
	virtual const struct qcsc_info* GetColorSpace(const CString &pathName,
		const struct qcsc_info* sortedCscInfo, bool doResize);
	virtual bool IsAvailable();
	virtual bool FillSceneBuf(BYTE* origBuf);
	virtual long GetNextFrameID();
	long DeliveredFrameID() const { return mDeliveredFrameID; }
	virtual bool SetNextFrameID(long frameID);
	virtual double GetFps();

private:

	bool LoadFrame(long id);
	bool AdvanceTo(long startID);

	cv::Mat mOcvMat;
	std::shared_ptr<const ImageSequence> mSequence;
	bool mNextPending = false;
	long mDeliveredFrameID = 0;
	long mCurFrameID;
	int mDstW, mDstH;
};


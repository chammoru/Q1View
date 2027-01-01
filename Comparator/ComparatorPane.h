#pragma once

#include "qimage_cs.h"

class CComparatorView;

#include <opencv2/core/core.hpp>
#include <opencv2/highgui/highgui.hpp>
#include <opencv2/imgproc/imgproc.hpp>

#include <QDebug.h>

#include "FrmSrc.h"
#include "VidCapFrmSrc.h"
#include "MatFrmSrc.h"
#include <future>
#include "RawFrmSrc.h"

struct SQPane
{
	size_t origSceneSize;
	size_t origBufSize;
	BYTE *origBuf;
	QIMAGE_CS colorSpace;
	QIMAGE_CS_INFO_FN csLoadInfo;
	QIMAGE_CSC_FN csc2yuv420;
	BYTE *rgbBuf;
	BYTE *yuv420Buf;
	size_t rgbBufSize;
	size_t yuv420BufSize;
	QIMAGE_CSC_FN csc2rgb888;
	long curFrameID;

	std::vector<FrmSrc*> frmSrcs;
	FrmSrc* frmSrc;
	bool disableImageSequence;
	std::shared_ptr<const ImageSequence> sequence;
	bool rgbValid = false, yuvValid = false;
	bool ordinalKnown = true;
	unsigned videoRevision = 0;

	inline SQPane()
	: origSceneSize(0)
	, origBufSize(0)
	, origBuf(NULL)
	, colorSpace(qcsc_info_table[QIMG_DEF_CS_IDX].cs)
	, csLoadInfo(qcsc_info_table[QIMG_DEF_CS_IDX].cs_load_info)
	, csc2yuv420(NULL)
	, rgbBuf(NULL)
	, yuv420Buf(NULL)
	, rgbBufSize(0)
	, yuv420BufSize(0)
	, csc2rgb888(qcsc_info_table[QIMG_DEF_CS_IDX].csc2rgb888)
	, curFrameID(-1L)
	, frmSrc(NULL)
	, disableImageSequence(false)
	{
		// Try structured sources first. Keep RawFrmSrc last as the fallback
		// for readable byte streams.
		frmSrcs.push_back(new MatFrmSrc(this));
		frmSrcs.push_back(new VidCapFrmSrc(this));
		frmSrcs.push_back(new RawFrmSrc(this));
	}

	inline virtual ~SQPane()
	{
		closeFrmSrcs();

		for (auto it = std::begin(frmSrcs); it != std::end(frmSrcs); it++)
			delete* it;

		if (origBuf)
			delete [] origBuf;

		if (rgbBuf)
			delete [] rgbBuf;

		if (yuv420Buf)
			delete [] yuv420Buf;
	}

	inline void SetColorInfo(const struct qcsc_info * const ci)
	{
		colorSpace = ci->cs;
		csc2rgb888 = ci->csc2rgb888;
		csLoadInfo = ci->cs_load_info;

		if ((ci->cs & QIMAGE_CS_YUV) && ci->csc2yuv420)
			csc2yuv420 = ci->csc2yuv420;
		else
			csc2yuv420 = NULL;
	}

	void OpenFrmSrc(const CString &pathName, struct qcsc_info* sortedCscInfo,
		int srcW, int srcH, int dstW, int dstH)
	{
		closeFrmSrcs();

		auto it = std::begin(frmSrcs);
		curFrameID = -1;
		for (; it != std::end(frmSrcs); it++) {
			bool ok = (*it)->Open(pathName, sortedCscInfo, srcW, srcH, dstW, dstH);
			if (ok) {
				frmSrc = *it;
				break;
			}
		}
		ASSERT(it != std::end(frmSrcs));
	}

	void closeFrmSrcs() {
		for (auto it = std::begin(frmSrcs); it != std::end(frmSrcs); it++) {
			if ((*it)->IsAvailable())
				(*it)->Release();
		}
		frmSrc = NULL;
	}

	inline bool GetResolution(CString &pathName, int* w, int* h) {
		for (auto it = std::begin(frmSrcs); it != std::end(frmSrcs); it++) {
			bool ok = (*it)->GetResolution(pathName, w, h);
			if (ok) {
				return true;
			}
		}

		return false;
	}

	inline const struct qcsc_info* GetColorSpace(CString &pathName,
			struct qcsc_info* sortedCscInfo, bool doResize) {
		for (auto it = std::begin(frmSrcs); it != std::end(frmSrcs); it++) {
			const qcsc_info* ci = (*it)->GetColorSpace(pathName, sortedCscInfo, doResize);
			if (ci != NULL)
				return ci;
		}

		return NULL;
	}

	inline bool isAvail() const
	{
		return frmSrc && frmSrc->IsAvailable();
	}

	inline bool FillSceneBuf(BYTE* origBuf) {
		if (!isAvail()) return false;
		long candidateCurFrameID = frmSrc->GetNextFrameID();
		bool ok = frmSrc->FillSceneBuf(origBuf);
		if (ok) {
			rgbValid = yuvValid = false;
			auto* video = dynamic_cast<VidCapFrmSrc*>(frmSrc);
			ordinalKnown = !video || video->OrdinalKnown();
			if (video) ++videoRevision;
			// Lazy still-image advance can skip missing files or retain the anchor.
			auto* image = dynamic_cast<MatFrmSrc*>(frmSrc);
			// A video can give up its index during a read, which changes the number of its last frame.
			curFrameID = image ? image->DeliveredFrameID() : video ? video->GetNextFrameID() - 1 : candidateCurFrameID;
		}
		return ok;
	}

	// Scans can skip cached ranges. Walk those gaps in decode order so a
	// timestamp seek never populates an ordinal-indexed metric cache.
	template<class Cancelled>
	bool ReadScanFrame(long index, Cancelled cancelled) {
		if (!isAvail()) return false;
		if (auto* video = dynamic_cast<VidCapFrmSrc*>(frmSrc)) {
			if (video->GetNextFrameID() > index || !video->FromStart() || video->Drained() || video->Failed()) {
				if (!video->SetNextFrameID(0) || !FillSceneBuf(origBuf)) return false;
				if (!video->FromStart() && (!video->Reopen() || !FillSceneBuf(origBuf))) return false;
				if (!index) return true;
			}
			while (video->GetNextFrameID() < index)
				if (cancelled() || !video->SkipScanFrame()) return false;
		}
		return frmSrc->SetNextFrameID(index) && FillSceneBuf(origBuf);
	}
};

struct ComparatorPane : public SQPane
{
	CString pathName;
	int bufOffset2, bufOffset3;
	CComparatorView *pView;
	int srcW, srcH;

	long frames;
	std::future<ImageSequence> discovery;
	std::shared_ptr<std::atomic_bool> cancelDiscovery;

	void ResetSequence()
	{
		if (cancelDiscovery) *cancelDiscovery = true;
		cancelDiscovery.reset();
		discovery = {};
		sequence.reset();
	}

	inline virtual ~ComparatorPane()
	{
		ResetSequence();
	}

	inline ComparatorPane()
	: pathName(_T(""))
	, bufOffset2(0)
	, bufOffset3(0)
	, pView(NULL)
	, srcW(0), srcH(0)
	, frames(0)
	{
	}

	void OpenFrmSrc(struct qcsc_info* sortedCscInfo, int dstW, int dstH)
	{
		ResetSequence();
		SQPane::OpenFrmSrc(pathName, sortedCscInfo, srcW, srcH, dstW, dstH);
		frames = frmSrc ? QMAX(frmSrc->GetFrameNum(), 1) : 0;
	}

	inline void Release()
	{
		ResetSequence();
		closeFrmSrcs();
		frames = 0;
		curFrameID = -1;
		disableImageSequence = false;
		pathName.Empty();
	}

	inline long GetNextFrameID()
	{
		if (frmSrc)
			return frmSrc->GetNextFrameID();

		return 0L;
	}

	inline bool SetNextFrameID(long nextFrameID)
	{
		if (frmSrc) {
			if (nextFrameID >= 0 && nextFrameID < frames) {
				return frmSrc->SetNextFrameID(nextFrameID);
			} else {
				frmSrc->SetNextFrameID(curFrameID); // repeat current frame
			}
		}

		return false;
	}

	inline double GetFps()
	{
		return frmSrc ? frmSrc->GetFps() : 0;
	}
};

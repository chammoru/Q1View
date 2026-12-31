#pragma once

#include "SThread.h"
#include "qimage_cs.h"
#include "LpipsEngine.h"

#include <memory>
struct ImageSequence;
class CComparatorDoc;
class FileScanThread;

class LpipsScanThread : public SThread
{
public:
	LpipsScanThread(CComparatorDoc* doc, FileScanThread* baseScanner, int metricIdx);
	virtual ~LpipsScanThread();

	// Also ends the inference in flight, so that joining does not wait for it.
	virtual void requestExit() override;

	// Exposes SThread's protected running flag so the Doc/MainFrame can tell
	// whether the lazy scan is still in progress.
	bool isRunning() const { return SThread::isRunning(); }

protected:
	virtual bool threadLoop() override;

private:
	struct PaneSnapshot
	{
		CString pathName;
		int srcW;
		int srcH;
		size_t origSceneSize;
		QIMAGE_CS colorSpace;
		QIMAGE_CS_INFO_FN csLoadInfo;
		QIMAGE_CSC_FN csc2yuv420;
		QIMAGE_CSC_FN csc2rgb888;
		std::shared_ptr<const ImageSequence> sequence;
		bool available;
	};

	CComparatorDoc* m_doc;
	FileScanThread* m_baseScanner;
	int m_metricIdx;
	HWND m_hMainWnd;
	int m_w;
	int m_h;
	int m_frames;
	PaneSnapshot m_pane[4];
	int m_pairFrames[3];
	unsigned m_generation[3];
	LpipsCancelToken m_cancelToken; // This object runs once: every scan creates a new thread object.
};

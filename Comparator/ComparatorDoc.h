
// ComparatorDoc.h : interface of the CComparatorDoc class
//


#pragma once
#include "../QCommon/inc/QDiscoveryWorkers.h"
#include <functional>

#include "afx.h"

#include "ComparatorPane.h"
#include "ComparisonResults.h"

#define CANVAS_DEF_W          352
#define CANVAS_DEF_H          288
#define CONTROLS_H_GUESSED    21  // QMENUITEM_IN_MARGIN_H + alpha, in CComparatorView::OnCreate()
#define PANE_DEF_W            CANVAS_DEF_W
#define PANE_DEF_H            (CANVAS_DEF_H + CONTROLS_H_GUESSED)
#define MIN_SIDE              10
#define COMPARER_DEF_FPS      30.0
#define FPS_ADJUSTMENT        7
#define COMPARER_DEF_VIEWS    2

class CComparatorDoc;
class FileScanThread;
class LpipsScanThread;
struct IFrmCmpStrategy;
class YuvFrmCmpStrategy;
class RgbFrmCmpStrategy;
struct SQPane;
class CComparatorView;
class CPosInfoView;
class CFrmsInfoView;
class CFrmInfoView;

class CComparatorDoc : public CDocument
{
protected: // create from serialization only
	CComparatorDoc();
	DECLARE_DYNCREATE(CComparatorDoc)

// Attributes
public:
	enum PANE_ID
	{
		IMG_VIEW_1,
		IMG_VIEW_2,
		IMG_VIEW_3,
		IMG_VIEW_4,
		IMG_VIEW_MAX,
	};

	ComparatorPane *mPane;
	q1view::DiscoveryWorkers mSequenceWorkers;
#ifdef Q1VIEW_COMPARER_TESTS
	std::function<void(const std::atomic_bool&)> discoveryProbe;
#endif

	float mD, mN;
	int mW, mH;
	int mWDst, mHDst;
	float mXInitOff, mYInitOff;
	float mXOff, mYOff;

	struct qcsc_info *mSortedCscInfo;
	BITMAPINFO mBmi;

	CString mFrmState;
	CPosInfoView *mPosInfoView;
	CFrmsInfoView *mFrmsInfoView;
	CFrmInfoView *mFrmInfoView;
	int mMaxFrames, mMinFrames;
	FileScanThread *mFileScanThread;
	LpipsScanThread *mLpipsScanThread;
	class FileChangeNotiThread *mFileChangeNotiThreads[IMG_VIEW_MAX];
	IFrmCmpStrategy *mFrmCmpStrategy;
	YuvFrmCmpStrategy *mYuvCompare;
	RgbFrmCmpStrategy *mRgbCompare;
	IFrmCmpStrategy* mPairStrategies[3] = {};
	PairCurrentResult mPairResults[3];
	int mActiveTarget = 1;
	bool mBatchOpening = false;
	unsigned long long mCurrentRequest = 0;
	unsigned long long mCurrentPairRequests[3] = {};
	CString mCurrentSignature[3];
	long mRequestedFrame = -1;
	CString mPendingFile;
	bool mIsPlaying;
	float mPreN;
	int mPreMaxL;
	int mNnOffsetBufSize;
	qu16 *mNnOffsetBuf;
	qu8 *mNnOffsetYBorderFlag, *mNnOffsetXBorderFlag;
	bool mHexMode;
	const CString mRgbHex;
	const CString mRgbDec;
	CString mRgbFormat;
	double mFps;
	bool mInterpol;
	bool mDiffRes;
	bool mDiffOverlay;
	bool mShowCursorCoord;
	CComparatorView *mCursorView;
	int mCursorX, mCursorY;

	// Synchronized selection rectangle (issue #74). Stored in the shared mW x mH
	// source-canvas space so both panes re-project it through their own zoom/pan
	// transform and stay in sync while zooming, panning, or resizing. mSelStart /
	// mSelCur are inclusive source-pixel corners; the rectangle is their
	// normalized span.
	bool mSelMode;       // 'S' toggles: left-drag selects instead of panning
	bool mSelecting;     // a selection drag is in progress
	bool mHasSelection;  // a committed rectangle exists
	CPoint mSelStart;    // drag anchor, source-pixel coords
	CPoint mSelCur;      // drag current / committed opposite corner

	// Normalized, image-clamped selection rectangle in source-pixel coords
	// (inclusive [l..r] x [t..b]). Returns false when there is no usable
	// selection. Backs the region/crop metrics (issue #74).
	bool GetSelectionRect(int &l, int &t, int &r, int &b) const;

// Operations
public:
	void ProcessDocument(ComparatorPane *pane);
	void LoadSourceImage(ComparatorPane *pane);
	bool ReadSource4View(ComparatorPane *pane);
	void ReloadPane(int paneIdx);
	bool IsRGBCompare(const SQPane *paneA, const SQPane *paneB) const;
	void RefleshPaneImages(ComparatorPane *pane, bool settingChanged);
	void StopAnalysis();
	bool PollSequences();
	void RebuildComparisons(unsigned changedSlots = 0xf);
	void CloseSource(int slot);
	std::vector<int> ComparisonTargets() const;
	std::vector<int> TimelineSources() const;
	int PairFrames(int target) const;
	IFrmCmpStrategy* PairStrategy(int target) const;
	CString PairTitle(int target) const;
	void SelectComparison(int target);
	inline ComparatorPane* GetOppositePane(ComparatorPane* pane) {
		return pane == mPane ? mPane + mActiveTarget : mPane;
	}
	std::vector<ComparatorPane*> GetOtherPanes(ComparatorPane* pane);
	void KillPlayTimer();
	void TogglePlay();
	bool OffsetScenes(long offset);
	void MarkImgViewProcessing();
	bool CheckImgViewProcessing();
	bool SetScenes(long frameID);
	void SetScene(long frameID, ComparatorPane* pane, bool& updated, bool relative = false);
	bool NextScenes();
	bool HasPendingSeek() const;
	bool PollVideoSeeks();
	void setDstSize();
	void ResetViewToFit();
	bool isFixedResolution();
	BOOL OpenMultiFiles(const std::vector<CString>& filenames);
	void SelectMetric(int metricIdx);
	void UpdateCurrentMetricState(int metricIdx);
	void RefreshSelectionMetric();
	bool IsLpipsScanRunning() const;
	void StopLpipsScanThread();

// Overrides
public:
	virtual BOOL OnNewDocument();
	virtual void Serialize(CArchive& ar);

// Implementation
public:
	virtual ~CComparatorDoc();
#ifdef _DEBUG
	virtual void AssertValid() const;
	virtual void Dump(CDumpContext& dc) const;
#endif

protected:

// Generated message map functions
protected:
	DECLARE_MESSAGE_MAP()
public:
	void ViewOnMouseWheel(short zDelta, int wCanvas, int hCanvas);
	void ToggleSelectionMode();
	afx_msg void OnUpdateSelectionMode(CCmdUI *command);
	virtual BOOL OnOpenDocument(LPCTSTR lpszPathName);
};


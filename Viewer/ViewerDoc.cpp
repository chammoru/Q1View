// ViewerDoc.cpp : implementation of the CViewerDoc class
//

#include "stdafx.h"
#include "Viewer.h"
#include "MainFrm.h"

#include "ViewerDoc.h"
#include "ViewerView.h"

#include <cstring>
#include <QImageStr.h>
#include "QCommon.h"

#include "VidCapFrmSrc.h"
#include "MatFrmSrc.h"
#include "RawFrmSrc.h"
#include "ViewerCmn.h"

#include "QOcv.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

using namespace std;

// CViewerDoc

IMPLEMENT_DYNCREATE(CViewerDoc, CDocument)

BEGIN_MESSAGE_MAP(CViewerDoc, CDocument)
END_MESSAGE_MAP()

CViewerDoc::CViewerDoc()
: mDocState(DOC_JUSTLOAD)
, mPathName("")
, mCurFrameID(0L)
, mFrames(0)
, mW(q1view::ViewerDefaultImageWidth)
, mH(q1view::ViewerDefaultImageHeight)
, mRot(QROT_000)
, mOrigW(-1)
, mOrigH(-1)
, mOrigBuf(NULL)
, mOrigBufSize(0)
, mOrigSceneSize(0)
, mBufOffset2(0)
, mBufOffset3(0)
, mBufferPool(new SBufferPool(NUM_BUFFER_POOL))
, mBufferQueue(new SSafeCQ<BufferInfo>(NUM_BUFFER_QUEUE))
, mFps(VIEWER_DEF_FPS)
, mHasTimingFps(false)
, mTimeline(nullptr)
, mSourceFps(VIEWER_DEF_FPS)
, mColorSpace(qcsc_info_table[QIMG_DEF_CS_IDX].cs)
, mCsc2Rgb888(qcsc_info_table[QIMG_DEF_CS_IDX].csc2rgb888)
, mCsLoadInfo(qcsc_info_table[QIMG_DEF_CS_IDX].cs_load_info)
, mSampleNativePixel(qcsc_info_table[QIMG_DEF_CS_IDX].sample_native_pixel)
, mPendingExplicitOpen(false)
, mAutoplayAfterPresent(false)
, mAutoplayMessagePending(false)
, mOpenGeneration(0)
, mFrmSrc(NULL)
, mBgr888Processor(NULL)
, mFileChangeNotiThread(new FileChangeNotiThread)
, mLoadLayout(LOAD_RESIZE_WINDOW)
{
	mSortedCscInfo =
		static_cast<struct qcsc_info *>(malloc(sizeof(qcsc_info_table)));
	ASSERT(mSortedCscInfo != NULL);

	q1::image_sort_cs(mSortedCscInfo);

	// Optional post-processing hook for BGR input.
	// mBgr888Processor = new SomeDetector;

	// Try structured sources first. Keep RawFrmSrc last: it is the fallback
	// for any readable byte stream.
	mFrmSrcs.push_back(new MatFrmSrc(this));
	mFrmSrcs.push_back(new VidCapFrmSrc(this));
	mFrmSrcs.push_back(new RawFrmSrc(this));
}

CViewerDoc::~CViewerDoc()
{
	for (auto it = std::begin(mFrmSrcs); it != std::end(mFrmSrcs); it++)
		delete *it;

	if (mBgr888Processor)
		delete mBgr888Processor;

	free(mSortedCscInfo);

	delete mBufferQueue;
	delete mBufferPool;

	if (mOrigBuf)
		delete [] mOrigBuf;

	delete mFileChangeNotiThread;
}

BOOL CViewerDoc::OnNewDocument()
{
	if (!CDocument::OnNewDocument())
		return FALSE;

	mPathName.Empty();
	mPendingExplicitOpen = false;
	mAutoplayAfterPresent = false;
	mAutoplayMessagePending = false;
	++mOpenGeneration;

	return TRUE;
}

void CViewerDoc::Rotate90()
{
	if (mOrigW > 0 && mOrigH > 0) {
		mW = mOrigW;
		mH = mOrigH;
	} else {
		mOrigW = mW;
		mOrigH = mH;
	}

	mRot = QROTATION((mRot + 1) % QROT_MAX);
	if (mRot == QROT_090 || mRot == QROT_270)
		QSWAP(mW, mH);

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	pMainFrm->RefreshView();
	pMainFrm->UpdateResolutionLabel(mW, mH);
	pMainFrm->CheckResolutionRadio(mW, mH);
	pMainFrm->DrawMenuBar();
}

const q1::VideoTimeline *CViewerDoc::GetTimeline() const
{
	return mTimeline && mTimeline->indexed() ? mTimeline : nullptr;
}

double CViewerDoc::GetFrameSeconds(long frameID) const
{
	if (const auto *timeline = GetTimeline())
		return timeline->seconds(frameID);
	return mHasTimingFps && mFps > 0.0 && std::isfinite(mFps) ? frameID / mFps : -1.0;
}

bool CViewerDoc::QueueSource2View()
{
	if (!mFrmSrc) return false;
	int h = mH, w = mW;
	if (mRot == QROT_090 || mRot == QROT_270)
		QSWAP(h, w);

	BYTE *RGB = mBufferPool->checkout();
	if (RGB == NULL)
		return false;

	// mOrigBuf may not be DWORD-aligned
	bool ok = mFrmSrc->LoadOrigBuf(this, mOrigBuf);
	if (!ok) {
		mBufferPool->turn_back(RGB);
		return false;
	}

	BufferInfo bi = PostProcess(mColorSpace, mBgr888Processor, w, h,
		mOrigBuf, RGB, mBufOffset2, mBufOffset3, mRot, mCsc2Rgb888, mCurFrameID);

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	CViewerView *pView = static_cast<CViewerView *>(pMainFrm->GetActiveView());
	SSafeCQ<BufferInfo> *newBuffer1Q = pView->mNewRgbBufferInfoQ;
	// The UI also consumes this single-slot queue. Never wait for our own paint.
	BufferInfo stale = {};
	if (newBuffer1Q->try_pop(stale) && stale.addr)
		mBufferPool->turn_back(stale.addr);
	newBuffer1Q->push(bi);

	return true;
}

bool CViewerDoc::RefreshNativePixelSource()
{
	if (mSampleNativePixel == nullptr || mFrmSrc == nullptr)
		return false;

	return mFrmSrc->LoadOrigBuf(this, mOrigBuf);
}

static inline void GetScreenSize(CMainFrame *pMainFrm, int &wScreen, int &hScreen)
{
	HMONITOR hmon = MonitorFromWindow(pMainFrm->m_hWnd, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi;
	mi.cbSize = sizeof(MONITORINFO);
	BOOL OK = ::GetMonitorInfo(hmon, &mi);
	QASSERT(OK);

	RECT &rcMon = mi.rcMonitor;
	wScreen = rcMon.right - rcMon.left;
	hScreen = rcMon.bottom - rcMon.top;
}

static inline void GetBezelSize(CMainFrame *pMainFrm, int &wBezel, int &hBezel)
{
	CRect wndRect, cntRect;

	pMainFrm->GetWindowRect(wndRect);
	pMainFrm->GetClientRect(cntRect);

	wBezel = wndRect.Width() - cntRect.Width();
	hBezel = wndRect.Height() - cntRect.Height();
}

void CViewerDoc::LoadSourceImage(LoadLayout layout)
{
	if (!mFrmSrc) return;
	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	CViewerView *pView = static_cast<CViewerView *>(pMainFrm->GetActiveView());

	mBufferPool->disable();
	mBufferQueue->destroy();

	pView->KillPlayTimer();
	pView->mAudioPlayer.Close();
	pView->mSelRegions.clear();

	int w = mW, h = mH;
	if (mRot == QROT_090 || mRot == QROT_270)
		QSWAP(w, h);

	mOrigSceneSize = mCsLoadInfo(w, h, &mBufOffset2, &mBufOffset3);
	if (mOrigBufSize < mOrigSceneSize) {
		if (mOrigBuf)
			delete [] mOrigBuf;

		mOrigBufSize = mOrigSceneSize;
		mOrigBuf = new BYTE[mOrigBufSize];
	}

	mFrmSrc->SetFramePos(this, 0);
	mFrames = mFrmSrc->CalNumFrame(this);

	mCurFrameID = 0;

	// The width must be DWORD aligned.
	// Also, do ROUNDUP_DWORD even for height for the rotations of 90 and 270
	size_t rgbBufSize = ROUNDUP_DWORD(mW) * ROUNDUP_DWORD(mH) * QIMG_DST_RGB_BYTES;
	mBufferPool->setup(rgbBufSize);

	mBufferQueue->init();
	// Preserve the prior zoom/pan only when reloading the same file in place;
	// fresh opens and folder navigation start the view from a clean state.
	pView->Initialize(mFrames, ROUNDUP_DWORD(mW), mW, mH,
		layout == LOAD_PRESERVE_VIEW);

	QueueSource2View();

	if (layout == LOAD_RESIZE_WINDOW) {
		int wScreen = 0;
		int hScreen = 0;
		GetScreenSize(pMainFrm, wScreen, hScreen);

		int wBezel = 0;
		int hBezel = 0;
		GetBezelSize(pMainFrm, wBezel, hBezel);

		if (mW + wBezel > wScreen || mH + hBezel + pView->mHProgress > hScreen) {
			if (!pMainFrm->IsZoomed()) {
				pMainFrm->SendMessage(WM_SYSCOMMAND, SC_MAXIMIZE,
					(LPARAM)pMainFrm->GetSafeHwnd());
			}

			CPoint pt;
			GetCursorPos(&pt);
			pView->ChangeZoom(-WHEEL_DELTA, pt);
		} else {
			// QueueSource2View can take long enough for the client size to change.
			// Resize after queuing and before OnDraw reads the current client size.
			pView->AdjustWindowSize();
		}
	} else if (layout == LOAD_FIT_TO_WINDOW) {
		// Folder navigation keeps the current window size and fits the new
		// image into the existing viewport, so the frame no longer jumps
		// around when stepping through differently sized images (issue #69).
		pView->FitToWindow();
	}

	mDocState = DOC_NEWIMAGE;
}

// CViewerDoc serialization

void CViewerDoc::Serialize(CArchive& ar)
{
	if (ar.IsStoring())
	{
	}
	else
	{
	}
}

int CViewerDoc::QueueScene(int frameID)
{
	long previousFrameID = mCurFrameID;
	mCurFrameID = frameID;

	if (!QueueSource2View()) {
		mCurFrameID = previousFrameID;
		return -1;
	}

	return mCurFrameID;
}

int CViewerDoc::SeekScene(int frameID)
{
	if (frameID >= mFrames || frameID < 0) {
		LOGWRN("out of bound");
		return -1;
	}

	return QueueScene(frameID);
}

int CViewerDoc::NextScene()
{
	if (mCurFrameID >= mFrames - 1) {
		LOGWRN("already end");
		return -1;
	}

	return QueueScene(mCurFrameID + 1);
}

int CViewerDoc::PrevScene()
{
	if (mCurFrameID == 0) {
		LOGWRN("already first");
		return -1;
	}

	return QueueScene(mCurFrameID - 1);
}

int CViewerDoc::FirstScene()
{
	return QueueScene(0);
}

int CViewerDoc::LastScene()
{
	return QueueScene(mFrames - 1);
}

#ifdef _DEBUG
void CViewerDoc::AssertValid() const
{
	CDocument::AssertValid();
}

void CViewerDoc::Dump(CDumpContext& dc) const
{
	CDocument::Dump(dc);
}
#endif //_DEBUG

void CViewerDoc::UpdateMenu()
{
	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	CViewerView *pView = static_cast<CViewerView *>(pMainFrm->GetActiveView());

	pMainFrm->UpdateResolutionLabel(mW, mH);
	pMainFrm->CheckResolutionRadio(mW, mH);

	const char *cs_name = q1::image_find_cs_name(mSortedCscInfo, mColorSpace);
	if (cs_name) {
		CString str = CA2W(cs_name);
		pMainFrm->UpdateCsLabel(str.MakeUpper());
		pMainFrm->CheckCsRadio(mColorSpace);
	}

	pMainFrm->UpdateFpsLabel(mFps);
	pMainFrm->CheckFpsRadio(mFps);
	pMainFrm->UpdateMagnication(pView->mN, pView->mWDst, pView->mHDst);
	// Source labels change together on open, not on every zoom/status update.
	pMainFrm->DrawMenuBar();
}

// CViewerDoc commands
BOOL CViewerDoc::OnOpenDocument(LPCTSTR lpszPathName)
{
	return OpenDocumentImpl(lpszPathName, theApp.IsExplicitFileOpenInProgress());
}

BOOL CViewerDoc::OpenNavigatedDocument(LPCTSTR path)
{
	// User file movement is an explicit open for autoplay, but must not
	// reinitialize or reactivate the entire MFC frame via the document manager.
	return OpenDocumentImpl(path, true);
}

BOOL CViewerDoc::OpenDocumentImpl(LPCTSTR lpszPathName, bool explicitOpen)
{
	mAutoplayAfterPresent = false;
	mAutoplayMessagePending = false;
	++mOpenGeneration;

	CString pathName = lpszPathName;
	pathName.Replace(_T('/'), _T('\\'));

	if (mPathName != pathName) {
		if (!CDocument::OnOpenDocument(pathName))
			return FALSE;
	}

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	if (pMainFrm == NULL) {
		// Command-line open can reach here before the SDI frame/view exists.
		// Defer the real open until CMainFrame::ActivateFrame().
		mPendingFile = pathName;
		mPendingExplicitOpen = explicitOpen;
		::CoInitialize(NULL);
		return TRUE;
	}

	explicitOpen = explicitOpen || mPendingExplicitOpen;
	mPendingExplicitOpen = false;

	// A one-file drag/drop reuses this SDI document. Quiesce playback before
	// releasing the current decoder: VidCapThread may otherwise still be inside
	// VideoCapture::read() while Release() destroys the same capture object.
	// Destroying the queues first also wakes workers blocked on a full queue or
	// an unavailable output buffer, allowing KillPlayTimer() to join them.
	CViewerView *pView = static_cast<CViewerView *>(pMainFrm->GetActiveView());
	if (mFrmSrc) {
		mBufferPool->disable();
		mBufferQueue->destroy();
		pView->KillPlayTimer();
		pView->mAudioPlayer.Close();
	}

	mPathName = pathName;
	mPurePathName = mPathName.Left(mPathName.ReverseFind('\\') + 1);
	mPurePathRegex = mPurePathName + _T("*");
	mRot = QROT_000;

	if (mFrmSrc)
		mFrmSrc->Release();

	// Y4M contains raw pixel payloads plus frame markers. Prefer the indexed
	// RAW reader so interpretation controls stay editable, regardless of suffix.
	const size_t preferred = q1view::HasY4mSignature(mPathName) ? mFrmSrcs.size() - 1 : 0;
	size_t attempted = 0;
	for (; attempted < mFrmSrcs.size(); ++attempted) {
		auto* source = mFrmSrcs[(preferred + attempted) % mFrmSrcs.size()];
		bool ok = source->Open(mPathName);
		if (ok) {
			mFrmSrc = source;
			break;
		}
	}
	// If this fires, even the raw fallback could not open the file.
	ASSERT(attempted != mFrmSrcs.size());
	if (attempted == mFrmSrcs.size()) {
		AfxMessageBox(_T("Unsupported or unreadable file."));
		return FALSE;
	}

	mFileChangeNotiThread->fire(pMainFrm, mPathName);

	mOrigW = mOrigH = -1;
	mTimeline = nullptr;
	mFrmSrc->ConfigureDoc(this);
	LoadSourceImage(mLoadLayout);
	// The actual frame count is known only after loading. Raw byte streams are
	// playable sequences too; decoded stills and internal reloads remain paused.
	mAutoplayAfterPresent = explicitOpen && mFrames > 1 &&
		(mFrmSrc->isVideo() || !mFrmSrc->isFixed()) && theApp.IsVideoAutoplayEnabled();
	if (mAutoplayAfterPresent) pView->Invalidate(FALSE);

	UpdateMenu();

	return TRUE;
}

BOOL CViewerDoc::ReloadDocument()
{
	if (mPathName.IsEmpty()) return FALSE;
	LoadLayout prevLayout = mLoadLayout;
	mLoadLayout = LOAD_PRESERVE_VIEW;
	BOOL ok = OnOpenDocument(mPathName);
	mLoadLayout = prevLayout;

	return ok;
}

FrmSrc* CViewerDoc::SuspendMediaForRecycle()
{
	FrmSrc* source = mFrmSrc;
	mFileChangeNotiThread->Stop();
	mAutoplayAfterPresent = mAutoplayMessagePending = mPendingExplicitOpen = false;
	mPendingFile.Empty();
	++mOpenGeneration;
	mBufferPool->disable();
	mBufferQueue->destroy();
	auto* frame = static_cast<CMainFrame*>(AfxGetMainWnd());
	auto* view = static_cast<CViewerView*>(frame->GetActiveView());
	view->KillPlayTimer();
	view->mAudioPlayer.Close();
	for (auto* candidate : mFrmSrcs) { candidate->Stop(); candidate->Release(); }
	mFrmSrc = nullptr;
	// Discard unpublished frames only after all producers have stopped. The
	// stable RGB buffer remains allocated and visible throughout the Shell call.
	view->mNewRgbBufferInfoQ->init();
	return source;
}

bool CViewerDoc::ResumeMediaAfterRecycle(FrmSrc* source, bool resumePlayback)
{
	if (!source || !source->Open(mPathName)) {
		CloseMediaForRecycle();
		return false;
	}
	mFrmSrc = source;
	auto* frame = static_cast<CMainFrame*>(AfxGetMainWnd());
	auto* view = static_cast<CViewerView*>(frame->GetActiveView());
	// Reuse the existing document interpretation, rotation, ROI and view state;
	// a failed deletion is not a new file-open or an autoplay preference change.
	mBufferPool->enable(view->mStableRgbBufferInfo.addr);
	mBufferQueue->init();
	if (view->mStableRgbBufferInfo.addr) {
		if (mFrames > 1) source->SetFramePos(this, mCurFrameID + 1);
	} else if (!QueueSource2View()) {
		CloseMediaForRecycle();
		return false;
	}
	mFileChangeNotiThread->fire(frame, mPathName);
	// This restores an existing playback intent, even when automatic playback
	// for newly opened files is disabled. Do not route it through autoplay.
	if (resumePlayback && mFrames > 1 && mCurFrameID < mFrames - 1)
		view->SetPlayTimer(this);
	view->Invalidate(FALSE);
	return true;
}

void CViewerDoc::CloseMediaForRecycle()
{
	SuspendMediaForRecycle();
	auto* frame = static_cast<CMainFrame*>(AfxGetMainWnd());
	auto* view = static_cast<CViewerView*>(frame->GetActiveView());
	mFrames = mCurFrameID = 0;
	mDocState = DOC_JUSTLOAD;
	mPathName.Empty();
	mPurePathName.Empty();
	mPurePathRegex.Empty();
	m_strPathName.Empty();
	SetTitle(_T("Viewer"));
	view->mSelRegions.clear();
	view->Initialize(0, ROUNDUP_DWORD(mW), mW, mH);
	frame->UpdateViewerStatus();
	view->Invalidate(FALSE);
}

static BOOL OpenCfileForWriting(const wstring &pathName, CFile &wFile)
{
	CFileException e;
	BOOL ok = wFile.Open(CString(pathName.c_str()),
		CFile::modeWrite | CFile::modeCreate | CFile::shareDenyNone | CFile::typeBinary, &e);
	if (!ok) {
		e.ReportError();
		return FALSE;
	}

	return TRUE;
}

static string NarrowAscii(const wstring &text)
{
	string narrow;
	narrow.reserve(text.size());
	for (wchar_t ch : text)
		narrow.push_back(static_cast<char>(ch));
	return narrow;
}

static BOOL WriteBgr888(const wstring &pathName, const cv::Mat &roi)
{
	CFile wFile;
	BOOL ok = OpenCfileForWriting(pathName, wFile);
	if (!ok) {
		LOGERR("failed to open output file");
		return FALSE;
	}
	const uchar *buf = roi.ptr<uchar>(0);
	for (int i = 0; i < roi.rows; i++) {
		wFile.Write(buf, UINT(roi.cols * QIMG_DST_RGB_BYTES));
		buf += ROUNDUP_DWORD(roi.cols) * QIMG_DST_RGB_BYTES;
	}

	return TRUE;
}

static BOOL WriteRgba8888(const wstring& pathName, const cv::Mat& roi)
{
	CFile wFile;
	BOOL ok = OpenCfileForWriting(pathName, wFile);
	if (!ok) {
		LOGERR("failed to open output file");
		return FALSE;
	}

	cv::Mat rgba(roi.size(), CV_8UC4);
	cv::cvtColor(roi, rgba, cv::COLOR_BGR2RGBA);

	const uchar* buf = rgba.ptr<uchar>(0);
	for (int i = 0; i < roi.rows; i++) {
		wFile.Write(buf, UINT(roi.cols * rgba.channels()));
		buf += ROUNDUP_DWORD(roi.cols) * rgba.channels();
	}

	return TRUE;
}

static BOOL WriteNv21(const wstring &pathName, const cv::Mat &roi)
{
	int ySize = roi.cols * roi.rows;
	int vuSize = ROUNDUP_EVEN(roi.cols) * ((roi.rows + 1) >> 1);
	qu32 nv21Size = ySize + vuSize;
	vector<qu8> nv21(nv21Size);
	qimage_bgr888_to_nv21(roi.data, &nv21[0], NULL, &nv21[ySize], ROUNDUP_DWORD(roi.cols),
		roi.cols, roi.rows);
	CFile wFile;
	BOOL ok = OpenCfileForWriting(pathName, wFile);
	if (!ok) {
		LOGERR("failed to open output file");
		return FALSE;
	}
	wFile.Write(&nv21[0], nv21Size);
	return TRUE;
}

static BOOL WriteYuv420(const wstring &pathName, const cv::Mat &roi)
{
	int ySize = roi.cols * roi.rows;
	int chromaSize = ((roi.cols + 1) >> 1) * ((roi.rows + 1) >> 1);
	qu32 yuv420Size = ySize + (chromaSize << 1);
	vector<qu8> yuv420(yuv420Size);
	qimage_bgr888_to_yuv420(roi.data, &yuv420[0], &yuv420[ySize], &yuv420[ySize + chromaSize],
		ROUNDUP_DWORD(roi.cols), roi.cols, roi.rows);
	CFile wFile;
	BOOL ok = OpenCfileForWriting(pathName, wFile);
	if (!ok) {
		LOGERR("failed to open output file");
		return FALSE;
	}
	wFile.Write(&yuv420[0], yuv420Size);
	return TRUE;
}

// save compressed file using OpenCV
static BOOL OcvWrite(const wstring &pathName, const cv::Mat &roi)
{
	bool ok = q1::imwriteW(pathName, roi);
	if (!ok)
		return FALSE;

	return TRUE;
}

typedef int (*write_func_t)(const wstring &pathName, const cv::Mat &roi);

struct ImageWriter
{
	const char *ext;
	const write_func_t wFunc;
};

BOOL CViewerDoc::OnSaveDocument(LPCTSTR lpszPathName)
{
	if (mDocState == DOC_JUSTLOAD)
		return FALSE;

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	CViewerView *pView = static_cast<CViewerView *>(pMainFrm->GetActiveView());

	const wstring pathName = lpszPathName;
	const size_t extPos = pathName.find_last_of(L".");
	if (extPos == wstring::npos)
		return FALSE;

	wstring wext = pathName.substr(extPos + 1); // extension
	string ext = NarrowAscii(wext);
	const ImageWriter imageWriters[] = {
		{"jpg",      OcvWrite},
		{"png",      OcvWrite},
		{"bmp",      OcvWrite},
		{"bgr888",   WriteBgr888},
		{"rgba8888", WriteRgba8888},
		{"yuv420",   WriteYuv420},
		{"nv21",     WriteNv21},
	};
	int idx = -1;
	for (int i = 0; i < ARRAY_SIZE(imageWriters); i++) {
		if (_stricmp(imageWriters[i].ext, ext.c_str()) == 0) {
			idx = i;
			break;
		}
	}
	if (idx < 0 || idx >= ARRAY_SIZE(imageWriters)) {
		LOGERR("invalid index [%d]", idx);
		return FALSE;
	}
	cv::Mat roi = pView->GetRoiMat();
	if (!roi.data) {
		LOGWRN("source image doesn't exist");
		return FALSE;
	}

	return imageWriters[idx].wFunc(pathName, roi);
}

// @Override
// For "Save Copy As" most parts are from CDocument:DoSave()
BOOL CViewerDoc::DoSave(LPCTSTR lpszPathName, BOOL bReplace)
{
	CString newName = lpszPathName;
	if (newName.IsEmpty()) {
		CDocTemplate* pTemplate = GetDocTemplate();
		ASSERT(pTemplate != NULL);
		newName = m_strPathName;
		if (!AfxGetApp()->DoPromptFileName(newName,
				AFX_IDS_SAVEFILE, OFN_HIDEREADONLY | OFN_PATHMUSTEXIST, FALSE, pTemplate)) {
			return FALSE;       // don't even attempt to save
		}
	}

	if (!OnSaveDocument(newName)) {
		if (lpszPathName == NULL) {
			// be sure to delete the file
			TRY {
				CFile::Remove(newName);
			} CATCH_ALL(e) {
				TRACE(traceAppMsg, 0, "Warning: failed to delete file after failed SaveAs.\n");
				e->Delete();
			}
			END_CATCH_ALL
		}
		return FALSE;
	}

	return TRUE;        // success
}

void CViewerDoc::SetPathName(LPCTSTR lpszPathName, BOOL bAddToMRU)
{
	// From CDocument::SetPathName(lpszPathName, bAddToMRU);
	// store the path fully qualified
	TCHAR szFullPath[_MAX_PATH];
	ENSURE(lpszPathName);
	if (_tcslen(lpszPathName) >= _MAX_PATH) {
		ASSERT(FALSE);
		// MFC requires paths with length < _MAX_PATH
		// No other way to handle the error from a void function
		AfxThrowFileException(CFileException::badPath);
	}

	DWORD retval = GetFullPathName(lpszPathName, _MAX_PATH, szFullPath, NULL);
	if (retval == 0) {
		ASSERT(FALSE);
		// MFC requires paths with length < _MAX_PATH
		// No other way to handle the error from a void function
		AfxThrowFileException(CFileException::badPath);
	}

	m_strPathName = szFullPath;
	ASSERT(!m_strPathName.IsEmpty());       // must be set to something
	m_bEmbedded = FALSE;
	ASSERT_VALID(this);

	// set the document title based on path name
	SetTitle(PathFindFileName(szFullPath));

	// add it to the file MRU list
	if (bAddToMRU)
		AfxGetApp()->AddToRecentFileList(m_strPathName);

	ASSERT_VALID(this);

	// Keep the thumbnail drawer in sync with the active file.
	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	if (pMainFrm)
		pMainFrm->OnDocPathChanged(m_strPathName);
}

bool CViewerDoc::GetNativePixelSample(int viewX, int viewY,
	QIMAGE_NATIVE_PIXEL_SAMPLE *sample)
{
	if (mSampleNativePixel == nullptr)
		return false;

	int imgX = viewX, imgY = viewY;
	int imgW = mW, imgH = mH;
	switch (mRot) {
	case QROT_090:
		imgX = viewY;
		imgY = mW - viewX - 1;
		swap(imgW, imgH);
		break;
	case QROT_180:
		imgX = mW - viewX - 1;
		imgY = mH - viewY - 1;
		break;
	case QROT_270:
		imgX = mH - viewY - 1;
		imgY = viewX;
		swap(imgW, imgH);
		break;
	}

	return mSampleNativePixel(mOrigBuf, imgW, imgH, imgX, imgY, sample) != 0;
}

void CViewerDoc::NextCs()
{
	CMainFrame* pMainFrm = static_cast<CMainFrame*>(AfxGetMainWnd());
	pMainFrm->UpdateCs(q1::image_next_cs(qcsc_info_table, mColorSpace));
}

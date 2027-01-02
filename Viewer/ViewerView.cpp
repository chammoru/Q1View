// ViewerView.cpp : implementation of the CViewerView class
//

#include "stdafx.h"
#include "Viewer.h"
#include "MainFrm.h"

#include "ViewerDoc.h"
#include "ViewerView.h"
#include "BrowserDirectoryWin.h"
#include <thread>
#include "DxgiPresenter.h"

#include "QMath.h"
#include "QDebug.h"

#include "QViewerCmn.h"
#include "Q1UiFontWin.h"
#include "QViewerShortcuts.h"
#include "qimage_cs.h"
#include "qimage_util.h"

#include "FrmSrc.h"
#include "VidCapFrmSrc.h"
#include "Q1ViewVersion.h"

#include <cmath>
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

#ifdef _DEBUG
#ifdef UNICODE
#pragma comment(linker, "/entry:wWinMainCRTStartup /subsystem:console")
#else
#pragma comment(linker, "/entry:WinMainCRTStartup /subsystem:console")
#endif
#endif

static bool IsPlaybackTraceEnabled()
{
	static const bool enabled =
		::GetEnvironmentVariableW(L"Q1VIEW_TRACE_PLAYBACK", NULL, 0) != 0;
	return enabled;
}

#define WM_VIEWER_PLAY_TIMER (WM_APP + 1)
#define WM_VIEWER_AUTOPLAY_VIDEO (WM_APP + 2)
#define WM_VIEWER_SEEK_READY (WM_APP + 3)


class CTransitionSnapshotCover {
public:
	CTransitionSnapshotCover() : mHwnd(NULL), mBitmap(NULL) {}

	~CTransitionSnapshotCover()
	{
		Destroy();
	}

	bool Create(const RECT &rc)
	{
		Destroy();

		const int w = rc.right - rc.left;
		const int h = rc.bottom - rc.top;
		if (w <= 0 || h <= 0)
			return false;

		HDC screenDC = ::GetDC(NULL);
		if (screenDC == NULL)
			return false;

		HDC memDC = ::CreateCompatibleDC(screenDC);
		if (memDC == NULL) {
			::ReleaseDC(NULL, screenDC);
			return false;
		}

		mBitmap = ::CreateCompatibleBitmap(screenDC, w, h);
		if (mBitmap != NULL) {
			HGDIOBJ oldBitmap = ::SelectObject(memDC, mBitmap);
			::BitBlt(memDC, 0, 0, w, h, screenDC, rc.left, rc.top, SRCCOPY);
			::SelectObject(memDC, oldBitmap);
		}

		::DeleteDC(memDC);
		::ReleaseDC(NULL, screenDC);

		if (mBitmap == NULL)
			return false;

		mHwnd = ::CreateWindowEx(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
			_T("STATIC"), NULL, WS_POPUP | SS_BITMAP,
			rc.left, rc.top, w, h, NULL, NULL, AfxGetInstanceHandle(), NULL);
		if (mHwnd == NULL) {
			::DeleteObject(mBitmap);
			mBitmap = NULL;
			return false;
		}

		::SendMessage(mHwnd, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)mBitmap);
		::ShowWindow(mHwnd, SW_SHOWNOACTIVATE);
		::UpdateWindow(mHwnd);
		::DwmFlush();
		return true;
	}

	void Destroy()
	{
		if (mHwnd != NULL) {
			::DestroyWindow(mHwnd);
			mHwnd = NULL;
		}
		if (mBitmap != NULL) {
			::DeleteObject(mBitmap);
			mBitmap = NULL;
		}
	}

private:
	HWND mHwnd;
	HBITMAP mBitmap;
};

using namespace std;

#define SCALING_TOAST_TIMER 0x51A1

// CViewerView

IMPLEMENT_DYNCREATE(CViewerView, CView)

BEGIN_MESSAGE_MAP(CViewerView, CView)
	ON_COMMAND_RANGE(ID_MOUSEMENU_START, ID_MOUSEMENU_END, CViewerView::OnMouseMenu)
	ON_WM_ERASEBKGND()
	ON_WM_MOUSEWHEEL()
	ON_WM_LBUTTONDOWN()
	ON_WM_LBUTTONUP()
	ON_WM_MOUSEMOVE()
	ON_WM_KEYDOWN()
	ON_WM_DESTROY()
	ON_WM_CREATE()
	ON_WM_SIZE()
	ON_WM_TIMER()
	ON_WM_SETCURSOR()
	ON_WM_RBUTTONUP()
	ON_MESSAGE(WM_VIEWER_PLAY_TIMER, CViewerView::OnPlayTimer)
	ON_MESSAGE(WM_VIEWER_AUTOPLAY_VIDEO, CViewerView::OnAutoplayVideo)
	ON_MESSAGE(q1view::WM_UI_TYPOGRAPHY_CHANGED, CViewerView::OnTypographyChanged)
	ON_MESSAGE(q1view::WM_UI_APPEARANCE_CHANGED, CViewerView::OnAppearanceChanged)
END_MESSAGE_MAP()

CViewerView::CViewerView()
: mW(q1view::ViewerDefaultImageWidth)
, mH(q1view::ViewerDefaultImageHeight)
, mD(0.f)
, mN(ZOOM_RATIO(mD))
, mFitToWindow(true)
, mIsClicked(false)
, mXOff(.0f)
, mYOff(.0f)
, mLastSyncViewStateTick(0)
, mWDst(q1view::ViewerDefaultImageWidth)
, mHDst(q1view::ViewerDefaultImageHeight)
, mHProgress(0)
, mBarColor(COLOR_PROGRESS_BAR)
, mRgbBuf(NULL)
, mCaptRgbBuf(NULL)
, mYBuf(NULL)
, mRgbBufSize(0)
, mCaptRgbBufSize(0)
, mYBufSize(0)
, mNnOffsetBuf(NULL)
, mNnOffsetYBorderFlag(NULL)
, mNnOffsetXBorderFlag(NULL)
, mNnOffsetBufSize(0)
, mPreN(0.0f)
, mPreMaxL(0)
, mStaticScaleValid(false)
, mStaticScaleSource(NULL)
, mStaticScaleSourceW(0)
, mStaticScaleSourceH(0)
, mStaticScaleDstW(0)
, mStaticScaleDstH(0)
, mStaticScaleXDst(0)
, mStaticScaleYDst(0)
, mStaticScaleStride(0)
, mStaticScaleClientH(0)
, mIsPlaying(false)
, mTimerID(0)
, mDroppedFrameCount(0)
, mTracePaintCount(0)
, mTraceRenderTicks(0)
, mTracePresentTicks(0)
, mPlaybackRate(1.0)
, mPlaybackEndPending(false)
, mPlayTickPosted(0)
, mNewRgbBufferInfoQ(new SSafeCQ<BufferInfo>(1))
, mBufferPool(NULL)
, mKeyProcessing(false)
, mPrevBackBitmap(NULL)
, mBackBits(NULL)
, mDxgiPresenter(new DxgiPresenter())
, mBackW(0)
, mBackH(0)
, mXCursor(-1)
, mYCursor(-1)
, mSelMode(false)
, mYMode(false)
, mScalingMode(q1::ImageScalingMode::Auto)
, mFullMode(false)
, mShowCoord(false)
, mShowBoxInfo(true)
, mHavePreFullPlacement(false)
, mHexMode(false)
, mShowSourceYuv(true)
, mRgbHex(_T("%02X\n%02X\n%02X"))
, mRgbDec(_T("%03d\n%03d\n%03d"))
, mRgbFormat(mRgbDec)
, mNewSel(false)
, mDeltaIdx(-1)
{
	::ZeroMemory(&mPreFullPlacement, sizeof(mPreFullPlacement));
	mPreFullPlacement.length = sizeof(mPreFullPlacement);

	LOGFONT lf;

	::ZeroMemory(&lf, sizeof(lf));
	lf.lfHeight = PROGRESS_FONT_H;
	lf.lfWeight = FW_SEMIBOLD;

	::lstrcpy(lf.lfFaceName, q1view::WindowsUiTextFontFamily());
	mProgressFont.CreateFontIndirect(&lf);

	lf.lfWeight = FW_NORMAL;
	::lstrcpy(lf.lfFaceName, Q1UI_FONT_MONO);
	mDefPixelTextFont.CreateFontIndirect(&lf);

	lf.lfWeight = FW_NORMAL;
	::lstrcpy(lf.lfFaceName, Q1UI_FONT_MONO);
	mConsolasFont.CreateFontIndirect(&lf);

	// Bitmap header reused when copying RGB buffers to the view.
	BITMAPINFOHEADER &bmiHeader = mBmi.bmiHeader;
	bmiHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
	bmiHeader.biPlanes = 1;
	bmiHeader.biBitCount = 24;
	bmiHeader.biCompression = BI_RGB;
	bmiHeader.biSizeImage = 0L;
	bmiHeader.biXPelsPerMeter = 0L;
	bmiHeader.biYPelsPerMeter = 0L;

	// Query timer capabilities now; request resolution only during playback.
	timeGetDevCaps(&mTc, sizeof (TIMECAPS));
	QueryPerformanceFrequency(&mPlaybackClockFrequency);
	mPlaybackStartCounter.QuadPart = 0;

	memset(&mStableRgbBufferInfo, 0, sizeof(BufferInfo));

	mRcProgress.SetRectEmpty();
	mRcVolume.SetRectEmpty();
	mRcMute.SetRectEmpty();
	mVolume         = 1.0f;
	mVolumeMuted    = false;
	mVolumeDragging = false;

	mMouseMenu.CreatePopupMenu();
	mMouseMenu.AppendMenu(MF_STRING, ID_SELECTION_MODE, L"&Selection Mode\tS");
	mMouseMenu.AppendMenu(MF_STRING, ID_SYNC_INPUT, L"Sync Input Across Viewer &Windows");

	mDeltaRect.SetRectEmpty();
}

CViewerView::~CViewerView()
{
	mSelRegions.clear();
	delete mNewRgbBufferInfoQ;

	mMouseMenu.DestroyMenu();
	ReleaseBackBuffer();
	delete mDxgiPresenter;

	if (mRgbBuf)
		_mm_free(mRgbBuf);

	if (mCaptRgbBuf)
		_mm_free(mCaptRgbBuf);

	if (mYBuf)
		_mm_free(mYBuf);

	if (mNnOffsetBuf)
		_mm_free(mNnOffsetBuf);

	if (mNnOffsetYBorderFlag)
		_mm_free(mNnOffsetYBorderFlag);

	if (mNnOffsetXBorderFlag)
		_mm_free(mNnOffsetXBorderFlag);
}

BOOL CViewerView::PreCreateWindow(CREATESTRUCT& cs)
{
	return CView::PreCreateWindow(cs);
}

bool CViewerView::EnsureBackBuffer(CDC *pDC)
{
	if (mWClient <= 0 || mHClient <= 0)
		return false;

	if (mBackDC.GetSafeHdc() && mBackW == mWClient && mBackH == mHClient)
		return true;

	ReleaseBackBuffer();

	if (!mBackDC.CreateCompatibleDC(pDC))
		return false;

	BITMAPINFO info = {};
	info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	info.bmiHeader.biWidth = mWClient;
	info.bmiHeader.biHeight = -mHClient;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;

	HBITMAP bitmap = ::CreateDIBSection(pDC->GetSafeHdc(), &info,
		DIB_RGB_COLORS, &mBackBits, NULL, 0);
	if (bitmap == NULL || !mBackBitmap.Attach(bitmap)) {
		if (bitmap != NULL)
			::DeleteObject(bitmap);
		mBackBits = NULL;
		mBackDC.DeleteDC();
		return false;
	}

	// The MFC wrapper for the previous bitmap can expire at idle.
	mPrevBackBitmap = static_cast<HBITMAP>(::SelectObject(mBackDC.GetSafeHdc(), bitmap));
	if (!mPrevBackBitmap) {
		ReleaseBackBuffer();
		return false;
	}
	mBackW = mWClient;
	mBackH = mHClient;

	return true;
}

void CViewerView::ReleaseBackBuffer()
{
	if (mBackDC.GetSafeHdc()) {
		if (mPrevBackBitmap) {
			::SelectObject(mBackDC.GetSafeHdc(), mPrevBackBitmap);
			mPrevBackBitmap = NULL;
		}
		mBackDC.DeleteDC();
	}

	if (mBackBitmap.GetSafeHandle())
		mBackBitmap.DeleteObject();

	mBackBits = NULL;
	mBackW = 0;
	mBackH = 0;
}

bool CViewerView::PresentBackBuffer(CDC *pDC)
{
	if (!pDC->IsPrinting() && mDxgiPresenter->Present(GetSafeHwnd(), mBackBits,
		static_cast<UINT>(mWClient), static_cast<UINT>(mHClient),
		static_cast<UINT>(mBackW * 4))) {
		return true;
	}

	pDC->BitBlt(0, 0, mWClient, mHClient, &mBackDC, 0, 0, SRCCOPY);

	if (!mIsPlaying)
		return false;

	// BitBlt may be GDI-batched, while the cached bitmap is overwritten by the
	// next playback paint. Complete that copy first, then wait for DWM to present
	// it so the compositor cannot sample two adjacent frames from the same surface.
	::GdiFlush();
	::DwmFlush();
	return false;
}

void CViewerView::AdjustWindowSize()
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc)
		return;

	// The view lives in column 1 of the frame's splitter, so walk up to the frame.
	CFrameWnd *pMainFrm = GetParentFrame();
	if (!pMainFrm)
		return;

	// The thumbnail drawer occupies part of the frame client; reserve its width
	// so the image area itself still gets the size computed below.
	int drawerExtra = 0;
	if (CMainFrame *pFrame = DYNAMIC_DOWNCAST(CMainFrame, pMainFrm))
		drawerExtra = pFrame->GetDrawerReservedWidth();

	// Restore before resizing so the client area is recalculated from a
	// normal frame, not from a previously maximized image.
	if (!mFullMode && pMainFrm->IsZoomed()) {
		pMainFrm->SendMessage(WM_SYSCOMMAND, SC_RESTORE,
			(LPARAM)pMainFrm->GetSafeHwnd());
	}

	DWORD dsStyle = pMainFrm->GetStyle();
	DWORD dsStyleEx = pMainFrm->GetExStyle();

	CRect curRcWin, curRcClient;

	GetWindowRect(&curRcWin);
	GetClientRect(&curRcClient);

	// Preserve the non-client area while sizing the frame around the image.
	int wGap = curRcWin.Width() - curRcClient.Width();
	int hGap = curRcWin.Height() - curRcClient.Height();

	int wClient = max(q1view::ViewerDefaultImageWidth, pDoc->mW);
	int hClient = max(q1view::ViewerDefaultImageHeight, pDoc->mH);

	CRect rcWin(0, 0, wClient + drawerExtra + wGap, hClient + mHProgress + hGap);
	::AdjustWindowRectEx(&rcWin, dsStyle, TRUE, dsStyleEx);

	if (!mFullMode) {
		pMainFrm->SetWindowPos(NULL, 0, 0,
			rcWin.Width(), rcWin.Height(), SWP_NOMOVE | SWP_FRAMECHANGED);
	}
}

void CViewerView::FitToWindow(bool broadcast)
{
	mFitToWindow = true;
	CRect rcClient;
	GetClientRect(&rcClient);
	mWClient = rcClient.Width();
	mHClient = rcClient.Height();

	// Refresh the canvas extent from the actual client size. During frame style
	// changes OnSize can arrive after the first repaint, so do not rely on the
	// cached size when fitting a full-screen transition.
	mWCanvas = mWClient;
	mHCanvas = max(0, mHClient - mHProgress);

	// Scale the freshly loaded image so the whole image is visible in the
	// current viewport, without touching the frame size. Mirroring common
	// image viewers, only images larger than the viewport are shrunk to fit;
	// smaller images stay at 100% so they are not upscaled and blurred.
	mN = q1::GetFitRatio(1.0f, mW, mH, mWCanvas, mHCanvas);
	mD = ZOOM_DELTA(mN);
	mXOff = 0.0f;
	mYOff = 0.0f;

	SetDstSize();
	mXDst = q1::DeterminDestPos(mWCanvas, mWDst, mXOff, mN);
	mYDst = q1::DeterminDestPos(mHCanvas, mHDst, mYOff, mN);

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	pMainFrm->UpdateMagnication(mN, mWDst, mHDst);
	if (broadcast) BroadcastViewState(true);
}

void CViewerView::RestoreImageScreenOrigin(const CPoint &screenOrigin)
{
	if (mN <= 0.0f || GetSafeHwnd() == NULL)
		return;

	CRect viewRect;
	GetWindowRect(&viewRect);
	mXDst = screenOrigin.x - viewRect.left;
	mYDst = screenOrigin.y - viewRect.top;

	// Reconstruct the centre-relative offsets without DeterminDestPos's usual
	// edge clamp. A temporary letterbox strip is preferable here: clamping would
	// move the video subject by up to half the drawer width and cause eye fatigue.
	mXOff = (mXDst - (mWCanvas - mWDst) / 2.0f) / mN;
	mYOff = (mYDst - (mHCanvas - mHDst) / 2.0f) / mN;
	Invalidate(FALSE);
}

void CViewerView::Initialize(int nFrame, size_t rgbStride, int w, int h, bool preserveViewState)
{
	float prevD = mD;
	float prevN = mN;
	float prevXOff = mXOff;
	float prevYOff = mYOff;
	bool prevFitToWindow = mFitToWindow;

	mW = w;
	mH = h;
	mD = 0.f;
	mN = ZOOM_RATIO(mD);
	mXOff = 0.0f;
	mYOff = 0.0f;
	mFitToWindow = true;

	if (nFrame > 1)
		mHProgress = q1view::WindowsUiPixels(22, q1view::WindowsUiDpi(m_hWnd), q1view::WindowsUiSettings().Scale());
	else
		mHProgress = 0;
	mHCanvas = max(0, mHClient - mHProgress);

	SetDstSize();

	if (preserveViewState) {
		mD = prevD;
		mN = prevN;
		mXOff = prevXOff;
		mYOff = prevYOff;
		mFitToWindow = prevFitToWindow;
		SetDstSize();
	}

	// OnSize has already updated the client and canvas dimensions.

	mXDst = q1::DeterminDestPos(mWCanvas, mWDst, mXOff, mN);
	mYDst = q1::DeterminDestPos(mHCanvas, mHDst, mYOff, mN);

	memset(&mStableRgbBufferInfo, 0, sizeof(BufferInfo));
	mPausedSeconds = -1;

	BITMAPINFO *pBmi = &mBmi;
	BITMAPINFOHEADER &bmiHeader = pBmi->bmiHeader;
	bmiHeader.biWidth = LONG(rgbStride);
	bmiHeader.biHeight = -h;

	mPointS.Init();
	mPointE.Init();

	mNewRgbBufferInfoQ->init();
}

static CString FormatPlaybackTime(double seconds)
{
	if (seconds < 0.0 || !std::isfinite(seconds))
		seconds = 0.0;

	long long deciseconds = static_cast<long long>(seconds * 10.0 + 0.5);
	long long totalSeconds = deciseconds / 10;
	int ds = static_cast<int>(deciseconds % 10);
	int h = static_cast<int>(totalSeconds / 3600);
	int m = static_cast<int>((totalSeconds / 60) % 60);
	int s = static_cast<int>(totalSeconds % 60);

	CString text;
	if (h > 0)
		text.Format(_T("%d:%02d:%02d.%d"), h, m, s, ds);
	else
		text.Format(_T("%02d:%02d.%d"), m, s, ds);

	return text;
}

static CString FormatProgressText(const CViewerDoc* pDoc, int frameID)
{
	int frameMax = pDoc->mFrames - 1;

	CString text;
	text.Format(_T("%d / %d"), frameID, frameMax);

	const double seconds = pDoc->GetFrameSeconds(frameID);
	if (seconds >= 0.0) {
		CString currentTime = FormatPlaybackTime(seconds);
		CString duration = FormatPlaybackTime(pDoc->GetFrameSeconds(pDoc->mFrames));
		text.AppendFormat(_T("  %s / %s"),
			currentTime.GetString(), duration.GetString());
	}

	return text;
}

void CViewerView::ProgressiveDraw(CDC *pDC, CViewerDoc* pDoc, int frameID)
{
	const int barMargin = MARGIN_PROGESS_BAR;
	const int volWidth  = 64;
	const int volGap    = 6;
	const int muteSize  = mHProgress - barMargin * 2; // square button inside the band
	const int muteGap   = 6;

	int frameMax = pDoc->mFrames - 1;

	CString str = FormatProgressText(pDoc, frameID);

	CRect progressBand(0, mHCanvas, mWClient, mHClient);
	pDC->FillSolidRect(progressBand, Q1UI_COLOR_SURFACE_ALT);

	CFont* previousFont = pDC->SelectObject(&mProgressFont);
	pDC->SetTextColor(COLOR_PROGRESS_TEXT);
	pDC->SetBkMode(TRANSPARENT);

	// Reserve a stable slot on the right based on the maximum frame number
	// (not the current one) so the volume/mute layout does not shift as the
	// counter advances during playback.
	CString maxStr = FormatProgressText(pDoc, frameMax);
	int  textW    = pDC->GetTextExtent(maxStr).cx;
	int  rightEnd = mWClient - barMargin;
	int  textLeft = rightEnd - textW;

	bool showVolume    = mAudioPlayer.IsOpen();
	int  progressRight = textLeft - barMargin;
	if (showVolume)
		progressRight -= muteSize + muteGap + volWidth + volGap;

	if (progressRight < barMargin + 4)
		progressRight = barMargin + 4;

	CRect trackRect;
	trackRect.top    = mHCanvas + barMargin;
	trackRect.left   = barMargin;
	trackRect.bottom = mHClient - barMargin;
	trackRect.right  = progressRight;
	pDC->FillSolidRect(trackRect, Q1UI_COLOR_BORDER);

	// Hit-test region for seeks. Extends vertically over the whole band so
	// clicks just above/below the slim track still seek, but horizontally
	// stays inside the track so frame-counter and volume areas are excluded.
	mRcProgress.SetRect(trackRect.left, mHCanvas, trackRect.right, mHClient);

	int limit = ROUND2I((trackRect.Width()) * frameID / (float)frameMax);
	CRect barRect = trackRect;
	barRect.right = barRect.left + limit;
	pDC->FillSolidRect(&barRect, mBarColor);

	if (showVolume) {
		// Mute button (small square) just before the volume bar.
		CRect muteRect;
		muteRect.top    = trackRect.top;
		muteRect.bottom = trackRect.bottom;
		muteRect.right  = textLeft - barMargin - volWidth - volGap;
		muteRect.left   = muteRect.right - muteSize;
		DrawMuteButton(pDC, muteRect);
		mRcMute = muteRect;

		// Volume bar
		CRect volTrack;
		volTrack.top    = trackRect.top;
		volTrack.bottom = trackRect.bottom;
		volTrack.right  = textLeft - barMargin;
		volTrack.left   = volTrack.right - volWidth;
		pDC->FillSolidRect(volTrack, Q1UI_COLOR_BORDER);

		COLORREF fillColor = mVolumeMuted ? Q1UI_COLOR_WARNING : mBarColor;
		float    fillLevel = mVolumeMuted ? 1.0f : mVolume;
		int      fillW     = ROUND2I(volTrack.Width() * fillLevel);
		CRect    volFill   = volTrack;
		volFill.right      = volFill.left + fillW;
		pDC->FillSolidRect(&volFill, fillColor);

		mRcVolume = volTrack;
	} else {
		mRcVolume.SetRectEmpty();
		mRcMute.SetRectEmpty();
	}

	CRect barTextRect;
	barTextRect.top    = mHCanvas;
	barTextRect.bottom = mHClient;
	barTextRect.right  = rightEnd;
	barTextRect.left   = 0;
	pDC->DrawText(str, &barTextRect, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
	pDC->SelectObject(previousFont);
}

// Draws a small speaker icon centered in |rect|. The icon is rendered from
// GDI primitives (rectangle + triangle) so it works without depending on
// any specific Unicode glyph being available in the progress-band font.
void CViewerView::DrawMuteButton(CDC *pDC, const CRect &rect)
{
	COLORREF accent = mVolumeMuted ? Q1UI_COLOR_WARNING : mBarColor;

	// Speaker base (small rectangle on the left) + cone (triangle to the right).
	int cx = rect.left + rect.Width() / 2;
	int cy = rect.top  + rect.Height() / 2;
	int half = rect.Height() / 2;
	int baseW = max(half / 2, 2);

	CRect baseRect(cx - baseW, cy - half / 2, cx, cy + half / 2);
	pDC->FillSolidRect(baseRect, accent);

	CBrush brush(accent);
	HGDIOBJ oldBrush = pDC->SelectObject(brush);
	HGDIOBJ oldPen   = pDC->SelectObject(::GetStockObject(NULL_PEN));
	POINT cone[3] = {
		{ cx,        cy - half + 1 },
		{ cx + half, cy - half - 1 },
		{ cx + half, cy + half + 1 },
	};
	pDC->Polygon(cone, 3);
	pDC->SelectObject(oldBrush);

	// When muted, draw a slash through the speaker.
	if (mVolumeMuted) {
		CPen slashPen(PS_SOLID, 2, Q1UI_COLOR_DANGER);
		HGDIOBJ oldSlash = pDC->SelectObject(slashPen);
		pDC->MoveTo(rect.left + 1,  rect.bottom - 1);
		pDC->LineTo(rect.right - 1, rect.top    + 1);
		pDC->SelectObject(oldSlash);
	}

	pDC->SelectObject(oldPen);
}

void CViewerView::_ScaleRgb(BYTE *src, BYTE *dst, int sDst,
	q1::ImageScalingFilter filter, bool directResize, q1::GridInfo &gi)
{
	long gap, yStart, yEnd, xStart, xEnd;

	// Clear whenever any canvas edge is outside the image. Normally letterboxing
	// exposes the left/top edges too, but preserving the video's desktop origin
	// across a left-drawer toggle can crop the left edge while exposing only the
	// right edge. Leaving that strip untouched reuses prior RGB rows and flickers
	// conspicuously as striped video noise during playback.
	const bool hasExposedCanvas = mXDst > 0 || mYDst > 0 ||
		mXDst + mWDst < mWCanvas || mYDst + mHDst < mHCanvas;
	if (hasExposedCanvas)
		q1view::FillWindowsUiCanvasBgr(dst, size_t(sDst) * mHClient * QIMG_DST_RGB_BYTES);

	// Visible range of the scaled image on the canvas.
	if (mYDst > 0) {
		dst += sDst * mYDst * QIMG_DST_RGB_BYTES;
		yStart = 0;
		yEnd = mHDst;
	} else {
		yStart = -mYDst;
		yEnd = QMIN(mHDst, mHCanvas - mYDst);
	}

	if (mXDst >= 0 && sDst >= mWDst) {
		dst += mXDst * QIMG_DST_RGB_BYTES;
		xStart = 0;
		xEnd = QMIN(mWDst, mWCanvas - mXDst);
	} else {
		xStart = -mXDst;
		xEnd = QMIN(mWDst, mWCanvas - mXDst);
	}
	// Use the actual visible span, not the canvas width. Playback drawer layout
	// preservation can intentionally leave a letterbox strip on one side so the
	// video subject stays fixed in desktop coordinates; assuming a full-width
	// span here would advance each output row by the wrong stride and corrupt it.
	const long visibleWidth = QMAX(0, xEnd - xStart);
	gap = (sDst - visibleWidth) * QIMG_DST_RGB_BYTES;

	if (directResize && filter == q1::ImageScalingFilter::Area) {
		q1::ResizeArea(src, mH, mW, yEnd - yStart, visibleWidth, sDst, dst);
	} else if (directResize && filter == q1::ImageScalingFilter::Bilinear) {
		q1::ResizeLinear(src, mH, mW, yEnd - yStart, visibleWidth, sDst, dst);
	} else if (filter == q1::ImageScalingFilter::Bilinear) {
		q1::Interpolate(src, mH, mW, mWCanvas, xStart, xEnd, yStart, yEnd, mNnOffsetBuf, dst);
	} else {
		q1::NearestNeighbor(src, mH, mW, mHDst, mWDst, mXDst, mYDst, mN, xStart, xEnd,
			yStart, yEnd, gap, gi, mNnOffsetBuf, mNnOffsetYBorderFlag, mNnOffsetXBorderFlag, dst);
	}
}

// Multimedia timer callbacks run outside the UI thread. Keep them lightweight:
// the UI thread owns presentation decisions and buffer lifetime.
static void CALLBACK PlayTimerThread(UINT uID, UINT uMsg, DWORD_PTR dwUser,
		DWORD_PTR dw1, DWORD_PTR dw2)
{
	CViewerView *pView = reinterpret_cast<CViewerView *>(dwUser);
	if (::InterlockedExchange(&pView->mPlayTickPosted, 1) == 0)
		::PostMessage(pView->m_hWnd, WM_VIEWER_PLAY_TIMER, 0, 0);
}

LRESULT CViewerView::OnPlayTimer(WPARAM wParam, LPARAM lParam)
{
	::InterlockedExchange(&mPlayTickPosted, 0);
	if (!mIsPlaying)
		return 0;

	long dueFrameID = mPlaybackClock.due(GetPlaybackElapsedSeconds());
	BufferInfo latest = {0, };
	bool hasLatest = mNewRgbBufferInfoQ->try_pop(latest);
	long candidateFrameID = mStableRgbBufferInfo.ID;

	if (hasLatest) {
		if (latest.ID == MSG_QUIT) {
			mNewRgbBufferInfoQ->push(latest);
			Invalidate(FALSE);
			return 0;
		}
		candidateFrameID = latest.ID;
	}

	while (candidateFrameID < dueFrameID) {
		BufferInfo candidate = {0, };
		if (!mBufferQueue->try_pop(candidate))
			break;

		if (candidate.ID == MSG_QUIT) {
			if (hasLatest) {
				mPlaybackEndPending = true;
			} else {
				latest = candidate;
				hasLatest = true;
			}
			break;
		}

		if (hasLatest && latest.addr) {
			mBufferPool->turn_back(latest.addr);
			mDroppedFrameCount++;
		}
		latest = candidate;
		hasLatest = true;
		candidateFrameID = candidate.ID;
	}

	if (hasLatest) {
		if (mNewRgbBufferInfoQ->push(latest)) {
			Invalidate(FALSE);
		} else if (latest.addr) {
			mBufferPool->turn_back(latest.addr);
			mDroppedFrameCount++;
		}
	}
	return 0;
}

double CViewerView::GetEffectivePlaybackFps(const CViewerDoc* pDoc) const
{
	double fps = pDoc->mFps * mPlaybackRate;
	return fps > 0.0 ? fps : VIEWER_DEF_FPS;
}

double CViewerView::GetPlaybackElapsedSeconds() const
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);

	return (now.QuadPart - mPlaybackStartCounter.QuadPart) /
		static_cast<double>(mPlaybackClockFrequency.QuadPart);
}

static constexpr UINT_PTR VideoSeekTimer = 0x51A3;

long CViewerView::PendingVideoFrame() const
{
	auto* video = dynamic_cast<VidCapFrmSrc*>(GetDocument()->mFrmSrc);
	return video ? video->seek.requested() : -1;
}

int CViewerView::RequestScene(long frame, bool play, bool relative, int direction)
{
	auto* doc = GetDocument();
	if (frame < 0 || frame >= doc->mFrames) return -1;
	auto* video = dynamic_cast<VidCapFrmSrc*>(doc->mFrmSrc);
	if (!video) return doc->SeekScene(frame);
	if (mIsPlaying) KillPlayTimerSafe();
	// A seek starts its frame from the beginning, also the frame that is already on screen (Home, the progress bar).
	mPausedSeconds = -1;
	if (!SetTimer(VideoSeekTimer, 10, nullptr)) return -1;
	if (!video->startSeek(frame, relative, [window = m_hWnd] {
		::PostMessage(window, WM_VIEWER_SEEK_READY, 0, 0);
	}, direction)) {
		KillTimer(VideoSeekTimer);
		return -1;
	}
	mPlayAfterSeek = play && frame < doc->mFrames - 1;
	doc->mAutoplayAfterPresent = doc->mAutoplayMessagePending = false;
	return frame;
}

// The last frame stays on screen for its own duration, so being on it is the end only when no time inside it is left.
// Input without presentation times ends on its last frame, as before.
bool CViewerView::PlaybackEnded(const CViewerDoc* pDoc) const
{
	if (pDoc->mCurFrameID < pDoc->mFrames - 1) return false;
	return !pDoc->GetTimeline() || mPausedSeconds < 0 || mPausedSeconds >= pDoc->GetFrameSeconds(pDoc->mFrames);
}

void CViewerView::SetPlayTimer(CViewerDoc* pDoc)
{
	if (!pDoc->mFrmSrc || pDoc->mFrames <= 1) return;
	if (auto* video = dynamic_cast<VidCapFrmSrc*>(pDoc->mFrmSrc)) {
		if (video->seek.pending() >= 0) {
			mPlayAfterSeek = true;
			return;
		}
		if (video->needsPosition(pDoc->mCurFrameID)) {
			// Only the decoder is moved back to the frame on screen: the time reached inside that frame stays.
			const double paused = mPausedSeconds;
			if (RequestScene(pDoc->mCurFrameID, true) >= 0) {
				mPausedSeconds = paused;
				mPlayAfterSeek = !PlaybackEnded(pDoc);
			}
			return;
		}
		// Space can pause again before WM_PAINT. Reserve the queued seek
		// pixels across queue reset without forcing a synchronous present.
		BufferInfo queued = {};
		if (mNewRgbBufferInfoQ->try_pop(queued)) {
			if (queued.addr && queued.ID == pDoc->mCurFrameID) {
				if (queued.addr != mStableRgbBufferInfo.addr)
					mBufferPool->turn_back(mStableRgbBufferInfo.addr);
				mStableRgbBufferInfo = queued;
				mStaticScaleValid = false;
				Invalidate(FALSE);
			} else {
				mNewRgbBufferInfoQ->push(queued);
			}
		}
	}
	pDoc->mPlayFrameID = pDoc->mCurFrameID;
	mBufferQueue->set_next_id(pDoc->mCurFrameID + 1);

	FrmSrc *frmSrc = pDoc->mFrmSrc;
	bool ok = frmSrc->Play(pDoc);
	if (!ok)
		return;

	double startSec = pDoc->mFps > 0.0 ? pDoc->mCurFrameID / pDoc->mFps : 0.0;
	bool audioReady = mAudioPlayer.Open(pDoc->mPathName.GetString());
	if (audioReady) {
		mAudioPlayer.SetVolume(mVolume);
		mAudioPlayer.SetMuted(mVolumeMuted);
	}

	mIsPlaying = true;
	mPreKeyFrameStamp = 0;
	mPlayFrameCount = 0;
	mPlaybackClock.timeline = pDoc->GetTimeline();
	// The FPS menu sets the speed: an indexed video keeps the rhythm of its own timestamps at any speed.
	mPlaybackClock.rate = GetEffectivePlaybackFps(pDoc) / (mPlaybackClock.timeline ? pDoc->mSourceFps : 1.0);
	mPlaybackClock.start(pDoc->mCurFrameID, mPausedSeconds);
	mDroppedFrameCount = 0;
	mTracePaintCount = 0;
	mTraceRenderTicks = 0;
	mTracePresentTicks = 0;
	mPlaybackEndPending = false;
	::InterlockedExchange(&mPlayTickPosted, 0);
	QueryPerformanceCounter(&mPlaybackStartCounter);

	double pollMilliseconds = 500.0 / GetEffectivePlaybackFps(pDoc);
	if (pollMilliseconds > 5.0)
		pollMilliseconds = 5.0;
	if (pollMilliseconds < static_cast<double>(mTc.wPeriodMin))
		pollMilliseconds = static_cast<double>(mTc.wPeriodMin);
	UINT pollPeriod = static_cast<UINT>(pollMilliseconds + 0.999);

	timeBeginPeriod(mTc.wPeriodMin);
	mTimerID = timeSetEvent(pollPeriod, mTc.wPeriodMin, PlayTimerThread,
		(DWORD_PTR)this, TIME_PERIODIC | TIME_KILL_SYNCHRONOUS);
	if (mTimerID == 0) {
		mIsPlaying = false;
		timeEndPeriod(mTc.wPeriodMin);
		frmSrc->Stop();
		return;
	}

	if (mPlaybackClock.timeline)
		startSec = mPlaybackClock.timeline->audioSeconds(mPlaybackClock.startSeconds);
	if (audioReady)
		mAudioPlayer.Play(startSec, mPlaybackClock.timeline ? mPlaybackClock.timeline->audioPrerollSeconds() : 0);
}

LRESULT CViewerView::OnAutoplayVideo(WPARAM wParam, LPARAM lParam)
{
	CViewerDoc *pDoc = GetDocument();
	if (!pDoc || static_cast<UINT>(wParam) != pDoc->mOpenGeneration ||
			!pDoc->mAutoplayMessagePending) {
		return 0;
	}
	pDoc->mAutoplayMessagePending = false;

	if (pDoc->mDocState == DOC_JUSTLOAD || mIsPlaying ||
			!pDoc->mFrmSrc || (!pDoc->mFrmSrc->isVideo() && pDoc->mFrmSrc->isFixed()) ||
			pDoc->mFrames <= 1 || !theApp.IsVideoAutoplayEnabled()) {
		return 0;
	}

	ApplyPlaybackState(true);
	if (mIsPlaying) {
		CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
		if (pMainFrm) {
			ViewerSyncInputState input = {};
			input.command = VIEWER_SYNC_PLAYBACK;
			input.first = TRUE;
			pMainFrm->BroadcastSyncInput(input);
		}
	}
	return 0;
}

// Timer callbacks only post clock ticks, so pausing does not need to wait for
// a callback that might own a frame buffer.
void CViewerView::KillPlayTimer()
{
	KillTimer(VideoSeekTimer);
	mPlayAfterSeek = false;
	if (auto* video = dynamic_cast<VidCapFrmSrc*>(GetDocument()->mFrmSrc)) {
		if (video->seek.pending() >= 0) video->seek.stop();
	}
	if (!mIsPlaying)
		return;

	if (IsPlaybackTraceEnabled()) {
		LARGE_INTEGER now;
		QueryPerformanceCounter(&now);
		double elapsedSeconds = (now.QuadPart - mPlaybackStartCounter.QuadPart) /
			static_cast<double>(mPlaybackClockFrequency.QuadPart);
		LOGWRN("playback summary: backend=%s presented=%d dropped=%ld elapsed=%.3f",
			mDxgiPresenter->IsActive() ? "DXGI" : "GDI", mPlayFrameCount,
			mDroppedFrameCount, elapsedSeconds);
		if (mTracePaintCount > 0) {
			double tickToMs = 1000.0 /
				static_cast<double>(mPlaybackClockFrequency.QuadPart);
			LOGWRN("paint summary: frames=%ld render_avg=%.3fms present_avg=%.3fms",
				mTracePaintCount,
				mTraceRenderTicks * tickToMs / mTracePaintCount,
				mTracePresentTicks * tickToMs / mTracePaintCount);
		}
	}

	mPausedSeconds = mPlaybackClock.seconds(GetPlaybackElapsedSeconds());
	mAudioPlayer.Pause();
	mIsPlaying = false;
	timeKillEvent(mTimerID);
	mTimerID = 0;
	timeEndPeriod(mTc.wPeriodMin);
	::InterlockedExchange(&mPlayTickPosted, 0);
	mPlaybackEndPending = false;

	mNewRgbBufferInfoQ->destroy();

	CViewerDoc* pDoc = GetDocument();
	std::vector<FrmSrc *> &frmSrcs = pDoc->mFrmSrcs;
	for (auto it = std::begin(frmSrcs); it != std::end(frmSrcs); it++)
		(*it)->Stop();
}

void CViewerView::PrintPlaySpeed(double fps)
{
	mPlayFrameCount++;

	if (mPlayFrameCount % ROUND2I(fps) == 1) {
		ULONGLONG cur = ::GetTickCount64();
		if (mPreKeyFrameStamp)
			LOGINF("%f fps takes %llu msec", fps, cur - mPreKeyFrameStamp);

		mPreKeyFrameStamp = cur;
	}
}

void CViewerView::ScaleRgbBuf(BYTE *src, BYTE **pDst, q1::GridInfo &gi)
{
	int sDst = ROUNDUP_DWORD(mWClient);
	int rgbBufSize = sDst * mHClient * QIMG_DST_RGB_BYTES;

	if (mRgbBufSize < rgbBufSize) {
		if (*pDst)
			_mm_free(*pDst);

		mRgbBufSize = rgbBufSize;
		*pDst = static_cast<BYTE *>(_mm_malloc(mRgbBufSize, 16));
		mStaticScaleValid = false;
	}

	int maxL = QMAX(mWDst, mHDst);
	if (mPreN != mN || mPreMaxL < maxL) {
		if (mNnOffsetBufSize < maxL) {
			if (mNnOffsetBuf)
				_mm_free(mNnOffsetBuf);

			if (mNnOffsetYBorderFlag)
				_mm_free(mNnOffsetYBorderFlag);

			if (mNnOffsetXBorderFlag)
				_mm_free(mNnOffsetXBorderFlag);

			mNnOffsetBufSize = maxL;
			mNnOffsetBuf = static_cast<qu16 *>(_mm_malloc(mNnOffsetBufSize * sizeof(qu16), 16));
			mNnOffsetYBorderFlag = static_cast<qu8 *>(_mm_malloc(mNnOffsetBufSize * sizeof(qu8), 16));
			mNnOffsetXBorderFlag = static_cast<qu8 *>(_mm_malloc(mNnOffsetBufSize * sizeof(qu8), 16));
		}

		float ratio = 1 / mN;
		for (int i = 0; i < maxL; i++)
			mNnOffsetBuf[i] = int(i * ratio) * QIMG_DST_RGB_BYTES;

		mPreN = mN;
		mPreMaxL = maxL;
	}

	CViewerDoc *pDoc = GetDocument();
	const bool singleStillImage = pDoc && pDoc->mFrames == 1 && pDoc->mFrmSrc &&
		!pDoc->mFrmSrc->isVideo();
	const q1::ImageScalingFilter filter = q1::ResolveImageScalingFilter(
		mScalingMode, mN, singleStillImage, true);
	const bool wholeImageVisible = mXDst >= 0 && mYDst >= 0 &&
		mWDst <= mWCanvas && mHDst <= mHCanvas;
	const bool directResize = singleStillImage && wholeImageVisible &&
		(filter == q1::ImageScalingFilter::Area ||
		 filter == q1::ImageScalingFilter::Bilinear);
	const bool staticCacheHit = directResize && mStaticScaleValid &&
		mStaticScaleSource == src && mStaticScaleSourceW == mW &&
		mStaticScaleSourceH == mH && mStaticScaleDstW == mWDst &&
		mStaticScaleDstH == mHDst && mStaticScaleXDst == mXDst &&
		mStaticScaleYDst == mYDst && mStaticScaleStride == sDst &&
		mStaticScaleClientH == mHClient && mStaticScaleCanvasColor == Q1UI_COLOR_CANVAS_BG;

	if (!staticCacheHit) {
		_ScaleRgb(src, *pDst, sDst, filter, directResize, gi);
		mStaticScaleValid = directResize;
		if (directResize) {
			mStaticScaleSource = src;
			mStaticScaleSourceW = mW;
			mStaticScaleSourceH = mH;
			mStaticScaleDstW = mWDst;
			mStaticScaleDstH = mHDst;
			mStaticScaleXDst = mXDst;
			mStaticScaleYDst = mYDst;
			mStaticScaleStride = sDst;
			mStaticScaleClientH = mHClient;
			mStaticScaleCanvasColor = Q1UI_COLOR_CANVAS_BG;
		}
	}

	BITMAPINFOHEADER &bmiHeader = mBmi.bmiHeader;
	bmiHeader.biWidth = sDst;
	bmiHeader.biHeight = -mHClient;
}

CRect CViewerView::CvtCoord2Show(const CRect &rt)
{
	CRect ret;

	// Top-left vertex of the box.
	ret.left = CEIL2I(rt.left * mN) + mXDst;
	ret.top = CEIL2I(rt.top *  mN) + mYDst;

	// CDC::Rectangle() excludes the bottom-right edge, so expand by 1px.
	ret.right = CEIL2I((rt.right + 1) *  mN) + mXDst;
	ret.bottom = CEIL2I((rt.bottom + 1) * mN) + mYDst;

	return ret;
}

void CViewerView::DrawSelectRect(CDC *pDC)
{
	CRect transRect;

	pDC->SelectStockObject(NULL_BRUSH);

	if (mPointE.IsValid()) {
		CPen rPen(PS_SOLID, 1, COLOR_SELECTING_RECT);

		transRect.SetRect(int((-mXDst + mPointS.x) / mN),
						  int((-mYDst + mPointS.y) / mN),
						  int((-mXDst + mPointE.x) / mN),
						  int((-mYDst + mPointE.y) / mN));
		transRect = CvtCoord2Show(transRect);

		pDC->SelectObject(&rPen);
		pDC->Rectangle(transRect);
	}
	
	CPen pen(PS_SOLID, 1, COLOR_SELECTED_RECT);
	for (int i = 0; i < (int)mSelRegions.size(); i++) {
		CRect &selRect = mSelRegions[i].mSelRect;

		transRect.left = selRect.left;
		transRect.top = selRect.top;
		transRect.right = selRect.right;
		transRect.bottom = selRect.bottom;

		if (i == mDeltaIdx) {
			transRect.left += mDeltaRect.left;
			transRect.top += mDeltaRect.top;
			transRect.right += mDeltaRect.right;
			transRect.bottom += mDeltaRect.bottom;
		}
		transRect = CvtCoord2Show(transRect);

		pDC->SelectObject(&pen);
		pDC->Rectangle(transRect);
	}
}

static void Convert2YYY(BYTE *srcBgr, BYTE *dstYyy, int stride, int w, int h)
{
	int i, j;
	int gap = (stride - w) * 3;

	for (i = 0; i < h; i++)
	{
		for (j = 0; j < w; j++)
		{
			const double B = (double)srcBgr[0];
			const double G = (double)srcBgr[1];
			const double R = (double)srcBgr[2];

			BYTE y =  ROUND2I(0.299 * R + 0.587 * G + 0.114 * B);
			dstYyy[0] = dstYyy[1] = dstYyy[2] = y;

			srcBgr += 3;
			dstYyy += 3;
		}

		srcBgr += gap;
		dstYyy += gap;
	}
}

void CViewerView::DrawPixelText(CDC *pDC, q1::GridInfo &gi)
{
	CViewerDoc* pDoc = GetDocument();
	CString label;
	CRect refRect;
	LOGFONT lf;
	CFont pixelTextFont;
	mDefPixelTextFont.GetLogFont(&lf);
	lf.lfHeight = LONG(mN * 4 / 15);
	pixelTextFont.CreateFontIndirect(&lf);
	CFont* previousFont = pDC->SelectObject(&pixelTextFont);
	pDC->SetTextColor(COLOR_PIXEL_TEXT);
	pDC->DrawText(_T("0000\n0000\n0000"), -1, refRect,
		DT_CENTER | DT_VCENTER | DT_CALCRECT);
	int y = gi.y;
	for (int i = 0; i < (int)gi.Hs.size(); i++) {
		int x = gi.x;
		for (int j = 0; j < (int)gi.Ws.size(); j++) {
			CRect rect(x, y + (gi.Hs[i] - refRect.Height()) / 2,
				x + gi.Ws[j] - 1, y + gi.Hs[i] - 1);
			cv::Vec3b px = gi.pixelMap.at<cv::Vec3b>(i, j);
			pDC->SetBkColor(RGB((0x80 + px[2]) / 2, (0x80 + px[1]) / 2, (0x80 + px[0]) / 2));

			int viewY = gi.pixelCoordMap.at<cv::Vec2w>(i, j)[0] / QIMG_DST_RGB_BYTES;
			int viewX = gi.pixelCoordMap.at<cv::Vec2w>(i, j)[1] / QIMG_DST_RGB_BYTES;
			QIMAGE_NATIVE_PIXEL_SAMPLE sample = {};
			bool hasNative = pDoc->GetNativePixelSample(viewX, viewY, &sample);
			if (mShowSourceYuv && hasNative &&
					sample.model == QIMAGE_PIXEL_MODEL_YUV) {
				int digits = mHexMode ? (sample.bit_depth + 3) / 4 :
					(sample.bit_depth > 8 ? 4 : 3);
				if (mHexMode) {
					label.Format(_T("%0*X\n%0*X\n%0*X"),
						digits, sample.component[0], digits, sample.component[1],
						digits, sample.component[2]);
				} else {
					label.Format(_T("%0*d\n%0*d\n%0*d"),
						digits, sample.component[0], digits, sample.component[1],
						digits, sample.component[2]);
				}
			} else if (hasNative && sample.model == QIMAGE_PIXEL_MODEL_RGB) {
				int digits = mHexMode ? (sample.bit_depth + 3) / 4 :
					(sample.bit_depth > 8 ? 4 : 3);
				if (mHexMode) {
					label.Format(_T("%0*X\n%0*X\n%0*X"),
						digits, sample.component[0], digits, sample.component[1],
						digits, sample.component[2]);
				} else {
					label.Format(_T("%0*d\n%0*d\n%0*d"),
						digits, sample.component[0], digits, sample.component[1],
						digits, sample.component[2]);
				}
			} else {
				label.Format(mRgbFormat, px[2], px[1], px[0]);
			}

			pDC->DrawText(label, &rect, DT_CENTER | DT_VCENTER);
			x += gi.Ws[j];
		}
		y += gi.Hs[i];
	}
	pDC->SelectObject(previousFont);
}

void CViewerView::DrawEmptyState(CDC *pDC)
{
	pDC->FillSolidRect(CRect(0, 0, mWClient, mHClient), Q1UI_COLOR_CANVAS_BG);

	CFont *titleFont = CFont::FromHandle(mUiFonts.Get(q1view::WindowsUiFontRole::EmptyTitle, m_hWnd));
	CFont *bodyFont = CFont::FromHandle(mUiFonts.Get(q1view::WindowsUiFontRole::Body, m_hWnd));

	CString title(_T("Open or drop an image"));
	CString body(_T("Ctrl+O to open, Ctrl+V to paste, mouse wheel to zoom"));

	CRect rect(0, 0, mWClient, mHClient);
	rect.DeflateRect(24, 24);
	CRect titleRect = rect;
	titleRect.bottom = rect.CenterPoint().y - 4;
	CRect bodyRect = rect;
	bodyRect.top = rect.CenterPoint().y + 6;

	pDC->SetBkMode(TRANSPARENT);
	CFont *prevFont = pDC->SelectObject(titleFont);
	pDC->SetTextColor(q1view::WindowsUiColorValue(q1view::WindowsUiColor::CanvasText));
	pDC->DrawText(title, &titleRect, DT_SINGLELINE | DT_CENTER | DT_BOTTOM | DT_END_ELLIPSIS);
	pDC->SelectObject(bodyFont);
	pDC->SetTextColor(q1view::WindowsUiColorValue(q1view::WindowsUiColor::CanvasMuted));
	pDC->DrawText(body, &bodyRect, DT_SINGLELINE | DT_CENTER | DT_TOP | DT_END_ELLIPSIS);
	pDC->SelectObject(prevFont);
}

void CViewerView::DrawCursorCoordinates(CDC *pDC)
{
	CFont *previous = pDC->SelectObject(CFont::FromHandle(
		mUiFonts.Get(q1view::WindowsUiFontRole::Numeric, m_hWnd)));

	CString coord;
	coord.Format(_T("x:%d,y:%d"), mXCursor, mYCursor);
	CRect refRect;
	pDC->DrawText(coord, -1, refRect, DT_CENTER | DT_VCENTER | DT_CALCRECT);
	CRect bgRect(mWCanvas - refRect.Width(), mHCanvas - refRect.Height(), mWCanvas, mHCanvas);
	bgRect.InflateRect(8, 2, 0, 0);
	pDC->FillSolidRect(bgRect, COLOR_COORDINATE_RECT);
	pDC->SetTextColor(Q1UI_COLOR_OVERLAY_TEXT);
	pDC->DrawText(coord, &bgRect, DT_CENTER | DT_VCENTER);
	pDC->SelectObject(previous);
}

void CViewerView::DrawPixelValueMode(CDC *pDC)
{
	QIMAGE_NATIVE_PIXEL_SAMPLE sample = {};
	if (!GetDocument()->GetNativePixelSample(0, 0, &sample) ||
			sample.model != QIMAGE_PIXEL_MODEL_YUV) {
		return;
	}

	CFont *prevFont = pDC->SelectObject(CFont::FromHandle(
		mUiFonts.Get(q1view::WindowsUiFontRole::Body, m_hWnd)));

	CString mode = mShowSourceYuv ? _T("PIXEL: Y/U/V SOURCE") :
		_T("PIXEL: R/G/B DISPLAY");
	CRect refRect;
	pDC->DrawText(mode, -1, refRect, DT_SINGLELINE | DT_CALCRECT);
	CRect bgRect(0, 0, refRect.Width(), refRect.Height());
	bgRect.InflateRect(8, 3, 8, 3);
	pDC->FillSolidRect(bgRect, COLOR_COORDINATE_RECT);
	int prevBkMode = pDC->SetBkMode(TRANSPARENT);
	pDC->SetTextColor(Q1UI_COLOR_OVERLAY_TEXT);
	pDC->DrawText(mode, &bgRect, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
	pDC->SetBkMode(prevBkMode);
	pDC->SelectObject(prevFont);
}

int CViewerView::DrawBoxInfoText(CDC *pDC, CRect &rect, COLORREF color, int hAccumGap)
{
	CFont *previous = pDC->SelectObject(CFont::FromHandle(
		mUiFonts.Get(q1view::WindowsUiFontRole::Numeric, m_hWnd)));

	CString coord;
	coord.Format(_T("w:%d,h:%d"), rect.Width() + 1, rect.Height() + 1);
	CRect refRect;
	pDC->DrawText(coord, -1, refRect, DT_CENTER | DT_VCENTER | DT_CALCRECT);
	hAccumGap += refRect.Height();
	CRect bgRect(mWCanvas - refRect.Width(), hAccumGap - refRect.Height(), mWCanvas, hAccumGap);
	bgRect.InflateRect(8, 1, 0, 0);
	pDC->FillSolidRect(bgRect, COLOR_BOXINFO_RECT);
	pDC->SetTextColor(Q1UI_COLOR_OVERLAY_TEXT);
	pDC->DrawText(coord, &bgRect, DT_CENTER | DT_VCENTER);
	pDC->SelectObject(previous);
	return hAccumGap;
}

void CViewerView::DrawBoxInfo(CDC *pDC)
{
	int x0, y0, xn, yn;
	int hAccumGap = 0;

	if (mPointE.IsValid()) {
		CRect transRect;
		transRect.SetRect(int((-mXDst + mPointS.x) / mN),
						  int((-mYDst + mPointS.y) / mN),
						  int((-mXDst + mPointE.x) / mN),
						  int((-mYDst + mPointE.y) / mN));
		x0 = min(transRect.left, transRect.right);
		xn = max(transRect.left, transRect.right);
		y0 = min(transRect.top, transRect.bottom);
		yn = max(transRect.top, transRect.bottom);
		transRect.SetRect(x0, y0, xn, yn);
		hAccumGap = DrawBoxInfoText(pDC, transRect, COLOR_SELECTING_RECT, hAccumGap);
	}

	for (int i = 0; i < mSelRegions.size(); i++) {
		CRect selRect = mSelRegions[i].mSelRect;
		if (i == mDeltaIdx) {
			x0 = QMAX(selRect.left + mDeltaRect.left, 0);
			xn = QMIN(selRect.right + mDeltaRect.right, mW - 1);
			y0 = QMAX(selRect.top + mDeltaRect.top, 0);
			yn = QMIN(selRect.bottom + mDeltaRect.bottom, mH - 1);

			selRect.SetRect(x0, y0, xn, yn);
		}

		hAccumGap = DrawBoxInfoText(pDC, selRect, COLOR_SELECTED_RECT, hAccumGap);
	}
}

void CViewerView::OnDraw(CDC *pDC)
{
	q1view::EnsureWindowsUiFont(mProgressFont, q1view::WindowsUiFontRole::Numeric, m_hWnd);
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc)
		return;

	if (!EnsureBackBuffer(pDC))
		return;

	const bool tracePlayback = mIsPlaying && IsPlaybackTraceEnabled();
	LARGE_INTEGER renderStart = {};
	if (tracePlayback)
		QueryPerformanceCounter(&renderStart);

	CDC &memDC = mBackDC;
	q1view::WindowsUiDcState dcState(memDC.GetSafeHdc());
	memDC.SetStretchBltMode(COLORONCOLOR);
	memDC.FillSolidRect(CRect(0, 0, mWClient, mHClient), Q1UI_COLOR_CANVAS_BG);

	bool stopAfterPresent = false;
	auto finishVideo = [&] {
		if (!pDoc->mFrmSrc || !pDoc->mFrmSrc->isVideo()) return;
		// After a timestamp seek only the pixels, not the running index, identify EOF.
		const long count = mPlaybackClock.startFrame == 0 ?
			min(pDoc->mFrames, mStableRgbBufferInfo.ID + 1L) : pDoc->mFrames;
		if (!pDoc->mFrmSrc->EndPlayback(count)) return;
		pDoc->mFrames = count;
		mStableRgbBufferInfo.ID = pDoc->mFrames - 1;
	};
	BufferInfo bi;
	bool ok = mNewRgbBufferInfoQ->try_pop(bi);
	if (ok && (bi.addr != mStableRgbBufferInfo.addr || bi.ID != mStableRgbBufferInfo.ID)) {
		mStaticScaleValid = false;
		if (bi.ID == MSG_QUIT) {
			finishVideo();
			KillPlayTimerSafe();
			pDoc->RefreshNativePixelSource();
		} else {
			mBufferPool->turn_back(mStableRgbBufferInfo.addr);
			mStableRgbBufferInfo = bi;

			// Optional playback timing trace.
			if (mIsPlaying && IsPlaybackTraceEnabled())
				PrintPlaySpeed(pDoc->mFps);

			stopAfterPresent = mPlaybackEndPending;
			if (stopAfterPresent) finishVideo();
			mPlaybackEndPending = false;
		}
	}

	BYTE *src;
	if (!mYMode || !mStableRgbBufferInfo.addr) {
		src = mStableRgbBufferInfo.addr;
	} else {
		int yBufSize = ROUNDUP_DWORD(mW) * mH * QIMG_DST_RGB_BYTES;
		if (mYBufSize < yBufSize) {
			if (mYBuf)
				_mm_free(mYBuf);

			mYBufSize = yBufSize;
			mYBuf = static_cast<BYTE *>(_mm_malloc(mYBufSize, 16));
		}
		Convert2YYY(mStableRgbBufferInfo.addr, mYBuf, ROUNDUP_DWORD(mW), mW, mH);
		src = mYBuf;
	}

	if (!src) {
		DrawEmptyState(&memDC);
		PresentBackBuffer(pDC);
		return;
	}

	q1::GridInfo gi;
	ScaleRgbBuf(src, &mRgbBuf, gi);
#ifdef USE_STRETCH_DIB
	StretchDIBits(memDC.m_hDC,
		0, 0, mWClient, mHClient,
		0, 0, mWClient, mHClient,
		mRgbBuf, &mBmi, DIB_RGB_COLORS, SRCCOPY);
#else
	SetDIBitsToDevice(memDC.m_hDC,
		0, 0, mWClient, mHClient,
		0, 0, 0, mHClient,
		mRgbBuf, &mBmi, DIB_RGB_COLORS);
#endif
	if (!mIsPlaying && mN > ZOOM_TEXT_START) {
		DrawPixelText(&memDC, gi);
		DrawPixelValueMode(&memDC);
	}

	DrawSelectRect(&memDC);

	if (mShowCoord)
		DrawCursorCoordinates(&memDC);
	if (mShowBoxInfo)
		DrawBoxInfo(&memDC);

	// progressive
	// Keep the queue index monotonic even when VFR decoding outlasts the estimate.
	const long displayID = min(long(mStableRgbBufferInfo.ID), pDoc->mFrames - 1);
	if (pDoc->mFrames > 1)
		ProgressiveDraw(&memDC, pDoc, displayID);

	DrawScalingToast(&memDC);

	if (pDoc->mDocState == DOC_NEWIMAGE)
		pDoc->mDocState = DOC_ADJUSTED;

	LARGE_INTEGER presentStart = {};
	if (tracePlayback)
		QueryPerformanceCounter(&presentStart);
	const bool usedDxgi = PresentBackBuffer(pDC);
	if (tracePlayback) {
		LARGE_INTEGER presentEnd;
		QueryPerformanceCounter(&presentEnd);
		mTracePaintCount++;
		mTraceRenderTicks += presentStart.QuadPart - renderStart.QuadPart;
		mTracePresentTicks += presentEnd.QuadPart - presentStart.QuadPart;
	}

	pDoc->mCurFrameID = displayID;
	if (!pDC->IsPrinting()) static_cast<CMainFrame*>(GetParentFrame())->UpdateViewerStatus();

	// Defer autoplay until the first valid RGB buffer has been fully presented.
	// Posting a generation-tagged UI message avoids starting decoder/audio work
	// inside OnDraw and prevents an old request from affecting a newer file.
	if (!pDC->IsPrinting() && pDoc->mAutoplayAfterPresent && !mIsPlaying &&
			mStableRgbBufferInfo.addr && mStableRgbBufferInfo.ID >= 0) {
		pDoc->mAutoplayAfterPresent = false;
		if (!PostMessage(WM_VIEWER_AUTOPLAY_VIDEO,
				static_cast<WPARAM>(pDoc->mOpenGeneration), 0)) {
			pDoc->mAutoplayAfterPresent = true;
		} else {
			pDoc->mAutoplayMessagePending = true;
		}
	}

	if (stopAfterPresent && mIsPlaying) {
		KillPlayTimerSafe();
		pDoc->RefreshNativePixelSource();
	}

	if (mKeyProcessing == true)
		mKeyProcessing = false;

	if (mIsPlaying && !usedDxgi) {
		::GdiFlush();
		::DwmFlush();
	}
}


#ifdef _DEBUG
void CViewerView::AssertValid() const
{
	CView::AssertValid();
}

void CViewerView::Dump(CDumpContext& dc) const
{
	CView::Dump(dc);
}

CViewerDoc* CViewerView::GetDocument() const // non-debug version is inline
{
	ASSERT(m_pDocument->IsKindOf(RUNTIME_CLASS(CViewerDoc)));
	return (CViewerDoc*)m_pDocument;
}
#endif //_DEBUG

BOOL CViewerView::OnEraseBkgnd(CDC* pDC)
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc || pDoc->mDocState==DOC_JUSTLOAD) {
		// Keep the empty/loading clear, but use the same canvas color as OnDraw.
		CRect rc; GetClientRect(rc);
		pDC->FillSolidRect(rc,Q1UI_COLOR_CANVAS_BG);
	}
	// Loaded images remain intact until their complete back buffer is ready.
	return TRUE;
}

void CViewerView::SetCursorCoordinates(const CPoint &pt)
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc)
		return;

	if (pDoc->mDocState == DOC_JUSTLOAD)
		return;

	int xCoord = int((-mXDst + pt.x) / mN);
	int yCoord = int((-mYDst + pt.y) / mN);

	if (mXCursor == xCoord && mYCursor == yCoord)
		return;

	mXCursor = xCoord;
	mYCursor = yCoord;

	if (mShowCoord)
		Invalidate(FALSE);
}

void CViewerView::SetDstSize()
{
#if 1
	if (mN < 1.f) {
		mWDst = ROUND2I(mW * mN);
		mHDst = ROUND2I(mH * mN);
	} else {
		// This ceiling shows the hidden margin on right and bottom sides
		mWDst = CEIL2I(mW * mN);
		mHDst = CEIL2I(mH * mN);
	}
#else // the bottom three lines (including comment) makes an error for 1080x1920 portrait size
	// This ceiling shows the hidden margin on right and bottom sides no matter value mN has
	mWDst = CEIL2I(mW * mN);
	mHDst = CEIL2I(mH * mN);
#endif
}

void CViewerView::ChangeZoom(short zDelta, CPoint &pt)
{
	if (mN > ZOOM_MAX && zDelta > 0)
		return;
	mFitToWindow = false;

	CPoint clientPoint = pt;

	ScreenToClient(&clientPoint);

	float xShift = clientPoint.x - (float)mWCanvas / 2 + 0.5f;
	float yShift = clientPoint.y - (float)mHCanvas / 2 + 0.5f;

	mXOff -= xShift / mN;
	mYOff -= yShift / mN;

	// mN would be changed
	if (mN <= 1 && zDelta < 0) {
		// reduce the image size to less than its canvas size,
		// only if client area is small
		mN = q1::GetFitRatio(mN, mW, mH, mWCanvas, mHCanvas);
	} else {
		float d = mD + float(zDelta) / WHEEL_DELTA;
		float fitN = q1::GetBestFitRatio(mW, mH, mWCanvas, mHCanvas);
		mN = q1::GetNextN(mN, fitN, d);
	}
	mD = ZOOM_DELTA(mN);

	SetDstSize();

	mXOff += xShift / mN;
	mYOff += yShift / mN;

	mXDst = q1::DeterminDestPos(mWCanvas, mWDst, mXOff, mN);
	mYDst = q1::DeterminDestPos(mHCanvas, mHDst, mYOff, mN);

	SetCursorCoordinates(clientPoint);

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	pMainFrm->UpdateMagnication(mN, mWDst, mHDst);
}

void CViewerView::ApplyViewState(float zoom, float xOff, float yOff)
{
	float previousZoom = mN;
	int previousWidth = mWDst;
	int previousHeight = mHDst;

	mFitToWindow = false;
	mN = zoom;
	mD = ZOOM_DELTA(mN);
	mXOff = xOff;
	mYOff = yOff;

	SetDstSize();
	mXDst = q1::DeterminDestPos(mWCanvas, mWDst, mXOff, mN);
	mYDst = q1::DeterminDestPos(mHCanvas, mHDst, mYOff, mN);

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	if (previousZoom != mN || previousWidth != mWDst ||
			previousHeight != mHDst) {
		pMainFrm->UpdateMagnication(mN, mWDst, mHDst);
	}
	Invalidate(FALSE);
}

void CViewerView::BroadcastViewState(bool force)
{
	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	ULONGLONG now = ::GetTickCount64();
	if (!force && now - mLastSyncViewStateTick < 16)
		return;

	mLastSyncViewStateTick = now;
	ViewerSyncInputState input = {};
	input.command = VIEWER_SYNC_VIEW_STATE;
	input.scalar = mN;
	input.x = mXOff;
	input.y = mYOff;
	pMainFrm->BroadcastSyncInput(input);
}

BOOL CViewerView::OnMouseWheel(UINT nFlags, short zDelta, CPoint pt)
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc || pDoc->mDocState == DOC_JUSTLOAD)
		goto OnMouseWheelDefault;

	ChangeZoom(zDelta, pt);
	Invalidate(FALSE);
	BroadcastViewState(true);

OnMouseWheelDefault:
	return CView::OnMouseWheel(nFlags, zDelta, pt);
}

void CViewerView::UpdateVolumeFromPoint(CPoint point)
{
	if (mRcVolume.IsRectEmpty())
		return;
	int x = point.x - mRcVolume.left;
	int w = mRcVolume.Width();
	if (w <= 0) return;
	if (x < 0) x = 0;
	if (x > w) x = w;
	mVolume      = static_cast<float>(x) / static_cast<float>(w);
	mVolumeMuted = false;
	mAudioPlayer.SetMuted(false);
	mAudioPlayer.SetVolume(mVolume);
	Invalidate(FALSE);
}

void CViewerView::ToggleMute()
{
	mVolumeMuted = !mVolumeMuted;
	mAudioPlayer.SetMuted(mVolumeMuted);
	Invalidate(FALSE);
}

void CViewerView::OnLButtonDown(UINT nFlags, CPoint point)
{
	if (!mRcMute.IsRectEmpty() && mRcMute.PtInRect(point)) {
		ToggleMute();
		return;
	}
	if (!mRcVolume.IsRectEmpty() && mRcVolume.PtInRect(point)) {
		SetCapture();
		mVolumeDragging = true;
		UpdateVolumeFromPoint(point);
		return;
	}
	if (mRcProgress.PtInRect(point)) {
		CViewerDoc* pDoc = GetDocument();
		CMainFrame* pMainFrm = static_cast<CMainFrame*>(AfxGetMainWnd());
		bool wasPlaying = mPlayAfterSeek;

		if (mIsPlaying) {
			wasPlaying = true;
			KillPlayTimerSafe();
		}

		int trackW = mRcProgress.Width();
		double R = trackW > 0
			? (point.x - mRcProgress.left + 1) / double(trackW) : 0.0;
		int frameID = max(ROUND2I(R * pDoc->mFrames) - 1, 0);
		int frameMax = static_cast<int>(pDoc->mFrames) - 1;
		if (frameID > frameMax) frameID = frameMax;
		if (RequestScene(frameID, wasPlaying) >= 0) {
			mKeyProcessing = PendingVideoFrame() < 0;
			Invalidate(FALSE);
			ViewerSyncInputState input = {};
			input.command = VIEWER_SYNC_SEEK_FRAME;
			input.first = frameID;
			pMainFrm->BroadcastSyncInput(input);
		}
		if (PendingVideoFrame() < 0 && wasPlaying && pDoc->mCurFrameID < frameMax)
			SetPlayTimer(pDoc);
	} else {
		SetCapture();

		mIsClicked = true;
		mPointS.SetPoint(point.x, point.y);

		if (mSelMode && !(nFlags & MK_CONTROL)) {
			mPointE.Init();
			int i = (int)mSelRegions.size() - 1;
			for (; i >= 0; i--) {
				QSelRegion &selRegion = mSelRegions[i];
				CPoint transPoint(int((-mXDst + point.x) / mN), int((-mYDst + point.y) / mN));

				if (selRegion.IsInLR(transPoint))
					::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_SIZEWE));
				else if (selRegion.IsInTB(transPoint))
					::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_SIZENS));
				else
					continue;

				break;
			}

			if (i < 0 /* && !(nFlags & MK_CONTROL) del. the comparison to use only 1 box */)
				mSelRegions.clear();

			Invalidate(FALSE);
		} else {
			mXInitOff = mXOff;
			mYInitOff = mYOff;

			// Change mouse pointer
			::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_HAND));
		}
	}

	CView::OnLButtonDown(nFlags, point);
}

void CViewerView::OnLButtonUp(UINT nFlags, CPoint point)
{
	if (mVolumeDragging) {
		mVolumeDragging = false;
		::ReleaseCapture();
		return;
	}
	if (mSelMode && !(nFlags & MK_CONTROL) && mIsClicked) {
		CPoint transPointS, transPointE;
		QSelRegion selRegion;
		int x0, y0, xn, yn;

		if (mSelRegions.size() >= 0 && mDeltaIdx >= 0) {
			for (int i = 0; i < (int)mSelRegions.size(); i++) {
				if (i != mDeltaIdx)
					continue;

				CRect &selRect = mSelRegions[i].mSelRect;
				x0 = QMAX(selRect.left + mDeltaRect.left, 0);
				xn = QMIN(selRect.right + mDeltaRect.right, mW - 1);
				y0 = QMAX(selRect.top + mDeltaRect.top, 0);
				yn = QMIN(selRect.bottom + mDeltaRect.bottom, mH - 1);

				mSelRegions[i].SetRect(x0, y0, xn, yn);
				mDeltaIdx = -1;
				mDeltaRect.SetRectEmpty();
				goto DefaultOnLButtonUp;
			}
		}

		// Real Start Point
		transPointS.x = int((-mXDst + mPointS.x) / mN);
		transPointS.y = int((-mYDst + mPointS.y) / mN);

		// Real End Point
		transPointE.x = int((-mXDst + point.x) / mN);
		transPointE.y = int((-mYDst + point.y) / mN);

		x0 = min(transPointS.x, transPointE.x);
		x0 = max(x0, 0);
		xn = max(transPointS.x, transPointE.x);
		xn = min(xn, mW - 1);
		if (x0 >= xn || xn - x0 + 1 < LENGTH_MIN_SELECT)
			goto DefaultOnLButtonUp;

		y0 = min(transPointS.y, transPointE.y);
		y0 = max(y0, 0);
		yn = max(transPointS.y, transPointE.y);
		yn = min(yn, mH - 1);
		if (y0 >= yn || yn - y0 + 1 < LENGTH_MIN_SELECT)
			goto DefaultOnLButtonUp;

		selRegion.SetRect(x0, y0, xn, yn);
		mSelRegions.push_back(selRegion);

DefaultOnLButtonUp:
		mPointE.Init();

		Invalidate(FALSE);
	}

	if (mIsClicked && (!mSelMode || (nFlags & MK_CONTROL)))
		BroadcastViewState(true);

	mIsClicked = false;

	CView::OnLButtonUp(nFlags, point);

	::ReleaseCapture();
}

void CViewerView::OnMouseMove(UINT nFlags, CPoint point)
{
	if (mVolumeDragging) {
		UpdateVolumeFromPoint(point);
		return;
	}
	if (mSelMode && !(nFlags & MK_CONTROL)) {
		CPoint transPointS(int((-mXDst + mPointS.x) / mN), int((-mYDst + mPointS.y) / mN));
		CPoint transPointE(int((-mXDst + point.x) / mN), int((-mYDst + point.y) / mN));

		if (mIsClicked) {
			int i = (int)mSelRegions.size() - 1;
			for (; i >= 0; i--) {
				QSelRegion &selRegion = mSelRegions[i];
				CRect &selRect = selRegion.mSelRect;
				CPoint deltaPt = transPointE - transPointS;

				LONG minValue;
				if (selRegion.IsInLR(transPointS)) {
					::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_SIZEWE));

					if (nFlags & MK_SHIFT) {
						mDeltaRect.right = deltaPt.x;
						mDeltaRect.left = deltaPt.x;
					} else {
						minValue = LENGTH_MIN_SELECT - selRect.right + selRect.left - 1;
						if (selRegion.IsInR(transPointS)) {
							mDeltaRect.right = max(deltaPt.x, minValue);
						} else {
							mDeltaRect.left = min(deltaPt.x, -minValue);
						}
					}

					mDeltaIdx = i;
				} else if (selRegion.IsInTB(transPointS)) {
					::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_SIZENS));

					if (nFlags & MK_SHIFT) {
						mDeltaRect.bottom = deltaPt.y;
						mDeltaRect.top = deltaPt.y;
					} else {
						minValue = LENGTH_MIN_SELECT - selRect.bottom + selRect.top - 1;
						if (selRegion.IsInB(transPointS)) {
							mDeltaRect.bottom = max(deltaPt.y, minValue);
						} else {
							mDeltaRect.top = min(deltaPt.y, -minValue);
						}
					}

					mDeltaIdx = i;
				} else {
					continue;
				}

				break;
			}

			if (i < 0) // when any boxes are not being modified
				mPointE.SetPoint(point.x, point.y);
			Invalidate(FALSE);
		} else {
			for (int i = (int)mSelRegions.size() - 1; i >= 0; i--) {
				QSelRegion &selRegion = mSelRegions[i];

				if (selRegion.IsInLR(transPointE))
					::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_SIZEWE));
				else if (selRegion.IsInTB(transPointE))
					::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_SIZENS));
				else
					continue;

				break;
			}
		}
	} else { // if not the SelMode
		if (mIsClicked) {
			mFitToWindow = false;
			mXOff = mXInitOff + (point.x - mPointS.x) / mN;
			mYOff = mYInitOff + (point.y - mPointS.y) / mN;

			mXDst = q1::DeterminDestPos(mWCanvas, mWDst, mXOff, mN);
			mYDst = q1::DeterminDestPos(mHCanvas, mHDst, mYOff, mN);

			::SetCursor(AfxGetApp()->LoadStandardCursor(IDC_HAND));
			Invalidate(FALSE);
			BroadcastViewState();
		}
	}

	SetCursorCoordinates(point);

	CView::OnMouseMove(nFlags, point);
}

void CViewerView::KillPlayTimerSafe()
{
	mBufferPool->disable();
	mBufferQueue->destroy();
	KillPlayTimer();

	CViewerDoc* pDoc = GetDocument();

	FrmSrc *frmSrc = pDoc->mFrmSrc;
	// Keep the exact last-presented RGB buffer reserved across playback shutdown.
	// Position only the source at the following frame for stepping or resuming.
	if (frmSrc) frmSrc->SetFramePos(pDoc, mStableRgbBufferInfo.ID + 1);
	mStableRgbBufferInfo.ID = QMIN(mStableRgbBufferInfo.ID, pDoc->mFrames - 1);

	mBufferPool->enable(mStableRgbBufferInfo.addr);
	mBufferQueue->init();
	mNewRgbBufferInfoQ->init();
}

cv::Mat CViewerView::CreateRoiMat(int x0, int y0, int w, int h)
{
	int wStride = ROUNDUP_DWORD(w) * QIMG_DST_RGB_BYTES;
	int captBufSize = wStride * h;
	if (mCaptRgbBufSize < captBufSize) {
		if (mCaptRgbBuf)
			_mm_free(mCaptRgbBuf);

		mCaptRgbBufSize = captBufSize;
		mCaptRgbBuf = static_cast<BYTE *>(_mm_malloc(mCaptRgbBufSize, 16));
	}
	qimage_crop(mStableRgbBufferInfo.addr, ROUNDUP_DWORD(mW) * QIMG_DST_RGB_BYTES,
		mCaptRgbBuf, x0 * QIMG_DST_RGB_BYTES, y0, wStride, h);
	cv::Mat roiMat(h, w, CV_8UC3, mCaptRgbBuf, wStride);

	return roiMat;
}

cv::Mat CViewerView::GetRoiMat()
{
	int x0, y0, w, h;
	if (!mSelMode || !mSelRegions.size()) {
		x0 = 0;
		y0 = 0;
		w = mW;
		h = mH;
	} else {
		int xn, yn;
		CRect *selRegion = &mSelRegions[0].mSelRect;
		x0 = selRegion->left;
		xn = selRegion->right;
		y0 = selRegion->top;
		yn = selRegion->bottom;
		w = xn - x0 + 1;
		h = yn - y0 + 1;
	}

	return CreateRoiMat(x0, y0, w, h);
}

namespace {
constexpr UINT_PTR FileLookupTimer = 0x51A2;
}

struct NavigationCache {
	HANDLE watch = INVALID_HANDLE_VALUE;
	q1view::BrowserDirectory snapshot;
	ULONGLONG scannedAt = 0;
	static constexpr ULONGLONG maxAgeMs = 2000;
	~NavigationCache() { if (watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch); }

	std::wstring Lookup(const std::wstring& folder, const CString& current, UINT nChar, const std::atomic_bool& cancel)
	{
		if (cancel) return {};
		// Register before reading. Changes during a scan stay signalled for the next key.
		if (watch == INVALID_HANDLE_VALUE || snapshot.folder != folder || snapshot.error ||
			// Some shares accept a watch but never signal it. Refresh lazily on input.
			GetTickCount64() - scannedAt >= maxAgeMs || WaitForSingleObject(watch, 0) != WAIT_TIMEOUT) {
			if (watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(watch);
			watch = FindFirstChangeNotificationW(folder.c_str(), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME);
			scannedAt = GetTickCount64();
			snapshot = q1view::ReadBrowserDirectoryImpl(folder, false, &cancel);
		}
		if (snapshot.error) return {};
		const auto& files = snapshot.files;
		std::wstring candidate;
		int cur = -1;
		for (int i = 0; i < (int)files.size(); i++) {
			if (current.CompareNoCase(files[i].c_str()) == 0) {
				cur = i;
				break;
			}
		}

		switch (nChar) {
		case VK_PRIOR:
			if (cur > 0)
				candidate = files[cur - 1];
			else if (cur < 0 && !files.empty())
				candidate = files.back();
			break;
		case VK_NEXT:
			if (cur >= 0 && cur + 1 < (int)files.size())
				candidate = files[cur + 1];
			break;
		case VK_HOME:
			if (!files.empty() && cur != 0)
				candidate = files.front();
			break;
		case VK_END:
			if (!files.empty() && cur != (int)files.size() - 1)
				candidate = files.back();
			break;
		}
		return candidate;
	}
};

void CViewerView::QueueFileKey(UINT key, bool remote)
{
	auto* doc = GetDocument();
	if (doc->mPathName.IsEmpty() || doc->mPurePathName.IsEmpty()) return;
	if (mNavigationGeneration != doc->mOpenGeneration) {
		if (mCancelLookup) *mCancelLookup = true;
		mFileKeys.clear();
		mPendingFilePath = {};
		mNavigationCache.reset();
	}
	mNavigationGeneration = doc->mOpenGeneration;
	mFileKeys.push_back({key, remote});
	if (!mPendingFilePath.valid()) StartFileLookup();
}

void CViewerView::StartFileLookup()
{
	auto* doc = GetDocument();
	if (!mNavigationCache) mNavigationCache = std::make_shared<NavigationCache>();
	// A packaged task never joins on future destruction. No worker references the view.
	mCancelLookup = std::make_shared<std::atomic_bool>(false);
	std::packaged_task<std::wstring()> lookup([cache = mNavigationCache, cancel = mCancelLookup,
		folder = std::wstring(doc->mPurePathName.GetString()), current = doc->mPathName,
		key = mFileKeys.front().key] { return cache->Lookup(folder, current, key, *cancel); });
	mPendingFilePath = lookup.get_future();
	try {
		if (!SetTimer(FileLookupTimer, 10, nullptr)) {
			mPendingFilePath = {};
			mFileKeys.clear();
			return;
		}
		mLookupWorkers.Start(mCancelLookup, std::move(lookup));
	} catch (const std::system_error&) {
		mPendingFilePath = {};
		mFileKeys.clear();
	}
}

void CViewerView::CompleteFileLookup()
{
	if (mPendingFilePath.valid() && mPendingFilePath.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
	KillTimer(FileLookupTimer);
	if (!mPendingFilePath.valid()) return;
	auto* pDoc = GetDocument();
	if (mNavigationGeneration != pDoc->mOpenGeneration) {
		mPendingFilePath = {};
		mFileKeys.clear();
		return;
	}
	const auto request = mFileKeys.front();
	mFileKeys.pop_front();
	CString candidate;
	try { candidate = mPendingFilePath.get().c_str(); }
	catch (...) { mNavigationCache.reset(); }
	if (!candidate.IsEmpty()) {
		if (mIsPlaying) KillPlayTimerSafe();
		const LoadLayout previous = pDoc->mLoadLayout;
		pDoc->mLoadLayout = LOAD_FIT_TO_WINDOW;
		BOOL opened = pDoc->OpenNavigatedDocument(candidate);
		pDoc->mLoadLayout = previous;
		if (opened) {
			pDoc->SetPathName(candidate, TRUE);
			if (!request.remote) {
				ViewerSyncInputState input = {};
				switch (request.key) {
				case VK_HOME: input.command = VIEWER_SYNC_FIRST_FILE; break;
				case VK_END: input.command = VIEWER_SYNC_LAST_FILE; break;
				case VK_PRIOR: input.command = VIEWER_SYNC_PREVIOUS_FILE; break;
				case VK_NEXT: input.command = VIEWER_SYNC_NEXT_FILE; break;
				}
				static_cast<CMainFrame*>(AfxGetMainWnd())->BroadcastSyncInput(input);
			}
			mKeyProcessing = true;
			Invalidate(FALSE);
		}
	}
	mNavigationGeneration = pDoc->mOpenGeneration;
	if (!mFileKeys.empty()) StartFileLookup();
}

void CViewerView::ToggleFullScreen()
{
	// In this SDI app the view's parent is CMainFrame.
	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	if (pMainFrm == NULL)
		return;
	HWND hFrame = pMainFrm->GetSafeHwnd();

	const bool entering = !mFullMode;
	MONITORINFO monitorInfo = {};
	monitorInfo.cbSize = sizeof(monitorInfo);
	HMONITOR hMonitor = ::MonitorFromWindow(hFrame, MONITOR_DEFAULTTONEAREST);
	const bool haveMonitorInfo = ::GetMonitorInfo(hMonitor, &monitorInfo) != FALSE;

	CTransitionSnapshotCover transitionCover;
	if (haveMonitorInfo)
		transitionCover.Create(monitorInfo.rcMonitor);

	// Batch the structural full-screen change without LockWindowUpdate. That API
	// can make themed non-client areas flash as classic controls during the frame
	// swap. The snapshot cover keeps DWM's one-frame stale surface out of view
	// without flashing through to the desktop or a black placeholder.
	pMainFrm->SetRedraw(FALSE);
	SetRedraw(FALSE);

	if (entering) {
		mPreFullPlacement.length = sizeof(mPreFullPlacement);
		mHavePreFullPlacement = pMainFrm->GetWindowPlacement(&mPreFullPlacement) != FALSE;
		if (mPreFullPlacement.showCmd == SW_SHOWMINIMIZED || !pMainFrm->IsZoomed())
			mPreFullPlacement.showCmd = SW_SHOWNORMAL;

		mFullMode = true;

		MONITORINFO mi = {};
		mi.cbSize = sizeof(mi);
		HMONITOR hmon = ::MonitorFromWindow(pMainFrm->GetSafeHwnd(), MONITOR_DEFAULTTONEAREST);
		if (haveMonitorInfo || ::GetMonitorInfo(hmon, &mi)) {
			if (haveMonitorInfo)
				mi = monitorInfo;
			CRect rc(mi.rcMonitor);
			pMainFrm->SetMenu(NULL);
			pMainFrm->ModifyStyle(
				WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX,
				WS_POPUP, 0);
			pMainFrm->SetWindowPos(&CWnd::wndTop, rc.left, rc.top,
				rc.Width(), rc.Height(),
				SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOREDRAW | SWP_NOCOPYBITS);
		}
	} else {
		mFullMode = false;
		pMainFrm->RestoreApplicationMenu();
		pMainFrm->ModifyStyle(WS_POPUP,
			WS_OVERLAPPED | WS_CAPTION | FWS_ADDTOTITLE |
			WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_THICKFRAME,
			0);
		GetDocument()->UpdateMenu();
		if (mHavePreFullPlacement && mPreFullPlacement.showCmd != SW_SHOWMAXIMIZED) {
			const CRect rc(mPreFullPlacement.rcNormalPosition);
			pMainFrm->SetWindowPos(NULL, rc.left, rc.top,
				rc.Width(), rc.Height(),
				SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED |
				SWP_NOREDRAW | SWP_NOCOPYBITS);
		} else if (mHavePreFullPlacement) {
			pMainFrm->SetWindowPlacement(&mPreFullPlacement);
		} else {
			pMainFrm->ShowWindow(SW_RESTORE);
		}
		pMainFrm->SetWindowPos(NULL, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
			SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOREDRAW | SWP_NOCOPYBITS);
	}

	pMainFrm->RecalcLayout(TRUE);
	FitToWindow();
	pMainFrm->SetRedraw(TRUE);
	SetRedraw(TRUE);
	pMainFrm->SetForegroundWindow();
	pMainFrm->RedrawWindow(NULL, NULL,
		RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME | RDW_ERASE);
	::DwmFlush();
	transitionCover.Destroy();
	::DwmFlush();
}

void CViewerView::ToggleHelp()
{
	// Help is now a full-window overlay owned by the frame (issue #79) rather than
	// a panel painted inside this view's (drawer-shifted) image column.
	CMainFrame *pFrame = DYNAMIC_DOWNCAST(CMainFrame, GetParentFrame());
	if (pFrame)
		pFrame->ToggleHelpOverlay();
}

UINT CViewerView::GetDisplayOptions() const
{
	UINT options = 0;
	if (mHexMode)
		options |= VIEWER_DISPLAY_HEX_PIXEL;
	if (mYMode)
		options |= VIEWER_DISPLAY_Y_ONLY;
	if (mScalingMode == q1::ImageScalingMode::Smooth)
		options |= VIEWER_DISPLAY_INTERPOLATE;
	else if (mScalingMode == q1::ImageScalingMode::PixelExact)
		options |= VIEWER_DISPLAY_PIXEL_EXACT;
	if (mShowCoord)
		options |= VIEWER_DISPLAY_COORDINATES;
	if (mShowBoxInfo)
		options |= VIEWER_DISPLAY_BOX_INFO;
	if (mShowSourceYuv)
		options |= VIEWER_DISPLAY_SOURCE_YUV;

	return options;
}

CString CViewerView::GetScalingStatusLabel() const
{
	if (mScalingMode == q1::ImageScalingMode::Smooth)
		return _T("Smooth");
	if (mScalingMode == q1::ImageScalingMode::PixelExact)
		return _T("Pixel");

	CString label(_T("Auto"));
	if (mN >= ZOOM_GRID_START) {
		label.AppendChar(0x2192);
		label += _T("Pixel");
	}
	return label;
}

void CViewerView::ShowScalingFeedback()
{
	switch (mScalingMode) {
	case q1::ImageScalingMode::Smooth:
		mScalingToast = _T("Scaling: Smooth (Bilinear)");
		break;
	case q1::ImageScalingMode::PixelExact:
		mScalingToast = _T("Scaling: Pixel Exact");
		break;
	default:
		mScalingToast = _T("Scaling: Auto");
		break;
	}
	KillTimer(SCALING_TOAST_TIMER);
	SetTimer(SCALING_TOAST_TIMER, 1500, NULL);
}

void CViewerView::SetScalingMode(q1::ImageScalingMode mode, bool showFeedback,
	bool broadcast)
{
	const bool changed = mScalingMode != mode;
	mScalingMode = mode;
	mStaticScaleValid = false;

	CMainFrame *pMainFrm = DYNAMIC_DOWNCAST(CMainFrame, GetParentFrame());
	if (pMainFrm) {
		pMainFrm->CheckScalingRadio(static_cast<int>(mScalingMode));
		pMainFrm->UpdateMagnication(mN, mWDst, mHDst);
	}
	if (showFeedback)
		ShowScalingFeedback();
	Invalidate(FALSE);

	if (changed && broadcast)
		BroadcastDisplayOptions();
}

void CViewerView::CycleScalingMode()
{
	SetScalingMode(q1::NextImageScalingMode(mScalingMode));
}

void CViewerView::DrawScalingToast(CDC *pDC)
{
	if (mScalingToast.IsEmpty() || mWCanvas <= 0 || mHCanvas <= 0)
		return;

	CFont *oldFont = pDC->SelectObject(CFont::FromHandle(
		mUiFonts.Get(q1view::WindowsUiFontRole::Command, m_hWnd)));
	pDC->SetBkMode(TRANSPARENT);
	pDC->SetTextColor(Q1UI_COLOR_OVERLAY_TEXT);

	CRect textRect(0, 0, 0, 0);
	pDC->DrawText(mScalingToast, &textRect, DT_SINGLELINE | DT_CALCRECT);
	textRect.OffsetRect((mWCanvas - textRect.Width()) / 2, 16);
	CRect bgRect(textRect);
	bgRect.InflateRect(12, 7);
	pDC->FillSolidRect(bgRect, Q1UI_COLOR_OVERLAY);
	pDC->DrawText(mScalingToast, &textRect, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
	pDC->SelectObject(oldFont);
}

void CViewerView::BroadcastDisplayOptions()
{
	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	ViewerSyncInputState input = {};
	input.command = VIEWER_SYNC_DISPLAY_OPTIONS;
	input.first = GetDisplayOptions();
	pMainFrm->BroadcastSyncInput(input);
}

void CViewerView::ApplyPlaybackState(bool play)
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc || pDoc->mDocState == DOC_JUSTLOAD)
		return;

	if (PendingVideoFrame() >= 0) {
		mPlayAfterSeek = play;
		return;
	}
	if (play) {
		if (!mIsPlaying) {
			if (PlaybackEnded(pDoc) &&
					RequestScene(0, true) < 0) {
				return;
			}
			SetPlayTimer(pDoc);
		}
	} else if (mIsPlaying) {
		KillPlayTimerSafe();
	}

	mKeyProcessing = true;
	Invalidate(FALSE);
}

void CViewerView::ApplySyncInput(const ViewerSyncInputState &input)
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc || pDoc->mDocState == DOC_JUSTLOAD)
		return;

	int result = -1;
	switch (input.command) {
	case VIEWER_SYNC_SEEK_FRAME: {
		bool wasPlaying = mIsPlaying || mPlayAfterSeek;
		if (mIsPlaying)
			KillPlayTimerSafe();
		result = RequestScene(static_cast<int>(input.first), wasPlaying, input.second != 0);
		if (PendingVideoFrame() < 0 && wasPlaying && pDoc->mCurFrameID < pDoc->mFrames - 1)
			SetPlayTimer(pDoc);
		break;
	}
	case VIEWER_SYNC_FIRST_FILE:
	case VIEWER_SYNC_LAST_FILE:
	case VIEWER_SYNC_PREVIOUS_FILE:
	case VIEWER_SYNC_NEXT_FILE: {
		if (mIsPlaying)
			KillPlayTimerSafe();
		UINT key = VK_PRIOR;
		if (input.command == VIEWER_SYNC_FIRST_FILE)
			key = VK_HOME;
		else if (input.command == VIEWER_SYNC_LAST_FILE)
			key = VK_END;
		else if (input.command == VIEWER_SYNC_NEXT_FILE)
			key = VK_NEXT;
		QueueFileKey(key, true);
		break;
	}
	case VIEWER_SYNC_VIEW_STATE:
		ApplyViewState(static_cast<float>(input.scalar),
			static_cast<float>(input.x), static_cast<float>(input.y));
		return;
	case VIEWER_SYNC_ROTATE:
		pDoc->Rotate90();
		return;
	case VIEWER_SYNC_PLAYBACK:
		ApplyPlaybackState(input.first != 0);
		return;
	case VIEWER_SYNC_DISPLAY_OPTIONS:
		mHexMode = (input.first & VIEWER_DISPLAY_HEX_PIXEL) != 0;
		mYMode = (input.first & VIEWER_DISPLAY_Y_ONLY) != 0;
		if (input.first & VIEWER_DISPLAY_PIXEL_EXACT)
			mScalingMode = q1::ImageScalingMode::PixelExact;
		else if (input.first & VIEWER_DISPLAY_INTERPOLATE)
			mScalingMode = q1::ImageScalingMode::Smooth;
		else
			mScalingMode = q1::ImageScalingMode::Auto;
		mStaticScaleValid = false;
		{
			CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
			pMainFrm->CheckScalingRadio(static_cast<int>(mScalingMode));
			pMainFrm->UpdateMagnication(mN, mWDst, mHDst);
		}
		mShowCoord = (input.first & VIEWER_DISPLAY_COORDINATES) != 0;
		mShowBoxInfo = (input.first & VIEWER_DISPLAY_BOX_INFO) != 0;
		mShowSourceYuv = (input.first & VIEWER_DISPLAY_SOURCE_YUV) != 0;
		mRgbFormat = mHexMode ? mRgbHex : mRgbDec;
		mKeyProcessing = true;
		Invalidate(FALSE);
		return;
	default:
		return;
	}

	if (result < 0)
		return;

	mKeyProcessing = true;
	Invalidate(FALSE);
}

bool CViewerView::HandleNavigationKey(UINT nChar)
{
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc || pDoc->mPathName.IsEmpty()) return false;
	ViewerSyncInputState input = {};
	int result = -1;
	bool stoppedPlayback = false;
	const long pending = PendingVideoFrame();
	const long cursor = pending >= 0 ? pending : pDoc->mCurFrameID;

	switch (nChar) {
	case VK_LEFT:
		if (!mIsPlaying)
			result = RequestScene(cursor - 1, mPlayAfterSeek, true, -1);
		break;
	case VK_RIGHT:
		if (!mIsPlaying)
			result = RequestScene(cursor + 1, mPlayAfterSeek, true, 1);
		break;
	case VK_HOME:
		if (mIsPlaying) {
			KillPlayTimerSafe();
			stoppedPlayback = true;
		}
		if (pDoc->mFrames > 1) {
			result = RequestScene(0, false);
		} else QueueFileKey(VK_HOME, false);
		break;
	case VK_END:
		if (mIsPlaying) {
			KillPlayTimerSafe();
			stoppedPlayback = true;
		}
		if (pDoc->mFrames > 1) {
			result = RequestScene(pDoc->mFrames - 1, false);
		} else QueueFileKey(VK_END, false);
		break;
	case VK_PRIOR:
		if (mIsPlaying) {
			KillPlayTimerSafe();
			stoppedPlayback = true;
		}
		QueueFileKey(VK_PRIOR, false);
		break;
	case VK_NEXT:
		if (mIsPlaying) {
			KillPlayTimerSafe();
			stoppedPlayback = true;
		}
		QueueFileKey(VK_NEXT, false);
		break;
	default:
		return false;
	}

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	if (stoppedPlayback) {
		ViewerSyncInputState playback = {};
		playback.command = VIEWER_SYNC_PLAYBACK;
		playback.first = FALSE;
		pMainFrm->BroadcastSyncInput(playback);
	}

	if (result >= 0) {
		if (input.command == 0) {
			input.command = VIEWER_SYNC_SEEK_FRAME;
			input.first = result;
			input.second = nChar == VK_LEFT || nChar == VK_RIGHT;
		}
		pMainFrm->BroadcastSyncInput(input);
		mKeyProcessing = PendingVideoFrame() < 0;
		// The completion message invalidates the new frame. Presenting the
		// old one here first can cost an extra refresh on every key repeat.
		if (mKeyProcessing) Invalidate(FALSE);
	}

	return true;
}

void CViewerView::OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags)
{
	// These keys work even before a document is loaded.
	switch (nChar) {
	case VK_RETURN:
		ToggleFullScreen();
		goto OnKeyDefault;
	case VK_OEM_2: // '?'/'/' key on a US keyboard.
		ToggleHelp();
		goto OnKeyDefault;
	case 'S':
		ToggleSelMode();
		goto OnKeyDefault;
	}

	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc || pDoc->mDocState == DOC_JUSTLOAD)
		goto OnKeyDefault;

	if (mKeyProcessing && PendingVideoFrame() < 0)
		return;

	if (HandleNavigationKey(nChar))
		goto OnKeyDefault;

	CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
	switch (nChar) {
	case VK_SPACE:
		// No lock is needed here; playback callbacks are marshalled to the UI thread.
		// An explicit user toggle supersedes any queued autoplay request.
		pDoc->mAutoplayAfterPresent = false;
		pDoc->mAutoplayMessagePending = false;
		if (PendingVideoFrame() >= 0) {
			mPlayAfterSeek = !mPlayAfterSeek;
		} else if (!mIsPlaying) {
			if (PlaybackEnded(pDoc)) {
				int ret = RequestScene(0, true);
				if (ret < 0)
					break;
			}

			SetPlayTimer(pDoc);
		} else {
			KillPlayTimerSafe();
		}
		{
			ViewerSyncInputState input = {};
			input.command = VIEWER_SYNC_PLAYBACK;
			input.first = (mIsPlaying || mPlayAfterSeek) ? TRUE : FALSE;
			pMainFrm->BroadcastSyncInput(input);
		}
		break;
	case 'H': // Toggle hexadecimal pixel values.
		mHexMode = !mHexMode;
		mRgbFormat = mHexMode ? mRgbHex : mRgbDec;
		BroadcastDisplayOptions();
		break;
	case 'Y': // Show only the luma channel.
		mYMode = !mYMode;
		BroadcastDisplayOptions();
		break;
	case 'V': // Toggle source-native YUV values for raw YUV input.
		mShowSourceYuv = !mShowSourceYuv;
		BroadcastDisplayOptions();
		break;
	case 'I':
		CycleScalingMode();
		break;
	case 'M':
		ToggleMute();
		break;
	case 'R':
		pDoc->Rotate90();
		{
			ViewerSyncInputState input = {};
			input.command = VIEWER_SYNC_ROTATE;
			pMainFrm->BroadcastSyncInput(input);
		}
		goto OnKeyDefault;
	case 'C':
		mShowCoord = !mShowCoord;
		BroadcastDisplayOptions();
		break;
	case 'B':
		mShowBoxInfo = !mShowBoxInfo;
		BroadcastDisplayOptions();
		break;
	case 'N':
		pDoc->NextCs();
		{
			ViewerSyncInputState input = {};
			input.command = VIEWER_SYNC_COLOR_SPACE;
			input.first = pDoc->mColorSpace;
			pMainFrm->BroadcastSyncInput(input);
		}
		break;
	case 'D': // Cycle to the next preset resolution (raw input only).
		pMainFrm->NextResolution();
		break;
	}

	// Most shortcuts affect shared document/view state, so refresh once at the end.
	mKeyProcessing = true;
	Invalidate(FALSE);

OnKeyDefault:

	CView::OnKeyDown(nChar, nRepCnt, nFlags);
}

void CViewerView::OnDestroy()
{
	KillTimer(FileLookupTimer);
	mLookupWorkers.Stop();
	CView::OnDestroy();

	mBufferPool->disable();
	mBufferQueue->destroy();
	KillPlayTimer();
	mDxgiPresenter->Reset();
}

int CViewerView::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	if (CView::OnCreate(lpCreateStruct) == -1)
		return -1;

	ModifyStyleEx(WS_EX_CLIENTEDGE, 0, SWP_FRAMECHANGED);

	// First lifecycle point where the view can safely reach its document.
	CViewerDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc)
		goto OnCreateDefault;

	mBufferPool = pDoc->mBufferPool;
	mBufferQueue = pDoc->mBufferQueue;

OnCreateDefault:
	return 0;
}

void CViewerView::OnSize(UINT nType, int cx, int cy)
{
	CView::OnSize(nType, cx, cy);

	mWClient = cx;
	mHClient = cy;

	mWCanvas = mWClient;
	if (mHProgress > 0)
		mHProgress = q1view::WindowsUiPixels(22, q1view::WindowsUiDpi(m_hWnd), q1view::WindowsUiSettings().Scale());
	mHCanvas = max(0, mHClient - mHProgress);

	mXDst = q1::DeterminDestPos(mWCanvas, mWDst, mXOff, mN);
	mYDst = q1::DeterminDestPos(mHCanvas, mHDst, mYOff, mN);

	mRcProgress.SetRect(0, mHCanvas, mWClient, mHClient);
}

LRESULT CViewerView::OnAppearanceChanged(WPARAM canvasChanged, LPARAM)
{
	if (canvasChanged) mStaticScaleValid = false;
	mBarColor = Q1UI_COLOR_ACCENT;
	Invalidate(FALSE);
	return 0;
}

LRESULT CViewerView::OnTypographyChanged(WPARAM, LPARAM)
{
	OnSize(SIZE_RESTORED, mWClient, mHClient);
	Invalidate(FALSE);
	return 0;
}

void CViewerView::CompleteVideoSeek()
{
	auto* doc = GetDocument();
	auto* video = dynamic_cast<VidCapFrmSrc*>(doc->mFrmSrc);
	if (video && video->seek.pending() >= 0 && !video->seek.complete()) return;
	KillTimer(VideoSeekTimer);
	const bool play = mPlayAfterSeek;
	mPlayAfterSeek = false;
	if (!video || video->seek.pending() < 0) return;
	const long target = video->seek.pending();
	const long requested = video->seek.requested();
	const int direction = video->seek.requestedDirection();
	const bool ok = doc->SeekScene(target) >= 0;
	if (ok) Invalidate(FALSE);
	// Repeats may already be covered by the frame reached across a gap.
	const bool covered = ok && doc->mCurFrameID != target &&
		((direction > 0 && requested <= doc->mCurFrameID) || (direction < 0 && requested >= doc->mCurFrameID));
	if (requested != target && !covered) {
		RequestScene(requested, play, true, direction);
		if (ok) UpdateWindow();
		return;
	}
	if (play && (ok || target != doc->mCurFrameID) && !PlaybackEnded(doc))
		SetPlayTimer(doc);
}

void CViewerView::OnTimer(UINT_PTR nIDEvent)
{
	if (nIDEvent == VideoSeekTimer) { CompleteVideoSeek(); return; }
	if (nIDEvent == FileLookupTimer) { CompleteFileLookup(); return; }
	if (nIDEvent == SCALING_TOAST_TIMER) {
		KillTimer(SCALING_TOAST_TIMER);
		mScalingToast.Empty();
		Invalidate(FALSE);
		return;
	}
	CView::OnTimer(nIDEvent);
}

LRESULT CViewerView::WindowProc(UINT message, WPARAM wp, LPARAM lp)
{
	if (message == WM_VIEWER_SEEK_READY) {
		if (m_pDocument && PendingVideoFrame() >= 0) CompleteVideoSeek();
		return 0;
	}
	if (message == WM_INITMENUPOPUP && !HIWORD(lp)) {
		if (reinterpret_cast<HMENU>(wp) == mMouseMenu.GetSafeHmenu()) {
			mMouseMenu.CheckMenuItem(ID_SELECTION_MODE, MF_BYCOMMAND | (mSelMode ? MF_CHECKED : MF_UNCHECKED));
			auto* frame = static_cast<CMainFrame*>(GetParentFrame());
			mMouseMenu.CheckMenuItem(ID_SYNC_INPUT, MF_BYCOMMAND | (frame->IsSyncInputEnabled() ? MF_CHECKED : MF_UNCHECKED));
		}
		mUiPopupMenus.SyncPopup(m_hWnd, reinterpret_cast<HMENU>(wp));
		return 0;
	}
	if (message == WM_MEASUREITEM && mUiPopupMenus.Measure(reinterpret_cast<MEASUREITEMSTRUCT*>(lp))) return TRUE;
	if (message == WM_DRAWITEM && mUiPopupMenus.Draw(reinterpret_cast<DRAWITEMSTRUCT*>(lp))) return TRUE;
	if (message == WM_MENUCHAR) {
		LRESULT result;
		if (mUiPopupMenus.MenuChar(LOWORD(wp), reinterpret_cast<HMENU>(lp), result)) return result;
	}
	return CView::WindowProc(message, wp, lp);
}

void CViewerView::OnRButtonUp(UINT nFlags, CPoint point)
{
	if ((!mRcVolume.IsRectEmpty() && mRcVolume.PtInRect(point)) ||
		(!mRcMute.IsRectEmpty()   && mRcMute.PtInRect(point))) {
		ToggleMute();
		return;
	}

	CPoint screenPoint = point;

	ClientToScreen(&screenPoint);
	mMouseMenu.TrackPopupMenu(TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON,
		screenPoint.x, screenPoint.y, this);

	CView::OnRButtonUp(nFlags, point);
}

void CViewerView::ToggleSelMode()
{
	UINT nFlags = MF_BYCOMMAND;
	mSelMode = !mSelMode;
	if (!mSelMode) {
		mPointS.Init();
		mPointE.Init();
		Invalidate(FALSE);
	}
	nFlags |= mSelMode ? MF_CHECKED : MF_UNCHECKED;
	mMouseMenu.CheckMenuItem(ID_SELECTION_MODE, nFlags);
}

void CViewerView::OnMouseMenu(UINT nID)
{
	switch (nID) {
	case ID_SELECTION_MODE:
		ToggleSelMode();
		break;
	case ID_SYNC_INPUT: {
		CMainFrame *pMainFrm = static_cast<CMainFrame *>(AfxGetMainWnd());
		pMainFrm->ToggleSyncInput();
		UINT nFlags = MF_BYCOMMAND |
			(pMainFrm->IsSyncInputEnabled() ? MF_CHECKED : MF_UNCHECKED);
		mMouseMenu.CheckMenuItem(nID, nFlags);
		break;
	}
	default:
		break;
	}
}

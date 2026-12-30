
// MainFrm.cpp : implementation of the CMainFrame class
//

#include "stdafx.h"
#include "Comparator.h"

#include "ComparatorDoc.h"
#include "ComparatorView.h"
#include "ComparatorViews.h"
#include "MainFrm.h"
#include "AnalysisLayout.h"

#include "FrmsInfoView.h"
#include "FrmInfoView.h"
#include "PosInfoView.h"

#include "FrmCmpInfo.h"
#include "FileScanThread.h"

#include "CustomSizeDlg.h"
#include "CustomFpsDlg.h"
#include "qimage_util.h"

#include <QImageStr.h>
#include <QViewerCmn.h>
#include <QDebug.h>
#include "Q1ViewVersion.h"
#include "Q1UiHelpWin.h"
#include "Q1UiAppearanceMenuWin.h"

#include <algorithm>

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

// CMainFrame

IMPLEMENT_DYNCREATE(CMainFrame, CFrameWnd)

BEGIN_MESSAGE_MAP(CMainFrame, CFrameWnd)
	ON_MESSAGE_VOID(WM_IDLEUPDATECMDUI, CMainFrame::OnIdleUpdateCmdUI)
	ON_WM_MEASUREITEM()
	ON_WM_DRAWITEM()
	ON_WM_INITMENUPOPUP()
	ON_WM_MENUCHAR()
	ON_COMMAND_RANGE(ID_RESOLUTION_START, ID_RESOLUTION_END, CMainFrame::OnResolutionChange)
	ON_COMMAND_RANGE(ID_METRIC_START, ID_METRIC_END, CMainFrame::OnMetricChange)
	ON_COMMAND_RANGE(ID_FPS_START, ID_FPS_END, &CMainFrame::OnFpsChange)
	ON_COMMAND_RANGE(ID_VIEWS_START, ID_VIEWS_END, &CMainFrame::OnViewsChange)
	ON_COMMAND_RANGE(ID_OPTIONS_START, ID_OPTIONS_END, &CMainFrame::OnOptionsChange)
	ON_COMMAND(ID_COMPARATOR_HELP, &CMainFrame::OnHelp)
	ON_WM_SIZE()
	ON_WM_MOVE()
	ON_MESSAGE(q1view::WM_UI_TYPOGRAPHY_CHANGED, &CMainFrame::OnTypographyChanged)
	ON_MESSAGE(q1view::WM_UI_APPEARANCE_CHANGED, &CMainFrame::OnAppearanceChanged)
	ON_WM_TIMER()
	ON_WM_DESTROY()
	ON_WM_CREATE()
	ON_MESSAGE(WM_OPEN_PENDING_FILE, &CMainFrame::OnOpenPendingFile)
	ON_MESSAGE(WM_RELOAD_PANE, &CMainFrame::OnReloadPane)
END_MESSAGE_MAP()

// ---------------------------------------------------------------------------
// CHelpOverlay: full-window, layered shortcut/help overlay (issue #79)
// ---------------------------------------------------------------------------

BEGIN_MESSAGE_MAP(CHelpOverlay, CWnd)
	ON_WM_LBUTTONDOWN()
	ON_WM_ERASEBKGND()
	ON_WM_MOUSEWHEEL()
END_MESSAGE_MAP()

// Target size of the centered shortcut panel (clamped to the window).
static std::vector<q1view::WindowsUiHelpRow> BuildHelpRows(const q1view::WindowsUiCommandContext& context)
{
	std::vector<q1view::WindowsUiHelpRow> rows = {
		{L"?", L"Show or hide this panel"},
		{L"Drag & Drop", L"Open a source in a pane"},
		{L"Mouse Wheel", L"Zoom in or out; high zoom shows pixel values"},
		{L"Left/Right", L"Previous or next video frame"},
		{L"Space", L"Play or pause"},
		{L"H", L"Toggle hex pixel values"},
		{L"I", L"Interpolate pixels"},
		{L"D", L"Toggle pink diff overlay (grid + dots)"},
		{L"C", L"Toggle cursor pixel coordinates"},
		{L"S", L"Toggle selection mode (drag a synced region)"},
		{L"Esc", L"Clear the selection rectangle"},
		{L"Right click", L"Selection commands"},
		{L"Tab / Space", L"Focus the source format button / open its menu"},
		{L"Click timeline", L"Seek to an available source frame"}
	};
	const auto clear = q1view::WindowsUiResolveCommand(q1view::WindowsUiCommand::ClearSelection, context);
	if (!clear.enabled) rows[10].description += std::wstring(L" - Unavailable: ") + clear.unavailable;
	q1view::WindowsUiCommandContext decoded; decoded.rawInput = false;
	rows.push_back({L"Source format", std::wstring(q1view::WindowsUiResolveCommand(q1view::WindowsUiCommand::RawInput, decoded).unavailable) + L"; decoded-source buttons are disabled"});
	return rows;
}

BOOL CHelpOverlay::CreateOverlay(CWnd *pParent)
{
	mOwner = pParent;
	// Top-level layered popup owned by the frame: composites reliably across
	// Windows versions, stays above the frame, and never steals focus (so '?' /
	// the Help menu can toggle it back off).
	LPCTSTR cls = AfxRegisterWndClass(0, ::LoadCursor(NULL, IDC_ARROW), NULL, NULL);
	return CreateEx(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
		cls, _T(""), WS_POPUP, CRect(0, 0, 0, 0), pParent, 0);
}

bool CHelpOverlay::OwnerScreenRect(CRect &rc) const
{
	if (!mOwner || !::IsWindow(mOwner->GetSafeHwnd()))
		return false;
	static_cast<CMainFrame*>(mOwner)->GetContentRect(rc);
	mOwner->ClientToScreen(&rc);
	return true;
}

void CHelpOverlay::Toggle()
{
	if (!GetSafeHwnd())
		return;
	if (IsShown()) {
		Hide();
		return;
	}
	CRect rc;
	if (!OwnerScreenRect(rc))
		return;
	mScrollOffset = 0;
	MoveWindow(&rc, FALSE);            // screen coords for a top-level window
	ShowWindow(SW_SHOWNA);             // show without activating
	Render();
}

void CHelpOverlay::Hide()
{
	if (IsShown())
		ShowWindow(SW_HIDE);
}

void CHelpOverlay::Relayout()
{
	CRect rc;
	if (!GetSafeHwnd() || !OwnerScreenRect(rc))
		return;
	MoveWindow(&rc, FALSE);
	if (IsShown())
		Render();
}

void CHelpOverlay::Render()
{
	CRect rc;
	GetClientRect(&rc);
	int W = rc.Width(), H = rc.Height();
	if (W <= 0 || H <= 0)
		return;

	BITMAPINFO bmi = {};
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = W;
	bmi.bmiHeader.biHeight = -H;          // top-down
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	void *bits = NULL;
	HDC screen = ::GetDC(NULL);
	HBITMAP dib = ::CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
	if (!dib) {
		::ReleaseDC(NULL, screen);
		return;
	}
	HDC mem = ::CreateCompatibleDC(screen);
	HBITMAP oldbmp = (HBITMAP)::SelectObject(mem, dib);

	// 1) Dim scrim over the whole window. Premultiplied alpha: black so the RGB is
	// 0 regardless of alpha; only the alpha byte carries the dimming.
	const BYTE kScrimAlpha = 140;
	BYTE *px = static_cast<BYTE *>(bits);
	for (int i = 0; i < W * H; i++) {
		px[i * 4 + 0] = 0;
		px[i * 4 + 1] = 0;
		px[i * 4 + 2] = 0;
		px[i * 4 + 3] = kScrimAlpha;
	}

	// 2) Opaque shortcut panel centered on the whole window (clamped to fit).
	const UINT dpi = q1view::WindowsUiDpi(mOwner->GetSafeHwnd());
	const double textScale = q1view::WindowsUiSettings().Scale();
	int pw = std::min(W - 24, q1view::WindowsUiPixels(640, dpi));
	int ph = std::min(H - 24, q1view::WindowsUiPixels(420, dpi, textScale));
	if (pw < 80) pw = W;
	if (ph < 80) ph = H;
	CRect panel((W - pw) / 2, (H - ph) / 2, 0, 0);
	panel.right = panel.left + pw;
	panel.bottom = panel.top + ph;

	CDC dc;
	dc.Attach(mem);
	dc.FillSolidRect(panel, Q1UI_COLOR_SURFACE);
	CPen border(PS_SOLID, 1, Q1UI_COLOR_BORDER);
	CPen *prevPen = dc.SelectObject(&border);
	dc.SelectStockObject(NULL_BRUSH);
	dc.Rectangle(panel);
	dc.SelectObject(prevPen);

	const int W_MARGIN = 18, H_MARGIN = 14;
	CRect textRc(panel.left + W_MARGIN, panel.top + H_MARGIN,
		panel.right - W_MARGIN, panel.bottom - H_MARGIN);
	dc.SetBkMode(TRANSPARENT);
	dc.SetTextColor(Q1UI_COLOR_TEXT);
	CString version = _T("Version "); version += Q1ViewGetProductVersion();
	mMaxScroll = q1view::DrawWindowsUiHelp(dc.GetSafeHdc(), textRc, L"Comparator shortcuts",
		static_cast<LPCTSTR>(version), BuildHelpRows([&] {
			q1view::WindowsUiCommandContext context;
			auto* doc = static_cast<CComparatorDoc*>(static_cast<CMainFrame*>(GetOwner())->GetActiveDocument());
			context.selection = doc && (doc->mHasSelection || doc->mSelecting); return context;
		}()), mHelpFonts, dpi, textScale, mScrollOffset);
	dc.Detach();

	// 3) GDI leaves the alpha byte at the scrim value; force the panel opaque. Its
	// colors are opaque (surface/text), so premultiplied == raw -- no rescale.
	int x0 = std::max(0, (int)panel.left), x1 = std::min(W, (int)panel.right);
	int y0 = std::max(0, (int)panel.top), y1 = std::min(H, (int)panel.bottom);
	for (int y = y0; y < y1; y++) {
		BYTE *row = px + (size_t)y * W * 4;
		for (int x = x0; x < x1; x++)
			row[x * 4 + 3] = 255;
	}

	CRect wr;
	GetWindowRect(&wr);
	POINT ptDst = { wr.left, wr.top };   // top-level window's screen position
	SIZE size = { W, H };
	POINT ptSrc = { 0, 0 };
	BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
	::UpdateLayeredWindow(m_hWnd, screen, &ptDst, &size, mem, &ptSrc, 0, &bf, ULW_ALPHA);

	::SelectObject(mem, oldbmp);
	::DeleteDC(mem);
	::DeleteObject(dib);
	::ReleaseDC(NULL, screen);
}

void CHelpOverlay::OnLButtonDown(UINT /*nFlags*/, CPoint /*point*/)
{
	Hide();   // click anywhere dismisses the overlay
}

LRESULT CMainFrame::OnTypographyChanged(WPARAM, LPARAM)
{
	q1view::WindowsUiSettings().Refresh();
	DrawMenuBar();
	SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	SendMessageToDescendants(q1view::WM_UI_TYPOGRAPHY_CHANGED);
	CRect client; GetClientRect(&client);
	OnSize(SIZE_RESTORED, client.Width(), client.Height());
	mHelpOverlay.Relayout();
	if (auto doc = static_cast<CComparatorDoc*>(GetActiveDocument())) {
		if (doc->mPosInfoView) doc->mPosInfoView->ConfigureScrollSizes(doc);
	}
	RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	return 0;
}

LRESULT CMainFrame::OnAppearanceChanged(WPARAM, LPARAM)
{
	q1view::WindowsUiAppearanceState().RefreshSystem();
	const COLORREF canvas = Q1UI_COLOR_CANVAS_BG;
	const bool canvasChanged = canvas != mAppliedCanvasColor;
	mAppliedCanvasColor = canvas;
	mUiFrame.RefreshSettings(); mUiFrame.Sync();
	SendMessageToDescendants(q1view::WM_UI_APPEARANCE_CHANGED, canvasChanged);
	mHelpOverlay.Relayout();
	RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	return 0;
}

void CMainFrame::DrawMenuBar()
{
	if (mUiFrame.Initialized()) { mUiFrame.Sync(); RecalcLayout(); return; }
	mUiMenus.Sync(m_hWnd, ::GetMenu(m_hWnd));
	CFrameWnd::DrawMenuBar();
}

void CMainFrame::OnMeasureItem(int id, LPMEASUREITEMSTRUCT item)
{ if (!mUiMenus.Measure(item)) CFrameWnd::OnMeasureItem(id, item); }

void CMainFrame::OnDrawItem(int id, LPDRAWITEMSTRUCT item)
{ if (!mUiMenus.Draw(item)) CFrameWnd::OnDrawItem(id, item); }

void CMainFrame::OnInitMenuPopup(CMenu* menu, UINT index, BOOL system)
{
	CFrameWnd::OnInitMenuPopup(menu, index, system);
	if (!system) mUiMenus.Sync(m_hWnd, GetMenu() ? GetMenu()->GetSafeHmenu() : nullptr, mUiFrame.Custom());
}

LRESULT CMainFrame::OnMenuChar(UINT character, UINT flags, CMenu* menu)
{
	LRESULT result;
	if (mUiMenus.MenuChar(character, menu->GetSafeHmenu(), result)) return result;
	return CFrameWnd::OnMenuChar(character, flags, menu);
}

BOOL CHelpOverlay::OnMouseWheel(UINT, short delta, CPoint)
{
	mScrollOffset = std::max(0, std::min(mMaxScroll, mScrollOffset -
		MulDiv(delta, q1view::WindowsUiPixels(60, q1view::WindowsUiDpi(m_hWnd)), WHEEL_DELTA)));
	Render();
	return TRUE;
}

BOOL CHelpOverlay::HandleNavigation(MSG* message)
{
	if (!IsShown() || !message) return FALSE;
	if (message->message == WM_KEYDOWN && message->wParam == VK_ESCAPE) { Hide(); return TRUE; }
	CRect client; GetClientRect(&client);
	if (!q1view::WindowsUiHelpNavigation(message, std::max(1, client.Height() * 2 / 3), mMaxScroll, mScrollOffset)) return FALSE;
	Render();
	return TRUE;
}

BOOL CMainFrame::PreTranslateMessage(MSG* message)
{
	if (mUiFrame.Translate(message)) return TRUE;
	if (mHelpOverlay.HandleNavigation(message)) return TRUE;
	return CFrameWnd::PreTranslateMessage(message);
}

BOOL CHelpOverlay::OnEraseBkgnd(CDC * /*pDC*/)
{
	return TRUE;   // content comes from UpdateLayeredWindow, not WM_PAINT
}

CMainFrame::CMainFrame()
: mSplitMargin(0)
, mSplitBarW(0)
, mMetricIdx(METRIC_PSNR_IDX)
, mNumOfViews(COMPARER_DEF_VIEWS)
{
	// Restore the last-selected metric (which encodes the LPIPS backbone choice,
	// issue #75). Clamp in case the metric table shrank since it was written.
	int savedMetric = AfxGetApp()->GetProfileInt(_T("Comparator"), _T("MetricIdx"), METRIC_PSNR_IDX);
	if (savedMetric >= 0 && savedMetric < METRIC_COUNT)
		mMetricIdx = savedMetric;

	mResolutionMenu.CreatePopupMenu();
	mMetricMenu.CreatePopupMenu();
	mFpsMenu.CreatePopupMenu();
	mViewsMenu.CreatePopupMenu();
	mOptionsMenu.CreatePopupMenu();
}

CMainFrame::~CMainFrame()
{
	mViewsMenu.DestroyMenu();
	mFpsMenu.DestroyMenu();
	mMetricMenu.DestroyMenu();
	mResolutionMenu.DestroyMenu();
	mOptionsMenu.DestroyMenu();
}

LRESULT CMainFrame::WindowProc(UINT message, WPARAM wp, LPARAM lp)
{
	if (message == WM_COMPARATOR_SEEK_READY) {
		auto* doc = static_cast<CComparatorDoc*>(GetActiveDocument());
		if (!doc || !doc->HasPendingSeek()) return 0;
		// A posted completion outranks WM_PAINT. Let the lower-priority
		// seek timer commit it if the previous pair hasn't painted yet.
		for (int i = 0; i < mNumOfViews; ++i) {
			auto* view = doc->mPane[i].pView;
			if (view && view->GetUpdateRect(nullptr, FALSE)) return 0;
		}
		if (doc->PollVideoSeeks()) KillTimer(CTI_ID_SEEK);
		return 0;
	}
	// MFC's PostNcDestroy deletes this frame; never touch members afterward.
	if (message == WM_NCDESTROY) return CFrameWnd::WindowProc(message, wp, lp);
	if (message && message == q1view::WindowsUiSharedThemeMessage()) {
		if (q1view::ReloadSharedWindowsUiTheme()) OnAppearanceChanged(0, 0);
		return 0;
	}
	LRESULT result = 0;
	if (mUiFrame.Before(message, wp, lp, result)) return result;
	// A nested close can delete the frame before the outer dispatch returns.
	const HWND frame = m_hWnd;
	result = CFrameWnd::WindowProc(message, wp, lp);
	if (CWnd::FromHandlePermanent(frame) != this) return result;
	if (message == WM_DESTROY) { mUiFrame.Destroy(); return result; }
	if (message == WM_CREATE && result != -1) {
		mUiFrame.ReserveMenuWidth(ID_MAGNIFY, L"888.88x");
		mUiMenus.SetReadOnlyStatus(ID_MAGNIFY);
		mUiFrame.Initialize(m_hWnd, mUiMenus); RecalcLayout();
	}
	mUiFrame.After(message);
	if (message == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE && q1view::ReloadSharedWindowsUiTheme())
		OnAppearanceChanged(0, 0);
	if (message == WM_SETTINGCHANGE || message == WM_THEMECHANGED || message == WM_SYSCOLORCHANGE)
		OnAppearanceChanged(0, 0);
	if (message == WM_DPICHANGED || message == q1view::WM_UI_TYPOGRAPHY_CHANGED) { mUiFrame.RefreshSettings(); mUiFrame.Sync(); RecalcLayout(); }
	return result;
}

CMenu* CMainFrame::GetMenu() const
{ return mUiFrame.Initialized() ? CMenu::FromHandle(mUiFrame.Menu()) : CFrameWnd::GetMenu(); }

BOOL CMainFrame::SetMenu(CMenu* menu)
{
	if (!mUiFrame.Initialized()) return CFrameWnd::SetMenu(menu);
	mUiFrame.SetMenu(menu ? menu->GetSafeHmenu() : nullptr); RecalcLayout(); return TRUE;
}

void CMainFrame::OnUpdateFrameMenu(HMENU menu)
{
	if (!mUiFrame.Initialized()) { CFrameWnd::OnUpdateFrameMenu(menu); return; }
	if (menu && menu != mUiFrame.RetainedMenu()) SetMenu(CMenu::FromHandle(menu));
}

void CMainFrame::GetContentRect(CRect& rect) const
{ GetClientRect(&rect); rect.top = std::min(rect.bottom, LONG(mUiFrame.Height())); }

void CMainFrame::RecalcLayout(BOOL notify)
{
	if (mUiFrame.Initialized()) mUiFrame.Layout();
	m_rectBorder.SetRect(0, mUiFrame.Height(), 0, 0);
	CFrameWnd::RecalcLayout(notify);
}

BOOL CMainFrame::PreCreateWindow(CREATESTRUCT& cs)
{
	if (!CFrameWnd::PreCreateWindow(cs))
		return FALSE;

	cs.style &= ~FWS_ADDTOTITLE;

	CRect rcClient(0, 0, COMPARER_DEF_W, COMPARER_DEF_H);
	::AdjustWindowRectEx(&rcClient, cs.style, TRUE, cs.dwExStyle);

	cs.cx = rcClient.Width();
	cs.cy = rcClient.Height();

	return TRUE;
}

#ifdef _DEBUG
void CMainFrame::AssertValid() const
{
	CFrameWnd::AssertValid();
}

void CMainFrame::Dump(CDumpContext& dc) const
{
	CFrameWnd::Dump(dc);
}
#endif //_DEBUG


BOOL CMainFrame::OnCreateClient(LPCREATESTRUCT lpcs, CCreateContext* pContext)
{
	CSize sz;
	CRect rcClient;
	GetClientRect(&rcClient);

	if (!mGraphSplitter.CreateStatic(this, 2, 1))
		return FALSE;

	if (!mPosInfoSplitter.CreateStatic(&mGraphSplitter, 1, 2,
			WS_CHILD | WS_VISIBLE, mGraphSplitter.IdFromRowCol(0, 0)))
		return FALSE;

	sz.SetSize(POS_INFO_W, rcClient.Height() - FRAMES_INFO_H);
	if (!mPosInfoSplitter.CreateView(0, 0, RUNTIME_CLASS(CPosInfoView), sz, pContext))
		return FALSE;

	if (!mFrmInfoSplitter.CreateStatic(&mPosInfoSplitter, 2, 1,
			WS_CHILD | WS_VISIBLE, mPosInfoSplitter.IdFromRowCol(0, 1)))
		return FALSE;

	if (!mCompSplitter.CreateStatic(&mFrmInfoSplitter, 1, CComparatorDoc::IMG_VIEW_MAX,
			WS_CHILD | WS_VISIBLE, mFrmInfoSplitter.IdFromRowCol(0, 0)))
		return FALSE;

	sz.SetSize((rcClient.Width() - POS_INFO_W) / mNumOfViews,
		rcClient.Height() - FRAMES_INFO_H - FRAME_INFO_H);
	if (!mCompSplitter.CreateView(0, 0, RUNTIME_CLASS(CComparatorView1), sz, pContext) ||
		!mCompSplitter.CreateView(0, 1, RUNTIME_CLASS(CComparatorView2), sz, pContext) ||
		!mCompSplitter.CreateView(0, 2, RUNTIME_CLASS(CComparatorView3), sz, pContext) ||
		!mCompSplitter.CreateView(0, 3, RUNTIME_CLASS(CComparatorView4), sz, pContext))
		return FALSE;

	sz.SetSize(rcClient.Width() - POS_INFO_W, FRAME_INFO_H);
	if (!mFrmInfoSplitter.CreateView(1, 0, RUNTIME_CLASS(CFrmInfoView), sz, pContext))
		return FALSE;

	sz.SetSize(rcClient.Width(), FRAMES_INFO_H);
	if (!mGraphSplitter.CreateView(1, 0, RUNTIME_CLASS(CFrmsInfoView), sz, pContext))
		return FALSE;

	// Full-window help overlay (issue #79). Non-fatal on failure.
	mHelpOverlay.CreateOverlay(this);
	return TRUE;
}

void CMainFrame::OnSize(UINT nType, int cx, int cy)
{
	CFrameWnd::OnSize(nType, cx, cy);
	cy = std::max(0, cy - mUiFrame.Height());

	// Keep the help overlay covering the whole client; drop it on minimize.
	if (nType == SIZE_MINIMIZED)
		mHelpOverlay.Hide();
	else
		mHelpOverlay.Relayout();

	if (cx <= 0 || cy <= 0)
		return;

	int hOutside, hInside, wOutside, wInside;
	int realW0, realW1, ignore;

	if (!mGraphSplitter.IsWindowVisible())
		return;
	const UINT dpi = q1view::WindowsUiDpi(m_hWnd);
	const double scale = q1view::WindowsUiSettings().Scale();
	// Enlarged text must not produce negative splitter dimensions in a small
	// window. Cap the graph at one third of the content height so enlarged
	// labels cannot consume almost all of the image canvas.
	auto* analysisDoc = static_cast<CComparatorDoc*>(GetActiveDocument());
	const bool collapsed = analysisDoc && analysisDoc->mFrmsInfoView && analysisDoc->mFrmsInfoView->mCollapsed;
	const bool stills = analysisDoc && analysisDoc->mMaxFrames<=1;
	const int preferredGraph = std::min(q1view::WindowsUiPixels(collapsed ? 30 : stills ? 106 : FRAMES_INFO_H, dpi, scale),
		std::max(0, cy / 3 - mSplitMargin));
	int controlsHeight=q1view::WindowsUiPixels(26,dpi,scale);
	if (analysisDoc) for (int slot=0;slot<mNumOfViews;++slot) {
		auto* view=analysisDoc->mPane[slot].pView;
		if (!view || !view->mCsQMenu.GetSafeHwnd()) continue;
		CRect measured(0,0,0,0); view->mCsQMenu.CalcRect(&measured);
		controlsHeight=std::max(controlsHeight,measured.Height()+q1view::WindowsUiPixels(QMENUITEM_IN_MARGIN_H,dpi));
	}
	// Measure source controls at the current DPI/text size; cached old-DPI
	// rectangles are not sufficient during a live WM_DPICHANGED transition.
	const int minimumSource=q1view::WindowsUiPixels(60,dpi)+controlsHeight+8;
	const auto heights=ResolveAnalysisHeights(cy,preferredGraph,q1view::WindowsUiPixels(FRAME_INFO_H,dpi,scale),
		minimumSource,q1view::WindowsUiPixels(collapsed ? 30 : 56,dpi,scale),q1view::WindowsUiPixels(26,dpi,scale),
		std::max(8,mSplitMargin)+std::max(8,mSplitBarW));
	const int graphHeight=heights.graph;
	auto* layoutDoc = static_cast<CComparatorDoc*>(GetActiveDocument());
	const int lanes = layoutDoc ? (int)layoutDoc->TimelineSources().size() : 0;
	const int positionWidth = std::min(lanes && layoutDoc->mPosInfoView ? layoutDoc->mPosInfoView->SuggestedWidth() : q1view::WindowsUiPixels(POS_INFO_W, dpi, scale),
		std::max(0, cx - MIN_SIDE - mSplitMargin));

	hOutside = std::max(0, cy - graphHeight - mSplitMargin);
	mGraphSplitter.SetRowInfo(0, hOutside, MIN_SIDE);
	mGraphSplitter.SetRowInfo(1, graphHeight, MIN_SIDE);
	mGraphSplitter.RecalcLayout();

	if (mSplitMargin == 0) {
		mGraphSplitter.GetRowInfo(1, realW1, ignore);

		mSplitMargin = graphHeight - realW1;

		hOutside = std::max(0, cy - graphHeight - mSplitMargin);
		mGraphSplitter.SetRowInfo(0, hOutside, MIN_SIDE);
		mGraphSplitter.SetRowInfo(1, graphHeight, MIN_SIDE);
		mGraphSplitter.RecalcLayout();
	}

	wOutside = std::max(0, cx - positionWidth - mSplitMargin);
	mPosInfoSplitter.SetColumnInfo(0, positionWidth, MIN_SIDE);
	mPosInfoSplitter.SetColumnInfo(1, wOutside, MIN_SIDE);
	mPosInfoSplitter.RecalcLayout();

	const int stateHeight = std::min(heights.footer,
		std::max(0, hOutside - MIN_SIDE - mSplitBarW));
	hInside = std::max(0, hOutside - stateHeight - mSplitBarW);
	mFrmInfoSplitter.SetRowInfo(0, hInside, MIN_SIDE);
	mFrmInfoSplitter.SetRowInfo(1, stateHeight, MIN_SIDE);
	mFrmInfoSplitter.RecalcLayout();

	if (mSplitBarW == 0) {
		mFrmInfoSplitter.GetRowInfo(0, realW0, ignore);
		mFrmInfoSplitter.GetRowInfo(1, realW1, ignore);
		mSplitBarW = hOutside - realW0 - realW1;

		hInside = std::max(0, hOutside - stateHeight - mSplitBarW);
		mFrmInfoSplitter.SetRowInfo(0, hInside, MIN_SIDE);
		mFrmInfoSplitter.SetRowInfo(1, stateHeight, MIN_SIDE);
		mFrmInfoSplitter.RecalcLayout();
	}

	wInside = std::max(0, wOutside - mSplitBarW * (mNumOfViews - 1)) / mNumOfViews;
	int i = 0;
	for (; i < mNumOfViews; i++) {
		mCompSplitter.SetColumnInfo(i, wInside, MIN_SIDE);
	}
	for (; i < CComparatorDoc::IMG_VIEW_MAX; i++) {
		mCompSplitter.SetColumnInfo(i, 0, 0);
	}
	mCompSplitter.RecalcLayout();
}

void CMainFrame::OnMove(int x, int y)
{
	CFrameWnd::OnMove(x, y);
	mHelpOverlay.Relayout();   // the overlay is top-level; follow the frame
}

void CMainFrame::OnHelp()
{
	ToggleHelpOverlay();
}

void CMainFrame::ToggleHelpOverlay()
{
	mHelpOverlay.Toggle();
}

void CMainFrame::OnIdleUpdateCmdUI()
{
	CFrameWnd::OnIdleUpdateCmdUI();
	auto* doc = static_cast<CComparatorDoc*>(GetActiveDocument());
	const bool selection = doc && (doc->mHasSelection || doc->mSelecting);
	if (selection != mHelpHasSelection) {
		mHelpHasSelection = selection;
		if (mHelpOverlay.GetSafeHwnd() && mHelpOverlay.IsShown()) mHelpOverlay.Relayout();
	}
}

void CMainFrame::OnTimer(UINT_PTR nIDEvent)
{
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());

	CPosInfoView *pPosInfoView;
	CFrmsInfoView *pFrmsInfoView;
	FileScanThread *fileScanThread;

	switch (nIDEvent) {
	case CTI_ID_SEEK:
		if (!pDoc || pDoc->PollVideoSeeks()) KillTimer(CTI_ID_SEEK);
		return;
	case CTI_ID_SEQUENCE:
		if (!pDoc || !pDoc->PollSequences()) KillTimer(CTI_ID_SEQUENCE);
		return;
	case CTI_ID_POS_INVALIDATE:
		pPosInfoView = pDoc->mPosInfoView;
		pFrmsInfoView = pDoc->mFrmsInfoView;

		pPosInfoView->Invalidate(FALSE);
		pFrmsInfoView->Invalidate(FALSE);

		// A lazy metric (e.g. LPIPS) is filled by a background worker after the
		// base scan, so refresh its current-frame label live and keep the timer
		// running until that worker also finishes.
		{
			pDoc->UpdateCurrentMetricState(mMetricIdx);
			if (pDoc->mFrmInfoView)
				pDoc->mFrmInfoView->Invalidate(FALSE);
		}

		fileScanThread = pDoc->mFileScanThread;
		if (!fileScanThread->hasWork() && !pDoc->IsLpipsScanRunning()) {
			KillTimer(CTI_ID_POS_INVALIDATE);
			// One last label refresh so a value/"N/A" replaces "computing...".
			pDoc->UpdateCurrentMetricState(mMetricIdx);
			if (pDoc->mFrmInfoView)
				pDoc->mFrmInfoView->Invalidate(FALSE);
		}

		break;
	case CTI_ID_PLAY:
		if (!pDoc || pDoc->HasPendingSeek()) return;
		bool isProcessing = pDoc->CheckImgViewProcessing();
		if (isProcessing)
			break;

		bool updated = pDoc->NextScenes();
		pDoc->MarkImgViewProcessing();

		// Updating only the image panes avoids the cost of redrawing every view.
		for (int i = 0; i < mNumOfViews; i++) {
			CComparatorView *pView = pDoc->mPane[i].pView;
			pView->Invalidate(FALSE);
		}
		pPosInfoView = pDoc->mPosInfoView;
		pPosInfoView->Invalidate(FALSE);

		if (!updated)
			pDoc->KillPlayTimer();

		break;
	}

	CFrameWnd::OnTimer(nIDEvent);
}

void CMainFrame::OnDestroy()
{
	CFrameWnd::OnDestroy();

	for (int i = 0; i < CTI_ID_MAX; i++)
		KillTimer(i);
}

#define MENU_POS_RESOLUTION       1
#define MENU_POS_METRIC           2
#define MENU_POS_FPS              3
#define MENU_POS_VIEWS            4
#define MENU_POS_OPTIONS          5

void CMainFrame::CheckResolutionRadio(int w, int h)
{
	UINT id;
	int idx = q1::image_resolution_idx(w, h);
	if (idx >= 0)
		id = ID_RESOLUTION_START + (UINT)idx;
	else
		id = ID_RESOLUTION_START + ARRAY_SIZE(q1::resolution_info_table) - 1;

	CMenu *subMenu = GetMenu()->GetSubMenu(MENU_POS_RESOLUTION);

	subMenu->CheckMenuRadioItem(ID_RESOLUTION_START, ID_RESOLUTION_END,
		id, MF_CHECKED | MF_BYCOMMAND);
}

void CMainFrame::UpdateResolutionLabel(int w, int h)
{
	if (GetMenu() == NULL)
		return;

	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());

	UINT nFlags = MF_BYPOSITION | MF_POPUP;
	if (pDoc->isFixedResolution())
		nFlags |= MF_DISABLED;
	else
		nFlags |= MF_ENABLED;

	CString str;
	str.Format(_T("%d&x%d"), w, h);
	GetMenu()->ModifyMenu(MENU_POS_RESOLUTION, nFlags,
		(UINT_PTR)mResolutionMenu.m_hMenu, str);
}

void CMainFrame::UpdateFpsLabel(double fps)
{
	if (GetMenu() == NULL)
		return;

	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());

	CString str;
	str.Format(_T("%.2ff&ps"), fps);
	GetMenu()->ModifyMenu(MENU_POS_FPS, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mFpsMenu.m_hMenu, str);
}

void CMainFrame::UpdateViewsLabel(int views)
{
	if (GetMenu() == NULL)
		return;

	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());

	CString str;
	str.Format(_T("%d VIEWS"), views);
	GetMenu()->ModifyMenu(MENU_POS_VIEWS, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mViewsMenu.m_hMenu, str);
}

void CMainFrame::OnResolutionChange(UINT nID)
{
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());

	CString str;
	CMenu *subMenu = GetMenu()->GetSubMenu(MENU_POS_RESOLUTION);
	str = mUiMenus.Text(subMenu->GetSafeHmenu(), nID).c_str();

	int w = 0, h = 0;
	int error = q1::image_parse_w_h(CT2A(str), &w, &h);
	if (error != 0) {
		w = pDoc->mW;
		h = pDoc->mH;

		CCustomSizeDlg dlg(w, h);

		if (IDOK != dlg.DoModal())
			return;
	}

	if (pDoc->mW == w && pDoc->mH == h) // Do nothing, if same
		return;

	UpdateResolutionLabel(w, h);
	CheckResolutionRadio(w, h);

	pDoc->StopAnalysis();
	pDoc->mW = w;
	pDoc->mH = h;

	DrawMenuBar();
	RefreshAllViews();
}

void CMainFrame::OnFpsChange(UINT nID)
{
	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());

	CString str;
	CMenu* subMenu = GetMenu()->GetSubMenu(MENU_POS_FPS);
	str = mUiMenus.Text(subMenu->GetSafeHmenu(), nID).c_str();

	double fps = _wtof(str);
	if (fps == 0) {
		fps = pDoc->mFps;

		CCustomFpsDlg dlg(fps);

		if (IDOK != dlg.DoModal())
			return;
	}

	if (pDoc->mFps == fps)
		return;

	UpdateFpsLabel(fps);
	CheckFpsRadio(fps);

	pDoc->mFps = fps;

	DrawMenuBar();
}

void CMainFrame::OnViewsChange(UINT nID)
{
	CString str;
	CMenu* subMenu = GetMenu()->GetSubMenu(MENU_POS_VIEWS);
	str = mUiMenus.Text(subMenu->GetSafeHmenu(), nID).c_str();

	int views = _wtoi(str);

	if (mNumOfViews == views)
		return;

	int oldNumOfViews = ChangeNumOfViews(views);

	DrawMenuBar();

	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());
	const CComparatorView* firstView = pDoc->mPane->pView;
	firstView->AdjustWindowSize(oldNumOfViews, mSplitBarW * (mNumOfViews - oldNumOfViews));
}

int CMainFrame::ChangeNumOfViews(int newNumOfViews) {
	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());
	pDoc->StopAnalysis();

	UpdateViewsLabel(newNumOfViews);
	CheckViewsRadio(newNumOfViews);

	int oldNumOfViews = mNumOfViews;
	mNumOfViews = newNumOfViews;

	for (int i = newNumOfViews; i < CComparatorDoc::IMG_VIEW_MAX; i++) {
		ComparatorPane *pPane = pDoc->mPane + i;
		CComparatorView* pView = pPane->pView;
		if (pView != nullptr) {
			pView->UpdateFileName(_T(""));
		}
		pPane->Release();
	}

	if (IsZoomed())
		SendMessage(WM_SYSCOMMAND, SC_RESTORE, (LPARAM)GetSafeHwnd());

	if (!pDoc->mBatchOpening) pDoc->RebuildComparisons();
	return oldNumOfViews;
}

void CMainFrame::OnOptionsChange(UINT nID)
{
	CComparatorDoc* pDoc = static_cast<CComparatorDoc*>(GetActiveDocument());

	switch (nID) {
	case ID_OPTIONS_DIFF_RESOLUTION:
		pDoc->mDiffRes = !pDoc->mDiffRes;
		CheckOptionsRadio(nID, pDoc->mDiffRes);
		break;
	default:
		LOGWRN("No matching nID for %x", nID);
		break;
	}
}

void CMainFrame::CheckMetricRadio()
{
	CMenu *subMenu = GetMenu()->GetSubMenu(MENU_POS_METRIC);
	subMenu->CheckMenuRadioItem(ID_METRIC_START, ID_METRIC_END,
		ID_METRIC_START + mMetricIdx, MF_CHECKED | MF_BYCOMMAND);
}

void CMainFrame::UpdateMetricLabel()
{
	CString metric = CA2W(qmetric_info_table[mMetricIdx].name);

	GetMenu()->ModifyMenu(MENU_POS_METRIC, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mMetricMenu.m_hMenu, metric);
}

void CMainFrame::CheckFpsRadio(double fps)
{
	if (GetMenu() == NULL)
		return;

	unsigned int i;
	int num = -1;
	for (i = 0; i < ARRAY_SIZE(qfps_info_table) - 1; i++) {
		q1::image_parse_num(qfps_info_table[i], &num);
		if (num == fps)
			break;
	}

	UINT id = ID_FPS_START + i;

	CMenu* subMenu = GetMenu()->GetSubMenu(MENU_POS_FPS);

	subMenu->CheckMenuRadioItem(ID_FPS_START, ID_FPS_END,
		id, MF_CHECKED | MF_BYCOMMAND);
}

void CMainFrame::CheckViewsRadio(int numOfViews)
{
	if (GetMenu() == NULL)
		return;

	UINT id = ID_VIEWS_START + numOfViews - COMPARER_DEF_VIEWS;

	CMenu* subMenu = GetMenu()->GetSubMenu(MENU_POS_VIEWS);

	subMenu->CheckMenuRadioItem(ID_VIEWS_START, ID_VIEWS_END,
		id, MF_CHECKED | MF_BYCOMMAND);
}

void CMainFrame::CheckOptionsRadio(UINT nOptionID, bool checked)
{
	if (GetMenu() == NULL)
		return;

	CMenu* subMenu = GetMenu()->GetSubMenu(MENU_POS_OPTIONS);

	UINT checkFlag = checked ? MF_CHECKED : MF_UNCHECKED;
	subMenu->CheckMenuItem(nOptionID, checkFlag | MF_BYCOMMAND);
}

void CMainFrame::UpdateMagnication(float n)
{
	CMenu* menu = GetMenu();
	if (!menu) return;
	CString str;

	str.Format(_T("%.2fx"), n);

	if (mUiMenus.Text(menu->GetSafeHmenu(), ID_MAGNIFY) == static_cast<LPCTSTR>(str)) return;
	menu->ModifyMenu(ID_MAGNIFY, MF_BYCOMMAND | MF_RIGHTJUSTIFY | MF_GRAYED, ID_MAGNIFY, str);
	if (mUiFrame.Custom()) {
		const int previousHeight = mUiFrame.Height();
		mUiFrame.SyncLabel(ID_MAGNIFY);
		if (mUiFrame.Height() != previousHeight) RecalcLayout();
	} else DrawMenuBar(); // Native high-contrast / composition-disabled fallback.
}

void CMainFrame::OnMetricChange(UINT nID)
{
	mMetricIdx = nID - ID_METRIC_START;

	// Remember the choice (incl. the LPIPS backbone) for the next session.
	AfxGetApp()->WriteProfileInt(_T("Comparator"), _T("MetricIdx"), mMetricIdx);

	UpdateMetricLabel();
	CheckMetricRadio();

	DrawMenuBar();

	// A metric switch is metric-only: all per-plane metrics are already cached
	// and a lazy metric (LPIPS) is started by SelectMetric, which also handles
	// view invalidation. Do NOT call RefreshAllViews() here -- it reloads the
	// images and restarts the base scan, which would also kill the LPIPS worker.
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());
	if (pDoc) {
		pDoc->SelectMetric(mMetricIdx);
	}
}

int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	if (CFrameWnd::OnCreate(lpCreateStruct) == -1)
		return -1;

	int i;
	CString str;

	// Resolution menu.
	for (i = 0; i < ARRAY_SIZE(q1::resolution_info_table) - 1; i++) {
		mResolutionMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_RESOLUTION_START + i,
			CA2W(q1::resolution_info_table[i]));
	}

	mResolutionMenu.AppendMenu(MF_SEPARATOR);
	mResolutionMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_RESOLUTION_START + i,
		CA2W(q1::resolution_info_table[i]));

	str.Format(_T("%d&x%d"), CANVAS_DEF_W, CANVAS_DEF_H);
	GetMenu()->InsertMenu(MENU_POS_RESOLUTION, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mResolutionMenu.m_hMenu, str);

	CheckResolutionRadio(CANVAS_DEF_W, CANVAS_DEF_H);

	// Metric menu.
	const qmetric_info* qmi;
	for (i = 0; i < METRIC_COUNT; i++) {
		qmi = qmetric_info_table + i;

		mMetricMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_METRIC_START + i, CA2W(qmi->name));
	}

	// PSNR is the default metric.
	str = qmetric_info_table[mMetricIdx].name;
	GetMenu()->InsertMenu(MENU_POS_METRIC, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mMetricMenu.m_hMenu, str);

	CheckMetricRadio();

	// FPS menu.
	for (i = 0; i < ARRAY_SIZE(qfps_info_table) - 1; i++) {
		mFpsMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_FPS_START + i,
			CA2W(qfps_info_table[i]));
	}

	mFpsMenu.AppendMenu(MF_SEPARATOR);
	mFpsMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_FPS_START + i, CA2W(qfps_info_table[i]));

	str.Format(_T("%0.2ff&ps"), COMPARER_DEF_FPS);
	GetMenu()->InsertMenu(MENU_POS_FPS, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mFpsMenu.m_hMenu, str);

	CheckFpsRadio(COMPARER_DEF_FPS);

	// View-count menu.
	for (i = 0; i < CComparatorDoc::IMG_VIEW_MAX - 1; i++) {
		str.Format(_T("%d VIEWS"), i + COMPARER_DEF_VIEWS);
		mViewsMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_VIEWS_START + i, str);
	}
	str.Format(_T("%d VIEWS"), mNumOfViews);
	GetMenu()->InsertMenu(MENU_POS_VIEWS, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mViewsMenu.m_hMenu, str);

	CheckViewsRadio(mNumOfViews);

	// Options menu.
	str.Format(_T("Allow Different Resolutions"));
	mOptionsMenu.AppendMenu(MF_STRING, (UINT_PTR)ID_OPTIONS_DIFF_RESOLUTION, str);
	mOptionsMenu.AppendMenu(MF_SEPARATOR);
	mOptionsMenu.AppendMenu(MF_STRING, ID_SELECTION_MODE, L"&Selection Mode\tS");
	mAppliedCanvasColor = Q1UI_COLOR_CANVAS_BG;

	str.Format(_T("&Options"));
	GetMenu()->InsertMenu(MENU_POS_OPTIONS, MF_BYPOSITION | MF_POPUP,
		(UINT_PTR)mOptionsMenu.m_hMenu, str);
	DrawMenuBar();

	return 0;
}

void CMainFrame::RefreshFrmsInfoView()
{
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());
	CFrmsInfoView *frmInfoView = pDoc->mFrmsInfoView;
	frmInfoView->Invalidate(FALSE);
}

void CMainFrame::RefreshAllViews()
{
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());

	bool refreshed = false;
	for (int i = 0; i < mNumOfViews; i++) {
		ComparatorPane* pane = &pDoc->mPane[i];
		if (pane->isAvail()) {
			pane->srcW = pDoc->mW;
			pane->srcH = pDoc->mH;
			pDoc->RefleshPaneImages(pane, true);
			refreshed = true;
			break;
		}
	}

	if (refreshed) {
		CPosInfoView* posInfoView = pDoc->mPosInfoView;
		posInfoView->ConfigureScrollSizes(pDoc);

		const CComparatorView* firstView = pDoc->mPane->pView;
		firstView->AdjustWindowSize(mNumOfViews);

		pDoc->UpdateAllViews(NULL);
	}
}

void CMainFrame::ActivateFrame(int nCmdShow)
{
	CFrameWnd::ActivateFrame(nCmdShow);

	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());
	if (pDoc != NULL && !pDoc->mPendingFile.IsEmpty())
		PostMessage(WM_OPEN_PENDING_FILE);
}

LRESULT CMainFrame::OnOpenPendingFile(WPARAM, LPARAM)
{
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());
	if (pDoc == NULL || pDoc->mPendingFile.IsEmpty())
		return 0;

	CComparatorView *firstView = pDoc->mPane[CComparatorDoc::IMG_VIEW_1].pView;
	if (!IsWindowVisible() || pDoc->mPosInfoView == NULL ||
		pDoc->mFrmsInfoView == NULL || firstView == NULL ||
		firstView->mWCanvas <= 0 || firstView->mHCanvas <= 0) {
		PostMessage(WM_OPEN_PENDING_FILE);
		return 0;
	}

	// Multi-source open starts metric calculation and the scan worker; run it
	// only after the startup frame layout supplies usable view dimensions.
	CString pendingFile = pDoc->mPendingFile;
	pDoc->mPendingFile.Empty();
	pDoc->OnOpenDocument(pendingFile);

	return 0;
}

LRESULT CMainFrame::OnReloadPane(WPARAM wParam, LPARAM /*lParam*/)
{
	CComparatorDoc *pDoc = static_cast<CComparatorDoc *>(GetActiveDocument());
	if (pDoc == NULL)
		return 0;

	pDoc->ReloadPane(static_cast<int>(wParam));
	return 0;
}

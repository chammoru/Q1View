#include "stdafx.h"
#include "MatFrmSrc.h"
#include "QImageStr.h"
#include "QCvUtil.h"
#include "ComparatorPane.h"

#include <algorithm>
#include "../Viewer/BrowserDirectoryWin.h"
#pragma comment(lib, "shlwapi.lib")

using namespace cv;

static bool IsLikelyImageFile(const CString& path)
{
	int dot = path.ReverseFind(_T('.'));
	if (dot < 0)
		return false;

	CString ext = path.Mid(dot + 1);
	ext.MakeLower();

	// Match the set OpenCV's imread covers in the configurations Q1View ships
	// with. Used as a cheap pre-filter so the folder scan doesn't try to
	// imreadW() a directory full of mp4 / yuv / txt files.
	return ext == _T("bmp") || ext == _T("dib")
		|| ext == _T("jpg") || ext == _T("jpeg") || ext == _T("jpe")
		|| ext == _T("png")
		|| ext == _T("webp")
		|| ext == _T("pbm") || ext == _T("pgm") || ext == _T("ppm")
		|| ext == _T("sr") || ext == _T("ras")
		|| ext == _T("tif") || ext == _T("tiff")
		|| ext == _T("exr") || ext == _T("hdr") || ext == _T("pic");
}

bool MatFrmSrc::IsStillImagePath(const CString& pathName)
{
	return IsLikelyImageFile(pathName);
}

static bool GetImageResolution(const CString& pathName, int* w, int* h)
{
	Mat ocvMat = q1::imreadW(pathName.GetString());
	if (ocvMat.data == NULL)
		return false;

	*w = ocvMat.cols;
	*h = ocvMat.rows;
	ocvMat.release();

	return true;
}

ImageSequence MatFrmSrc::DiscoverSequence(const CString& filePath, int srcW, int srcH,
	const std::shared_ptr<std::atomic_bool>& cancelled)
{
	ImageSequence result;
	auto& fileList = result.files;

	// Take whichever separator appears later — drag-drop and some shell APIs
	// hand us mixed `C:\foo/bar/baz.png`, where only checking '\\' first would
	// peel back to `C:\` and scan the entire root.
	int slash = std::max(filePath.ReverseFind(_T('\\')),
	                     filePath.ReverseFind(_T('/')));
	if (slash < 0) {
		fileList.push_back(filePath);
		return result;
	}

	CString dir = filePath.Left(slash + 1);
	if (*cancelled) return {};
	const auto folder = q1view::ReadBrowserDirectoryImpl(dir.GetString(), false, cancelled.get());
	if (folder.error) return {};
	for (const auto& path : folder.files) {
		if (*cancelled) return {};
		CString candidatePath(path.c_str());
		if (!IsLikelyImageFile(candidatePath))
			continue;

		// Verify resolution via a real decode. q1::imreadW returns empty
		// data on anything imread can't handle, so this also drops files
		// whose extension we guessed wrong about.
		int w = 0, h = 0;
		if (GetImageResolution(candidatePath, &w, &h) && w == srcW && h == srcH)
			fileList.push_back(candidatePath);
	}


	// Deterministic, case-insensitive lexical order so zero-padded names
	// like frame_001.png .. frame_100.png line up naturally. Mixed-pad
	// names (frame_2 / frame_10) won't sort numerically; that's a known
	// limitation users can avoid by zero-padding their output.
	std::sort(fileList.begin(), fileList.end(),
		[](const CString& a, const CString& b) { return a.CompareNoCase(b) < 0; });

	for (size_t i = 0; i < fileList.size(); i++) {
		if (fileList[i].CompareNoCase(filePath) == 0) {
			result.anchor = (long)i;
			return result;
		}
	}

	// Shouldn't happen — we just imread'd filePath successfully — but if the
	// opened file somehow isn't in the scan results, fall back to inserting
	// it at the front so the sequence still has the right starting frame.
	fileList.insert(fileList.begin(), filePath);
	return result;
}

MatFrmSrc::MatFrmSrc(SQPane *pane)
: FrmSrc(pane, true)
, mCurFrameID(0)
, mDstW(0)
, mDstH(0)
{}

MatFrmSrc::~MatFrmSrc()
{
	Release();
}



bool MatFrmSrc::Open(const CString& filePath, const struct qcsc_info* sortedCscInfo,
	int srcW, int srcH, int dstW, int dstH)
{
	UNREFERENCED_PARAMETER(sortedCscInfo);

	mOcvMat = q1::imreadW(filePath.GetString());
	if (mOcvMat.data == NULL)
		return false;

	mDstW = dstW;
	mDstH = dstH;
	if (mOcvMat.cols != dstW || mOcvMat.rows != dstH)
		resize(mOcvMat, mOcvMat, Size(dstW, dstH));

	mSequence = mPane->sequence;
	mCurFrameID = mSequence ? mSequence->anchor : 0;
	return true;
}

void MatFrmSrc::AttachSequence(std::shared_ptr<const ImageSequence> sequence)
{
	mSequence = std::move(sequence);
	mCurFrameID = mSequence->anchor;
	// The anchor is already displayed. Defer decoding its successor until playback.
	mNextPending = mCurFrameID + 1 < GetFrameNum();
}

bool MatFrmSrc::LoadFrame(long id)
{
	if (!mSequence || id < 0 || id >= GetFrameNum())
		return false;

	Mat next = q1::imreadW(mSequence->files[id].GetString());
	if (next.data == NULL)
		return false;

	if (next.cols != mDstW || next.rows != mDstH)
		resize(next, next, Size(mDstW, mDstH));

	mOcvMat = next;
	return true;
}

int MatFrmSrc::GetFrameNum()
{
	return mSequence ? int(mSequence->files.size()) : 1;
}

void MatFrmSrc::Release()
{
	if (IsAvailable())
		mOcvMat.release();
	mSequence.reset();
	mNextPending = false;
	mCurFrameID = 0;
}

bool MatFrmSrc::GetResolution(CString &pathName, int* w, int* h)
{
	return GetImageResolution(pathName, w, h);
}

const struct qcsc_info* MatFrmSrc::GetColorSpace(const CString &pathName,
	const struct qcsc_info* sortedCscInfo, bool doResize)
{
	UNREFERENCED_PARAMETER(doResize);

	Mat ocvMat = q1::imreadW(pathName.GetString());
	if (ocvMat.data == NULL)
		return NULL;

	ocvMat.release();
	return q1::image_find_cs(sortedCscInfo, "bgr888");
}

bool MatFrmSrc::IsAvailable()
{
	return mOcvMat.data != NULL;
}

bool MatFrmSrc::FillSceneBuf(BYTE* origBuf)
{
	if (mNextPending) {
		mNextPending = false;
		// Keep serving the current image if every remaining candidate fails.
		AdvanceTo(mCurFrameID + 1);
	}
	if (mOcvMat.data == NULL)
		return false;

	mDeliveredFrameID = mCurFrameID;
	memcpy(origBuf, mOcvMat.data, mPane->origSceneSize);

	// Auto-advance to the next file in the sequence so GetNextFrameID()
	// reports the frame that will be served by the *next* FillSceneBuf,
	// matching cv::VideoCapture::read()'s position semantics that the
	// timeline and NextScenes() rely on. Stays clamped at the last index
	// when there's no successor; NextScenes already guards against reading
	// past pane->frames - 1, so playback stops naturally.
	AdvanceTo(mCurFrameID + 1);

	return true;
}

long MatFrmSrc::GetNextFrameID()
{
	return mCurFrameID + (mNextPending ? 1 : 0);
}

bool MatFrmSrc::SetNextFrameID(long frameID)
{
	mNextPending = false;
	// mOcvMat is in sync with mCurFrameID, so a no-op is genuinely a no-op
	// (used by SetScene → SetNextFrameID(curFrameID) repeats during play).
	if (frameID == mCurFrameID && mOcvMat.data != NULL)
		return true;

	return AdvanceTo(frameID);
}

bool MatFrmSrc::AdvanceTo(long startID)
{
	// Skip-forward on LoadFrame failure: if a file in the cached list went
	// missing or won't decode (deleted mid-session, permission flip, etc.),
	// step over it instead of pinning mCurFrameID. Without this, the no-op
	// shortcut in SetNextFrameID would lock the user out of advancing past
	// a bad frame — and a stuck cursor is worse than a one-frame jump.
	long id = startID;
	while (id < GetFrameNum()) {
		// Avoid re-imread'ing the frame we already hold — happens when a
		// skip-forward lands on the file that auto-advance pre-loaded.
		if (id == mCurFrameID && mOcvMat.data != NULL)
			return true;
		if (LoadFrame(id)) {
			mCurFrameID = id;
			return true;
		}
		id++;
	}

	// No loadable successor remains. Leave mOcvMat and mCurFrameID alone so
	// the last good frame keeps showing; NextScenes guards against advancing
	// past the last frame anyway.
	return false;
}

double MatFrmSrc::GetFps()
{
	return -1;
}

#include "StdAfx.h"
#include "ComparatorDoc.h"
#include "RgbFrmCmpStrategy.h"
#include "qimage_metrics.h"

void RgbFrmCmpStrategy::Rgb888AllocBuffer(SQPane *pane) const
{
	int stride = ROUNDUP_DWORD(mW);
	size_t rgbBufSize = stride * mH * QIMG_DST_RGB_BYTES;
	if (rgbBufSize > pane->rgbBufSize) {
		pane->rgbBufSize = rgbBufSize;

		if (pane->rgbBuf)
			delete [] pane->rgbBuf;

		pane->rgbBuf = new BYTE[rgbBufSize];
	}
}

BYTE *RgbFrmCmpStrategy::ConvertToRgb888(SQPane *pane, int w, int h)
{
	if (pane->rgbValid) return pane->rgbBuf;
	int bufOffset2 = 0, bufOffset3 = 0;

	pane->csLoadInfo(w, h, &bufOffset2, &bufOffset3);

	pane->csc2rgb888(pane->rgbBuf,
		pane->origBuf,
		pane->origBuf + bufOffset2,
		pane->origBuf + bufOffset3, ROUNDUP_DWORD(w), w, h);

	pane->rgbValid = true;
	return pane->rgbBuf;
}

void RgbFrmCmpStrategy::RecordMetrics(BYTE *a, BYTE *b,
									  double metrics[METRIC_COUNT][QPLANES],
									  const std::function<bool()> &cancelled) const
{
	int stride = ROUNDUP_DWORD(mW);

	for (int i = METRIC_START_IDX; i < METRIC_COUNT; i++) {
		double *metric = metrics[i];
		const qmetric_info *qminfo = &qmetric_info_table[i];

		if (qminfo->lazy || qminfo->measure == NULL)
			continue;

		for (int p = 0; p < QPLANES && !cancelled(); p++)
			metric[p] = qminfo->measure(a + p, b + p, mW, mH, stride, 3);
	}
}

void RgbFrmCmpStrategy::RecordMetrics(BYTE* a, BYTE* b, int metricIdx,
	std::vector<CString> &scores) const
{
	int stride = ROUNDUP_DWORD(mW);

	CString score;
	const qmetric_info* qminfo = &qmetric_info_table[metricIdx];
	const CString metricName = CA2W(qminfo->name);

	if (qminfo->lazy || qminfo->measure == NULL)
		return;

	// Calculate similarity metrics as if each pixel channel is an independent pixel.
	// This is the scheme that OpenCV and TensorFlow adopt for their PSNR APIs.
	double metric = qminfo->measure(a, b, mW * QIMG_DST_RGB_BYTES, mH,
		stride * QIMG_DST_RGB_BYTES, 1);
	score.Format(_T("%s(%.4f)"), metricName, metric);
	scores.push_back(score);
}

void RgbFrmCmpStrategy::CalMetricsImpl(ComparatorPane *paneA, ComparatorPane *paneB, int metricIdx,
									   std::vector<CString> &scores) const
{
	RecordMetrics(paneA->rgbBuf, paneB->rgbBuf, metricIdx, scores);
}

CString RgbFrmCmpStrategy::CropScore(ComparatorPane *paneA, ComparatorPane *paneB, int metricIdx,
									 int l, int t, int r, int b) const
{
	const qmetric_info *qminfo = &qmetric_info_table[metricIdx];
	if (qminfo->lazy || qminfo->measure == NULL)
		return CString();

	const int stride = ROUNDUP_DWORD(mW);
	const int cw = r - l + 1;
	const int ch = b - t + 1;
	// Byte offset of the crop's top-left in the packed RGB888 buffer.
	const size_t off = (size_t)t * stride * QIMG_DST_RGB_BYTES
		+ (size_t)l * QIMG_DST_RGB_BYTES;

	BYTE *a = GetRgb888Addr(paneA) + off;
	BYTE *b2 = GetRgb888Addr(paneB) + off;

	// Same OpenCV/TensorFlow scheme as the whole-image RGB score: treat each
	// channel byte as an independent sample (width in bytes, byte row stride).
	double metric = qminfo->measure(a, b2, cw * QIMG_DST_RGB_BYTES, ch,
		stride * QIMG_DST_RGB_BYTES, 1);

	const CString metricName = CA2W(qminfo->name);
	CString score;
	score.Format(_T("%s(%.4f)"), (const TCHAR*)metricName, metric);
	return score;
}

void RgbFrmCmpStrategy::DiffNMetrics(SQPane *paneA, SQPane *paneB,
									 double metrics[METRIC_COUNT][QPLANES],
									 list<RLC> rlc[QPLANES],
									 const std::function<bool()> &cancelled) const
{
	int stride = ROUNDUP_DWORD(mW);

	BYTE *a = GetRgb888Addr(paneA);
	BYTE *b = GetRgb888Addr(paneB);

	QCalRLC(a, b, mW, mH, stride, 3, &rlc[0]);
	QCalRLC(a + 1, b + 1, mW, mH, stride, 3, &rlc[1]);
	QCalRLC(a + 2, b + 2, mW, mH, stride, 3, &rlc[2]);

	RecordMetrics(a, b, metrics, cancelled);
}

void RgbFrmCmpStrategy::AllocBuffer(SQPane *paneL, SQPane *paneR) const
{
	Rgb888AllocBuffer(paneL);
	Rgb888AllocBuffer(paneR);
}

void RgbFrmCmpStrategy::FlagTotalDiffLine(const list<RLC> rlc[QPLANES], bool *flags, int n) const
{
	for (int i = 0; i < n; i++)
		flags[i] = false;

	FlagDiffLine(&rlc[0], flags, n, 1);
	FlagDiffLine(&rlc[1], flags, n, 1);
	FlagDiffLine(&rlc[2], flags, n, 1);
}

const char *RgbFrmCmpStrategy::sRgbPlaneLabels[QPLANES] =
{
	"R",
	"G",
	"B",
};

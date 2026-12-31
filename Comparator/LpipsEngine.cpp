#include "stdafx.h"
#include "LpipsEngine.h"
#include <limits>
#include <windows.h>
#include <vector>
#include <algorithm>

// ONNX Runtime ships only an x64 package here, and the C-API is reached through
// dynamic loading. Everything that touches ORT/OpenCV lives under _WIN64; a
// 32-bit build still compiles but reports available()==false (graceful degrade).
#ifdef _WIN64
#include <onnxruntime_c_api.h>
#include <opencv2/opencv.hpp>
#endif

void LpipsCancelToken::cancel()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_cancelled = true;
#ifdef _WIN64
	if (m_runOptions) {
		if (OrtStatus* status = m_ortApi->RunOptionsSetTerminate(m_runOptions))
			m_ortApi->ReleaseStatus(status);
	}
#endif
}

bool LpipsCancelToken::cancelled() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_cancelled;
}

#ifdef _WIN64
bool LpipsCancelToken::beginRun(const OrtApi* ortApi, OrtRunOptions* runOptions)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_cancelled)
		return false;
	// From here on cancel() reaches the run even if Run() has not been entered yet:
	// it checks the terminate flag before its first operator.
	m_ortApi = ortApi;
	m_runOptions = runOptions;
	return true;
}

void LpipsCancelToken::endRun()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_runOptions = nullptr;
}
#endif

LpipsEngine& LpipsEngine::getInstance()
{
	static LpipsEngine instance;
	return instance;
}

bool LpipsEngine::availableFor(const std::string& backendId) const
{
	const int index = backendId == "alex" ? 1 : backendId == "vgg" ? 2 : 0;
	return index != 0 && m_available.load() && m_backendIndex.load() == index;
}

LpipsEngine::LpipsEngine()
	: m_available(false)
	, m_initialized(false)
	, m_hDll(nullptr)
#ifdef _WIN64
	, m_ortApi(nullptr)
	, m_env(nullptr)
	, m_session(nullptr)
	, m_memoryInfo(nullptr)
#endif
{
}

#ifdef _WIN64
LpipsEngine::~LpipsEngine()
{
	teardown();
}

void LpipsEngine::teardown()
{
	if (m_ortApi)
	{
		if (m_memoryInfo) { m_ortApi->ReleaseMemoryInfo(m_memoryInfo); m_memoryInfo = nullptr; }
		if (m_session) { m_ortApi->ReleaseSession(m_session); m_session = nullptr; }
		if (m_env) { m_ortApi->ReleaseEnv(m_env); m_env = nullptr; }
	}
	m_ortApi = nullptr;
	if (m_hDll)
	{
		FreeLibrary((HMODULE)m_hDll);
		m_hDll = nullptr;
	}
}

bool LpipsEngine::init(const std::wstring& modelPath, const std::string& backendId)
{
	// Serialize against distance(): a backbone switch tears down and recreates the
	// session, which must never happen while another thread is mid-inference.
	std::lock_guard<std::mutex> lock(m_mutex);

	if (m_initialized.load())
	{
		// Same model already loaded -> reuse it.
		if (modelPath == m_modelPath)
			return m_available.load();
		// A different backbone was selected: drop the current session/runtime so
		// the requested model is loaded in its place below.
		teardown();
		m_initialized.store(false);
		m_available.store(false);
		m_backendIndex.store(0);
		m_modelPath.clear();
		m_backendId.clear();
	}

	// Load onnxruntime.dll from the executable's directory (bundled runtime).
	wchar_t exePath[MAX_PATH];
	GetModuleFileNameW(NULL, exePath, MAX_PATH);
	std::wstring exeDir = exePath;
	size_t slash = exeDir.find_last_of(L"\\/");
	if (slash != std::wstring::npos)
		exeDir = exeDir.substr(0, slash + 1);

	std::wstring dllPath = exeDir + L"onnxruntime.dll";
	m_hDll = LoadLibraryExW(dllPath.c_str(), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!m_hDll)
		return false;

	const OrtApiBase* (ORT_API_CALL * OrtGetApiBaseFn)() =
		(const OrtApiBase* (ORT_API_CALL*)())GetProcAddress((HMODULE)m_hDll, "OrtGetApiBase");

	if (!OrtGetApiBaseFn)
	{
		teardown();
		return false;
	}

	const OrtApiBase* apiBase = OrtGetApiBaseFn();
	if (!apiBase)
	{
		teardown();
		return false;
	}

	m_ortApi = apiBase->GetApi(ORT_API_VERSION);
	if (!m_ortApi)
	{
		teardown();
		return false;
	}

	OrtStatus* status = m_ortApi->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "LpipsEngine", &m_env);
	if (status)
	{
		m_ortApi->ReleaseStatus(status);
		teardown();
		return false;
	}

	OrtSessionOptions* sessionOptions = nullptr;
	m_ortApi->CreateSessionOptions(&sessionOptions);
	m_ortApi->SetIntraOpNumThreads(sessionOptions, 1);
	m_ortApi->SetSessionGraphOptimizationLevel(sessionOptions, ORT_ENABLE_ALL);

	status = m_ortApi->CreateSession(m_env, modelPath.c_str(), sessionOptions, &m_session);
	m_ortApi->ReleaseSessionOptions(sessionOptions);

	if (status)
	{
		m_ortApi->ReleaseStatus(status);
		teardown();
		return false;
	}

	m_ortApi->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &m_memoryInfo);

	m_modelPath = modelPath;
	m_backendId = backendId;
	m_backendIndex.store(backendId == "alex" ? 1 : backendId == "vgg" ? 2 : 0);
	m_available.store(true);
	m_initialized.store(true);
	return true;
}

static void PreprocessImage(const unsigned char* bgr, int w, int h, int stride, std::vector<float>& outNCHW, int& targetW, int& targetH)
{
	cv::Mat src(h, w, CV_8UC3, (void*)bgr, stride);
	cv::Mat rgb;
	cv::cvtColor(src, rgb, cv::COLOR_BGR2RGB);

	int long_side = std::max(w, h);
	int short_side = std::min(w, h);
	float scale = 1.0f;
	if (long_side > 1024) scale = 1024.0f / long_side;
	else if (short_side < 64) scale = 64.0f / short_side;

	cv::Mat resized;
	if (scale != 1.0f) {
		cv::resize(rgb, resized, cv::Size(), scale, scale, cv::INTER_LINEAR);
	} else {
		resized = rgb;
	}
	
	targetW = resized.cols;
	targetH = resized.rows;

	// Normalize to [-1, 1] and HWC -> NCHW
	outNCHW.resize(1 * 3 * targetW * targetH);
	cv::Mat floatMat;
	resized.convertTo(floatMat, CV_32FC3, 1.0 / 127.5, -1.0);

	std::vector<cv::Mat> channels(3);
	cv::split(floatMat, channels);

	size_t planeSize = targetW * targetH;
	memcpy(outNCHW.data(), channels[0].data, planeSize * sizeof(float));
	memcpy(outNCHW.data() + planeSize, channels[1].data, planeSize * sizeof(float));
	memcpy(outNCHW.data() + 2 * planeSize, channels[2].data, planeSize * sizeof(float));
}

double LpipsEngine::distance(const unsigned char* rgbA, const unsigned char* rgbB, int w, int h, int stride,
	LpipsCancelToken* cancelToken)
{
	// Hold the lock across the whole inference so a concurrent backbone switch in
	// init() cannot release m_session while Run() is using it.
	std::lock_guard<std::mutex> lock(m_mutex);

	if (!m_available.load() || !m_session || !rgbA || !rgbB || w<=0 || h<=0)
		return std::numeric_limits<double>::quiet_NaN();
	// The stop may have come while another worker's inference held the lock.
	if (cancelToken && cancelToken->cancelled())
		return std::numeric_limits<double>::quiet_NaN();

	int targetW = 0, targetH = 0;
	std::vector<float> nchwA, nchwB;
	PreprocessImage(rgbA, w, h, stride, nchwA, targetW, targetH);
	PreprocessImage(rgbB, w, h, stride, nchwB, targetW, targetH);

	int64_t inputShape[] = { 1, 3, targetH, targetW };
	
	OrtValue* inputTensors[2] = { nullptr, nullptr };
	std::vector<float>* inputs[2]={&nchwA,&nchwB};
	for (int i=0;i<2;++i) {
		OrtStatus* tensorStatus=m_ortApi->CreateTensorWithDataAsOrtValue(m_memoryInfo,inputs[i]->data(),inputs[i]->size()*sizeof(float),
			inputShape,4,ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&inputTensors[i]);
		if (tensorStatus || !inputTensors[i]) {
			if (tensorStatus) m_ortApi->ReleaseStatus(tensorStatus);
			for (auto* tensor:inputTensors) if (tensor) m_ortApi->ReleaseValue(tensor);
			return std::numeric_limits<double>::quiet_NaN();
		}
	}

	// Must match the names baked into the exported graph by
	// tools/lpips/export_lpips_onnx.py (input_names / output_names).
	const char* inputNames[] = { "img0", "img1" };
	const char* outputNames[] = { "dist" };
	OrtValue* outputTensor = nullptr;

	// The run options live only for this run, under the engine lock, so the token
	// never refers to a released object or to an unloaded runtime.
	OrtRunOptions* runOptions = nullptr;
	OrtStatus* status = cancelToken ? m_ortApi->CreateRunOptions(&runOptions) : nullptr;
#ifdef Q1VIEW_COMPARER_TESTS
	if (cancelToken && prepareProbe) prepareProbe(cancelToken);
#endif
	if (!status && (!cancelToken || cancelToken->beginRun(m_ortApi, runOptions)))
	{
#ifdef Q1VIEW_COMPARER_TESTS
		if (cancelToken && runProbe) runProbe(cancelToken);
#endif
		status = m_ortApi->Run(m_session, runOptions, inputNames, (const OrtValue* const*)inputTensors, 2, outputNames, 1, &outputTensor);
		if (cancelToken) cancelToken->endRun();
	}
	if (runOptions) m_ortApi->ReleaseRunOptions(runOptions);

	double dist = std::numeric_limits<double>::quiet_NaN();
	if (!status && outputTensor)
	{
		float* outData = nullptr;
		OrtStatus* outputStatus=m_ortApi->GetTensorMutableData(outputTensor, (void**)&outData);
		if (!outputStatus && outData)
			dist = (double)outData[0];
		if (outputStatus) m_ortApi->ReleaseStatus(outputStatus);
	}

	if (status) {
		// A cancelled run also ends with an error status, but it is not a failure.
		if (!cancelToken || !cancelToken->cancelled()) {
			const char* msg = m_ortApi->GetErrorMessage(status);
			char err[512];
			snprintf(err, sizeof(err), "ONNX Run failed: %s\n", msg ? msg : "Unknown");
			OutputDebugStringA(err);
		}
		m_ortApi->ReleaseStatus(status);
	}
	if (outputTensor) m_ortApi->ReleaseValue(outputTensor);
	if (inputTensors[0]) m_ortApi->ReleaseValue(inputTensors[0]);
	if (inputTensors[1]) m_ortApi->ReleaseValue(inputTensors[1]);

	return dist;
}
#else
LpipsEngine::~LpipsEngine() {}
bool LpipsEngine::init(const std::wstring& modelPath, const std::string& backendId) { return false; }
double LpipsEngine::distance(const unsigned char* rgbA, const unsigned char* rgbB, int w, int h, int stride, LpipsCancelToken* cancelToken) { return std::numeric_limits<double>::quiet_NaN(); }
#endif

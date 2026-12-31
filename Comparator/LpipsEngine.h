#pragma once

#include <atomic>
#include <mutex>
#include <vector>
#include <string>
#ifdef Q1VIEW_COMPARER_TESTS
#include <functional>
#endif

// Lets another thread end a worker's inferences early. cancel() never waits for
// an inference: the one in flight stops at its next operator, and a call that has
// not started yet returns without running. A token stays cancelled, so every run
// of a worker takes a new one and a stop can never reach a later inference.
class LpipsCancelToken
{
public:
	void cancel();
	bool cancelled() const;
#if defined(Q1VIEW_COMPARER_TESTS) && defined(_WIN64)
	// Whether cancel() would reach into the options of a run.
	bool published() const { std::lock_guard<std::mutex> lock(m_mutex); return m_runOptions != nullptr; }
#endif

private:
	friend class LpipsEngine;

	mutable std::mutex m_mutex; // Guards the members below; never held during an inference.
	bool m_cancelled = false;
#ifdef _WIN64
	// Publishes the options of the run about to start. Returns false, and the run
	// must not start, when the token is already cancelled.
	bool beginRun(const struct OrtApi* ortApi, struct OrtRunOptions* runOptions);
	void endRun();

	const struct OrtApi* m_ortApi = nullptr;
	struct OrtRunOptions* m_runOptions = nullptr;
#endif
};

class LpipsEngine
{
public:
	static LpipsEngine& getInstance();

	// Loads the ONNX model at |modelPath| for backend |backendId| ("alex"/"vgg").
	// The engine holds a single session; selecting a different backend reloads it.
	// Returns true once the requested backend's model is loaded and ready.
	// Thread-safe: serialized against distance() so a reload never frees the
	// session out from under an in-flight inference.
	bool init(const std::wstring& modelPath, const std::string& backendId);

	// True once any model is loaded. Prefer availableFor() when the caller needs
	// a specific backend, since the loaded model may lag a just-changed selection.
	bool available() const { return m_available.load(); }

	// True only when the currently loaded model is the requested backend's.
	bool availableFor(const std::string& backendId) const;

	// Computes LPIPS distance between two RGB888 frames.
	// rgbA and rgbB are assumed to have the same dimensions.
	// Returns NaN on failure and when |cancelToken| ended the call, so a caller that
	// was asked to stop must not report NaN as an error.
	double distance(const unsigned char* rgbA, const unsigned char* rgbB, int w, int h, int stride,
		LpipsCancelToken* cancelToken = nullptr);

#ifdef Q1VIEW_COMPARER_TESTS
	// Run on the calling worker for every inference that can be cancelled: the first one when the images are ready but
	// the token does not know the run yet, the second one when it does and the inference is about to start.
	std::function<void(const LpipsCancelToken*)> prepareProbe, runProbe;
#endif

private:
	LpipsEngine();
	~LpipsEngine();

	std::atomic<bool> m_available;
	std::atomic<int> m_backendIndex{0};
	std::atomic<bool> m_initialized;

	// Serializes init()/distance() so a backend switch (which releases and
	// recreates the ORT session) can never race an in-flight inference.
	mutable std::mutex m_mutex;
	// The model/backend currently loaded, so init() can detect a backend switch
	// and availableFor() can answer which backbone is live. Guarded by m_mutex.
	std::wstring m_modelPath;
	std::string m_backendId;

	void* m_hDll;
#ifdef _WIN64
	const struct OrtApi* m_ortApi;
	struct OrtEnv* m_env;
	struct OrtSession* m_session;
	struct OrtMemoryInfo* m_memoryInfo;

	// Releases the ORT objects and unloads the DLL. Safe to call on a partially
	// initialized engine (used both by the destructor and to roll back a failed init).
	void teardown();
#endif
};

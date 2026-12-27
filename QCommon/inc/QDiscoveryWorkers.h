#pragma once

#include <windows.h>
#include <atomic>
#include <list>
#include <memory>
#include <thread>
#include <utility>

namespace q1view {
// Only the UI owner touches the list. Discarding a result never discards
// ownership of a worker that may still be inside a decoder or filesystem call.
class DiscoveryWorkers {
	struct Worker {
		std::shared_ptr<std::atomic_bool> cancel;
		std::thread thread;

		template<class Task>
		Worker(std::shared_ptr<std::atomic_bool> flag, Task&& task)
			: cancel(std::move(flag)), thread(std::forward<Task>(task)) {}
	};
	std::list<Worker> workers;
public:
	template<class Task>
	void Start(const std::shared_ptr<std::atomic_bool>& cancel, Task&& task)
	{
		for (auto it = workers.begin(); it != workers.end();) {
			if (WaitForSingleObject(it->thread.native_handle(), 0) == WAIT_OBJECT_0) {
				it->thread.join();
				it = workers.erase(it);
			} else ++it;
		}
		workers.emplace_back(cancel, std::forward<Task>(task));
	}

	void Stop()
	{
		for (auto& worker : workers) *worker.cancel = true;
		for (auto& worker : workers) worker.thread.join();
		workers.clear();
	}

	~DiscoveryWorkers() { Stop(); }
};
}

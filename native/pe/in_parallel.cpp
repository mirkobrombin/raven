#include "in_parallel.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <exception>
#include <mutex>
#include <sched.h>
#include <system_error>
#include <thread>
#include <vector>

namespace raven {

void in_parallel(size_t count, const std::function<void(size_t)> &work)
{
	std::atomic<size_t> next{0};
	std::mutex mutex;
	std::exception_ptr failure;
	const auto take = [&] {
		for (size_t index; (index = next.fetch_add(1, std::memory_order_relaxed)) < count;)
			try {
				work(index);
			} catch (...) {
				std::lock_guard lock(mutex);
				if (!failure)
					failure = std::current_exception();
			}
	};
	constexpr size_t most_helpers = 3;
	cpu_set_t usable;
	const size_t processors = ::sched_getaffinity(0, sizeof usable, &usable) == 0 ? size_t(CPU_COUNT(&usable)) : 1;
	const size_t helpers = count ? std::min({count - 1, processors - 1, most_helpers}) : 0;
	{
		std::vector<std::jthread> threads;
		threads.reserve(helpers);
		// The runtime's signals are for the threads that expect them.
		sigset_t all, before;
		::sigfillset(&all);
		::pthread_sigmask(SIG_SETMASK, &all, &before);
		try {
			while (threads.size() < helpers)
				threads.emplace_back(take);
		} catch (const std::system_error &) {
		}
		::pthread_sigmask(SIG_SETMASK, &before, nullptr);
		take();
	}
	if (failure)
		std::rethrow_exception(failure);
}

}

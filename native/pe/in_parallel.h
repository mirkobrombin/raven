#pragma once

#include <cstddef>
#include <csignal>
#include <functional>
#include <future>
#include <system_error>
#include <utility>

namespace raven {

// Does work(0) to work(count - 1), each once and in no order, on this thread and on others when there are processors for them, and returns
// when all are done, with no thread left behind. The first exception one ends in is thrown here once the others are over.
void in_parallel(size_t count, const std::function<void(size_t)> &work);

// Starts work on a thread of its own, or leaves it for when its result is asked for if there can be none. What it refers to outlives the
// future, whose destructor waits for it.
template <typename Work>
auto beside(Work work) -> std::future<decltype(work())>
{
	// The runtime's signals are for the threads that expect them.
	sigset_t all, before;
	::sigfillset(&all);
	::pthread_sigmask(SIG_SETMASK, &all, &before);
	std::future<decltype(work())> result;
	try {
		result = std::async(std::launch::async, work);
	} catch (const std::system_error &) {
		result = std::async(std::launch::deferred, std::move(work));
	}
	::pthread_sigmask(SIG_SETMASK, &before, nullptr);
	return result;
}

}

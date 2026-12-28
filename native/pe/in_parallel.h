#pragma once

#include <cstddef>
#include <functional>

namespace raven {

// Does work(0) to work(count - 1), each once and in no order, on this thread and on others when there are processors for them, and returns
// when all are done, with no thread left behind. The first exception one ends in is thrown here once the others are over.
void in_parallel(size_t count, const std::function<void(size_t)> &work);

}

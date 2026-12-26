#pragma once

#include <cstdint>
#include <vector>

namespace raven::shader {

// Makes the instructions of a Direct3D 10 effect expression the way Windows reads them: nothing that no result needs, results written where
// they belong at once, and as few temporaries as there are numbers in use at the same time. Answers how many instructions are left.
uint32_t tidy_expression(std::vector<uint32_t> &code);

}

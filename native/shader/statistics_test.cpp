// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The numbers kept about programs, against those Windows' compiler wrote beside its own.

#include "sm4.h"

#include <cstring>
#include <iostream>
#include <iterator>

using DWORD = uint32_t;
using UINT = uint32_t;

#include "../../testdata/native_loader/reflected_code.inc"
#include "../../testdata/native_loader/reflected_shaders.h"

int main()
{
	int failures = 0;
	for (size_t shader = 0; shader + 1 < std::size(reflected_places); ++shader) {
		const uint32_t *const container = reflected_code + reflected_places[shader];
		std::vector<uint32_t> program, wanted;
		for (uint32_t part = 0; part < container[7]; ++part) {
			const uint32_t *const chunk = container + container[8 + part] / 4;
			if (!std::memcmp(chunk, "SHDR", 4) || !std::memcmp(chunk, "SHEX", 4))
				program.assign(chunk + 2, chunk + 2 + chunk[1] / 4);
			else if (!std::memcmp(chunk, "STAT", 4))
				wanted.assign(chunk + 2, chunk + 2 + chunk[1] / 4);
		}
		const auto counted = raven::shader::sm4::statistics(program);
		if (counted.size() != wanted.size()) {
			std::cout << "FAIL " << reflected_shaders[shader].name << ": " << counted.size() << " numbers, not " << wanted.size() << "\n";
			++failures;
			continue;
		}
		for (size_t at = 0; at < wanted.size(); ++at)
			if (counted[at] != wanted[at]) {
				std::cout << "FAIL " << reflected_shaders[shader].name << ": number " << at << " is " << counted[at] << ", not " << wanted[at] << "\n";
				++failures;
			}
	}
	std::cout << std::size(reflected_places) - 1 << " programs, " << failures << " differences\n";
	return failures ? 1 : 0;
}

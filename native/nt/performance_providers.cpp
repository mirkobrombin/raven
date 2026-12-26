// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "kernel_context.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

// The counters a program provides itself, advapi32.dll's PerfStartProvider and what goes with it: sets of counters, and instances whose
// values are in the program's memory. No other program is told of them here.

namespace raven {

namespace {

constexpr uint32_t error_invalid_handle = 6, error_out_of_memory = 14, error_invalid_parameter = 87, error_already_exists = 183, error_not_found = 1168;
constexpr uint64_t by_reference = 1;

struct ProvidedCounter {
	uint32_t id = 0, size = 0;
	uint64_t attributes = 0;
};

struct ProvidedInstance {
	std::vector<uint8_t> set;
	std::u16string name;
	uint32_t id = 0;
};

class CounterProvider : public KernelObject {
public:
	std::map<std::vector<uint8_t>, std::vector<ProvidedCounter>> sets;
	std::map<uint64_t, ProvidedInstance> instances;
};

class Providers {
public:
	explicit Providers(KernelContext &context) : context(context) {}

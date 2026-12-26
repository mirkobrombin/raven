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

	void start(ApiCall &call) const
	{
		if (!call[0] || !call[2]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto made = context.objects.add_object(std::make_shared<CounterProvider>());
		if (!made.status)
			call.store_pointer(call[2], made.value);
		call.ret(made.status ? error_out_of_memory : 0);
	}
	void stop(ApiCall &call) const
	{
		const auto provider = of(call);
		if (!provider)
			return;
		for (const auto &[block, instance] : provider->instances)
			context.allocator.release(block);
		context.objects.close(call[0]);
	}
	// PerfSetCounterSetInfo(provider, set, size): PERF_COUNTERSET_INFO with a PERF_COUNTER_INFO for each counter after it.
	void describe(ApiCall &call) const
	{
		constexpr size_t set_size = 40, counter_size = 32, most = 64000;
		const auto provider = of(call);
		if (!provider)
			return;
		if (!call[1] || call.u32(2) < set_size + counter_size) {
			call.ret(error_invalid_parameter);
			return;
		}
		const uint32_t count = call.load<uint32_t>(call[1] + 32);
		if (!count || count > most || call.u32(2) < set_size + count * counter_size) {
			call.ret(error_invalid_parameter);
			return;
		}
		std::vector<ProvidedCounter> counters(count);
		for (size_t index = 0; index < count; ++index) {
			const uint64_t at = call[1] + set_size + index * counter_size;
			counters[index] = {call.load<uint32_t>(at), call.load<uint32_t>(at + 16), call.load<uint64_t>(at + 8)};
		}
		call.ret(provider->sets.emplace(call.read(call[1], 16), std::move(counters)).second ? 0 : error_already_exists);
	}
	// PerfCreateInstance and PerfQueryInstance(provider, set, name, id) give the instance; the last error tells what is wrong.
	void create(ApiCall &call) const
	{
		const auto [provider, wanted] = asked(call);
		if (!provider)
			return;
		const auto set = provider->sets.find(wanted.set);
		if (set == provider->sets.end() || find(*provider, wanted)) {
			call.fail(set == provider->sets.end() ? error_not_found : error_already_exists);
			return;
		}
		constexpr size_t header = 32;
		const size_t name_at = header + 8 * set->second.size(), name_size = 2 * (wanted.name.size() + 1);
		std::vector<uint8_t> bytes((name_at + name_size + 7) / 8 * 8);
		std::memcpy(bytes.data(), wanted.set.data(), 16);
		const uint32_t numbers[] = {uint32_t(bytes.size()), wanted.id, uint32_t(name_at), uint32_t(name_size)};
		std::memcpy(bytes.data() + 16, numbers, sizeof numbers);
		std::memcpy(bytes.data() + name_at, wanted.name.data(), name_size - 2);
		const uint64_t block = context.allocator.allocate(bytes.size(), true);
		if (!block) {
			call.fail(error_out_of_memory);
			return;
		}
		call.write(block, bytes);
		provider->instances.emplace(block, wanted);
		call.ret(block);
	}
	void query(ApiCall &call) const
	{
		const auto [provider, wanted] = asked(call);
		if (!provider)
			return;
		if (const uint64_t found = find(*provider, wanted))
			call.ret(found);
		else
			call.fail(error_not_found);
	}
	void drop(ApiCall &call) const
	{
		const auto provider = of(call);
		if (!provider)
			return;
		if (!provider->instances.erase(call[1]))
			call.ret(error_invalid_parameter);
		else
			context.allocator.release(call[1]);
	}
	// Changes the value of a counter that has the size and is not one the program keeps elsewhere, or is, when that is what is set.
	void change(ApiCall &call, uint32_t size, bool reference, const std::function<uint64_t(uint64_t)> &changed) const
	{
		const auto provider = of(call);
		if (!provider)
			return;
		const auto instance = provider->instances.find(call[1]);
		if (instance == provider->instances.end()) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto &counters = provider->sets.at(instance->second.set);
		const auto counter = std::find_if(counters.begin(), counters.end(), [&](const auto &known) { return known.id == call.u32(2); });
		if (counter == counters.end()) {
			call.ret(error_not_found);
			return;
		}
		if (bool(counter->attributes & by_reference) != reference || (!reference && counter->size != size)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const uint64_t at = call[1] + 32 + 8 * uint64_t(counter - counters.begin());
		if (reference)
			call.store_pointer(at, call[3]);
		else if (size == 4)
			call.store<uint32_t>(at, uint32_t(changed(call.load<uint32_t>(at))));
		else
			call.store<uint64_t>(at, changed(call.load<uint64_t>(at)));
	}

private:
	std::shared_ptr<CounterProvider> of(ApiCall &call) const
	{
		auto provider = context.objects.object_as<CounterProvider>(call[0]);
		call.ret(provider ? 0 : error_invalid_handle);
		return provider;
	}
	std::pair<std::shared_ptr<CounterProvider>, ProvidedInstance> asked(ApiCall &call) const
	{
		const auto provider = context.objects.object_as<CounterProvider>(call[0]);
		if (!provider || !call[1] || !call[2]) {
			call.fail(provider ? error_invalid_parameter : error_invalid_handle);
			return {};
		}
		return {provider, {call.read(call[1], 16), call.wide(call[2]), call.u32(3)}};
	}
	static uint64_t find(const CounterProvider &provider, const ProvidedInstance &wanted)
	{
		for (const auto &[block, known] : provider.instances)
			if (known.set == wanted.set && known.name == wanted.name && known.id == wanted.id)
				return block;
		return 0;
	}

	KernelContext &context;
};

}

void register_performance_provider_api(ApiRegistry &registry, KernelContext &context)
{
	const Providers providers(context);
	for (const char *name : {"PerfStartProvider", "PerfStartProviderEx"})
		registry.add(name, 3, [providers](ApiCall &call) { providers.start(call); });
	registry.add("PerfStopProvider", 1, [providers](ApiCall &call) { providers.stop(call); });
	registry.add("PerfSetCounterSetInfo", 3, [providers](ApiCall &call) { providers.describe(call); });
	registry.add("PerfCreateInstance", 4, [providers](ApiCall &call) { providers.create(call); });
	registry.add("PerfQueryInstance", 4, [providers](ApiCall &call) { providers.query(call); });
	registry.add("PerfDeleteInstance", 2, [providers](ApiCall &call) { providers.drop(call); });
	registry.add("PerfSetCounterRefValue", 4, [providers](ApiCall &call) { providers.change(call, 0, true, {}); });
	enum class Change { set, increment, decrement };
	for (const auto &[verb, change] : {std::pair{"Set", Change::set}, {"Increment", Change::increment}, {"Decrement", Change::decrement}})
		for (const bool large : {false, true})
			// A 32-bit program passes a large value as two words.
			registry.add(std::string("Perf") + verb + (large ? "ULongLongCounterValue" : "ULongCounterValue"), large ? 5 : 4,
				[providers, change, large](ApiCall &call) {
					const uint64_t value = !large ? call.u32(3) : call.pointer_width() == 8 ? call[3] : call.u32(3) | uint64_t(call.u32(4)) << 32;
					providers.change(call, large ? 8 : 4, false, [&](uint64_t before) {
						return change == Change::set ? value : change == Change::increment ? before + value : before - value;
					});
				});
}

}

#include "guest_events.h"

#include <chrono>
#include <cstdio>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace raven {

static std::unique_ptr<GuestEvents> process_events;
static std::atomic<GuestEvents *> process_active{nullptr};

GuestEvents::GuestEvents(uint8_t *table, std::function<int(int)> give, std::function<void(int)> drop, std::function<void(bool)> alerting)
	: table(table), give(std::move(give)), drop(std::move(drop)), alerting(std::move(alerting))
{
}

GuestEvents *GuestEvents::active()
{
	return process_active.load(std::memory_order_acquire);
}

void GuestEvents::activate(std::unique_ptr<GuestEvents> events)
{
	// How many sets and resets the guest made itself is told as its table goes, with RAVEN_TRACE_GUEST_EVENTS.
	if (process_events && std::getenv("RAVEN_TRACE_GUEST_EVENTS")) {
		const auto &refusals = process_events->refusals;
		std::fprintf(stderr, "guest events: %llu sets and resets made by the guest, %llu handles offered, refused: access %llu held %llu "
			"taken %llu descriptor %llu given %llu changed %llu, left to the turn %llu, looked at %llu\n",
			(unsigned long long)process_events->made_by_guest(),
			(unsigned long long)process_events->handles_offered(), (unsigned long long)refusals[0].load(), (unsigned long long)refusals[1].load(),
			(unsigned long long)refusals[2].load(), (unsigned long long)refusals[3].load(), (unsigned long long)refusals[4].load(),
			(unsigned long long)refusals[5].load(), (unsigned long long)process_events->left_to_turn.load(),
			(unsigned long long)process_events->looked_at.load());
	}
	process_active.store(events.get(), std::memory_order_release);
	process_events = std::move(events);
}

std::optional<uint64_t> GuestEvents::ticket(uint64_t handle) const
{
	const size_t index = slot_of(handle);
	std::lock_guard held(lock);
	if (std::atomic_ref(word(header + index * slot_size + slot_handle)).load(std::memory_order_relaxed))
		return std::nullopt;
	return tickets[index];
}

bool GuestEvents::offer(uint64_t handle, const void *event, int descriptor, uint64_t ticket, bool wait,
	const std::function<bool()> &allowed, bool query)
{
	if (!handle)
		return false;
	const int guest = give(descriptor);
	if (guest < 0) {
		refused(Refusal::given);
		return false;
	}
	{
		const size_t index = slot_of(handle);
		std::lock_guard held(lock);
		std::atomic_ref holder(word(header + index * slot_size + slot_handle));
		if (tickets[index] == ticket && !holder.load(std::memory_order_relaxed) && allowed()) {
			std::atomic_ref(*reinterpret_cast<int32_t *>(slot(index) + slot_descriptor)).store(guest, std::memory_order_relaxed);
			holder.store(handle | (wait ? waitable : 0) | (query ? queryable : 0), std::memory_order_release);
			owners[index] = event;
			used.push_back(index);
			offered.fetch_add(1, std::memory_order_relaxed);
			return true;
		}
	}
	refused(Refusal::changed);
	drop(guest);
	return false;
}

void GuestEvents::withdraw(uint64_t handle)
{
	const size_t index = slot_of(handle);
	std::lock_guard held(lock);
	++tickets[index];
	if ((std::atomic_ref(word(header + index * slot_size + slot_handle)).load(std::memory_order_relaxed) & ~(paused | waitable | queryable)) == handle)
		empty(index);
}

void GuestEvents::withdraw_event(const void *event)
{
	std::lock_guard held(lock);
	for (const size_t index : std::vector<size_t>(used))
		if (owners[index] == event) {
			++tickets[index];
			empty(index);
		}
}

void GuestEvents::pause_event(const void *event)
{
	std::lock_guard held(lock);
	for (const size_t index : used)
		if (owners[index] == event) {
			std::atomic_ref holder(word(header + index * slot_size + slot_handle));
			holder.store(holder.load(std::memory_order_relaxed) | paused, std::memory_order_seq_cst);
			wait_unused(index);
		}
}

void GuestEvents::resume_event(const void *event, const std::function<bool()> &free)
{
	std::lock_guard held(lock);
	if (!free())
		return;
	for (const size_t index : used)
		if (owners[index] == event) {
			std::atomic_ref holder(word(header + index * slot_size + slot_handle));
			holder.store(holder.load(std::memory_order_relaxed) & ~paused, std::memory_order_release);
		}
}

void GuestEvents::flush()
{
	std::vector<int> closed;
	{
		std::lock_guard held(lock);
		closed.swap(closing);
	}
	for (const int descriptor : closed)
		drop(descriptor);
}

void GuestEvents::hold()
{
	std::lock_guard held(lock);
	if (holders++)
		return;
	// The guest counts itself among a slot's users before it looks at the header: once the header is set, a guest that did not see it
	// is among the users of its slot, and its ioctl is over when they are none.
	std::atomic_ref(word(barred)).store(1, std::memory_order_seq_cst);
	for (const size_t index : used)
		wait_unused(index);
}

void GuestEvents::release()
{
	std::lock_guard held(lock);
	if (holders && !--holders)
		std::atomic_ref(word(barred)).store(0, std::memory_order_release);
}

void GuestEvents::shut()
{
	closing_down.store(true, std::memory_order_release);
	std::atomic_ref(word(barred)).store(1, std::memory_order_seq_cst);
}

void GuestEvents::stop_tries()
{
	// A thread looks at the header between two tries, each a system call that does not sleep.
	if (std::atomic_ref(*reinterpret_cast<uint32_t *>(table + tries)).exchange(0, std::memory_order_acq_rel))
		std::this_thread::sleep_for(std::chrono::microseconds(200));
}

uint32_t GuestEvents::told_users(char *into, size_t size) const
{
	uint32_t all = 0;
	size_t at = 0;
	for (size_t index = 0; index < slots; ++index)
		if (const uint32_t users = std::atomic_ref(*reinterpret_cast<uint32_t *>(slot(index) + slot_users)).load()) {
			all += users;
			if (at < size)
				at += snprintf(into + at, size - at, " slot %zu users %u", index, users);
		}
	return all;
}

uint64_t GuestEvents::made_by_guest() const
{
	return std::atomic_ref(word(made)).load(std::memory_order_relaxed);
}

void GuestEvents::empty(size_t index)
{
	std::atomic_ref(word(header + index * slot_size + slot_handle)).store(0, std::memory_order_seq_cst);
	wait_unused(index);
	closing.push_back(std::atomic_ref(*reinterpret_cast<int32_t *>(slot(index) + slot_descriptor)).load(std::memory_order_relaxed));
	owners[index] = nullptr;
	used.erase(std::find(used.begin(), used.end(), index));
}

void GuestEvents::wait_unused(size_t index) const
{
	// A guest among the users is between two instructions of its prelude, or in the one ioctl: one the runtime stops there is moved out
	// of the window first (see NativeThreads), so the wait is for a thread that runs.
	std::atomic_ref users(*reinterpret_cast<uint32_t *>(slot(index) + slot_users));
	if (!users.load(std::memory_order_acquire))
		return;
	// A user may be asleep in a wait, which only the alert ends; a wait that begins once it is set ends at once.
	alerting(true);
	const auto began = std::chrono::steady_clock::now();
	bool told = false;
	for (unsigned round = 0; users.load(std::memory_order_acquire) && !shut_down(); ++round)
		if (round > 1000 && !told && std::chrono::steady_clock::now() - began > std::chrono::seconds(2)) {
			told = true;
			fprintf(stderr, "diag: slot %zu waits for %u users\n", index, users.load());
		} else if (round < 1000)
			__builtin_ia32_pause();
		else
			std::this_thread::yield();
	alerting(false);
}

}

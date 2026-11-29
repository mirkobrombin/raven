#pragma once

#include "guest_events.h"
#include "objects.h"

#include <vector>

namespace raven {

std::optional<uint32_t> event_access(uint32_t requested);

class EventObject : public KernelObject {
public:
	EventObject(uint32_t type, bool signaled);
	explicit EventObject(int descriptor);
	~EventObject() override;
	int signaled(uint32_t thread) const override;
	void consume(uint32_t thread) override;
	bool try_consume(uint32_t thread) override;
	int set_state(bool signaled) override;
	bool describe(InheritedHandle &record) const override;
	std::u16string_view type_name() const override { return u"Event"; }
	bool closes_beside() const override { return true; }
	bool manual_reset() const { return type == 0; }
	// A pulse for one waiting thread: the event looks signaled to that thread alone until its wait takes it or the pulse is revoked,
	// so a waiter that the scheduler looks at later is still released and nobody else ever sees the event set.
	void grant_pulse(uint32_t thread);
	void revoke_pulse(uint32_t thread);
	// Releases the host threads blocked on the event the way a pulse does, without changing its state. True when that used up the
	// pulse of an auto-reset event.
	bool pulse_host_waiters();
	// Shows the event set to the processes that share it. The caller resets it; a waiter there is released only if it looks before that.
	void pulse_other_processes();
	// Pulses the waits of the process's table (kernel_waits.h); true when that used up the pulse of an auto-reset event.
	bool pulse_table_waiters();
	// The event in the process's table, or 0 once it is shared with other processes.
	uint32_t table_object() const;
	// Whether the guest may set and reset the event itself (guest_events.h): it was never shared and nothing holds it back. Atomics alone,
	// so the guest events table may ask under its own lock.
	bool guest_may_work() const;
	// Holds the event back from the guest while the runtime looks at a wait for it by itself, and lets it go again.
	void hold_from_guest();
	void give_back_to_guest();
	// Whether the event was offered to the guest already (NativeObjects::offer_to_guest): a set answered beside the turn, which cannot
	// hand the guest a descriptor, leaves the first one to the turn, which offers it. An event held back meanwhile is offered again once
	// let go (give_back_to_guest).
	bool offer_due() const { return GuestEvents::active() && !offer_tried.load(std::memory_order_acquire) && guest_may_work(); }
	void offering() { offer_tried.store(true, std::memory_order_release); }
	std::atomic<uint32_t> *wait_word() const override;
	// The inode of the memory the processes that share the event map, the same in each of them; 0 for an event not shared.
	uint64_t shared_inode() const;

private:
	friend class NativeObjects;
	struct Shared;
	struct Waiter { bool ready = false; };
	mutable std::mutex mutex;
	mutable std::condition_variable changed;
	uint32_t type;
	mutable bool local_signaled;
	std::deque<std::shared_ptr<Waiter>> waiters;
	std::vector<uint32_t> pulses;
	mutable int descriptor = -1;
	mutable Shared *shared = nullptr;
	mutable uint32_t waits_object = 0;
	std::atomic<uint32_t> guest_holds{0};
	mutable std::atomic<bool> guest_gone{false};
	std::atomic<bool> offer_tried{false};
	bool is_set() const;
	bool take(uint32_t thread);
};

}

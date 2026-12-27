#include "object_api.h"
#include "event.h"
#include "threads.h"

#include <array>
#include <new>
#include <stdexcept>

namespace raven {

NativeObjectAPI::NativeObjectAPI(NativeProcess &process, NativeEnvironment &environment, NativeObjects &objects,
	std::chrono::steady_clock::time_point deadline)
	: process(process), environment(environment), objects(objects), deadline(deadline) {}

std::span<const std::string_view> NativeObjectAPI::nt_exports()
{
	static constexpr std::array<std::string_view,7> names{
		"NtClose","NtCompareObjects","NtCreateEvent","NtQueryEvent","NtResetEvent","NtSetEvent","NtWaitForSingleObject"};
	return names;
}

static void put(std::span<uint8_t> bytes, size_t at, uint64_t value, size_t width)
{
	for (size_t byte=0; byte<width; ++byte) bytes[at+byte]=uint8_t(value>>(byte*8));
}

// With a host thread for each guest thread, the threads that waited for the event in the process's table before it was set take their
// turn first.
static std::vector<NativeThreads::Waiter> waiters_of(NativeObjects &objects, NativeThreads &threads, uint64_t handle)
{
	const auto event = objects.object_as<EventObject>(handle);
	return threads.waiting_for(event ? event->table_object() : 0);
}

static uint32_t error(uint32_t status)
{
	if (status==0xc0000008U) return 6;
	if (status==0xc0000024U) return 6;
	if (status==0xc0000022U) return 5;
	if (status==0xc0000005U) return 998;
	if (status==0xc00000bbU) return 120;
	if (status==0xc000009aU) return 8;
	return 87;
}

void NativeObjectAPI::register_handles(ApiRegistry &registry, NativeObjects &objects)
{
	registry.add("CloseHandle", 1, [&objects](ApiCall &call) {
		std::optional<uint32_t> beside;
		if (call.alone && !(beside=objects.close_alone(call[0]))) throw ApiNeedsTurn{};
		const uint32_t status=beside ? *beside : objects.close(call[0]);
		if (status) call.fail(error(status), 0);
		else call.ret(1);
	});
	registry.add("NtCompareObjects", 2, [&objects](ApiCall &call) { call.ret(objects.compare(call[0], call[1])); });
	registry.add("CompareObjectHandles", 2, [&objects](ApiCall &call) {
		const uint32_t status = objects.compare(call[0], call[1]);
		if (status)
			call.fail(status == 0xc0000008U ? 6 : 1656, 0);
		else
			call.ret(1);
	});
}

void NativeObjectAPI::register_served(ApiRegistry &registry, NativeObjects &objects, NativeThreads &threads)
{
	register_handles(registry, objects);
	for (const bool set : {true, false})
		registry.add(set ? "SetEvent" : "ResetEvent", 1, [&objects, &threads, set](ApiCall &call) {
			if (set && call.process.serving() && !call.process.serving_queued() && threads.others_waiting()) {
				call.process.decline_served();
				return;
			}
			std::vector<NativeThreads::Waiter> waited;
			if (set && threads.host_threads())
				waited=waiters_of(objects, threads, call[0]);
			const uint32_t status=objects.set_event(call[0], set).status;
			// On one processor the thread the event wakes runs before the setter goes on, as Windows lets it (see hand_over_to).
			if (set && !status && threads.host_threads())
				threads.hand_over_to(waited);
			else if (set && !status && !call.process.serving())
				threads.hand_over();
			if (status) call.fail(error(status), 0);
			else {
				call.ret(1);
				// The next set or reset of this handle the guest may make itself.
				objects.offer_to_guest(call[0]);
			}
		});
}

std::optional<uint64_t> NativeObjectAPI::query_alone(NativeProcess &process, const NativeObjects &objects, const uint64_t *arguments)
{
	if (uint32_t(arguments[1]) || uint32_t(arguments[3])<8) return std::nullopt;
	uint64_t length_address=0;
	if (!process.read_alone(arguments[4]+40,&length_address,sizeof length_address)) return std::nullopt;
	const auto state=objects.query_event_alone(arguments[0]);
	if (!state) return std::nullopt;
	const uint32_t length=8;
	if (length_address && !process.write_alone(length_address,&length,sizeof length)) return std::nullopt;
	if (!process.write_alone(arguments[2],&*state,sizeof *state)) return std::nullopt;
	return 0;
}

bool NativeObjectAPI::dispatch(std::string_view name)
{
	if (file_io(name)) return true;
	const bool nt=name.starts_with("Nt");
	const bool create=name=="NtCreateEvent" || name=="CreateEventA" || name=="CreateEventW";
	// An event with a name, whether made or opened, is a shared object that the registry handlers keep; so is one whose security
	// attributes may ask for an inheritable handle.
	if (!nt && create) {
		const auto args=process.api_arguments(4);
		if (args[0] || args[3]) return false;
	}
	const bool close=name=="NtClose" || name=="CloseHandle" || name=="_lclose" || name=="LZClose";
	const bool set=name=="NtSetEvent" || name=="SetEvent" || name=="NtResetEvent" || name=="ResetEvent";
	const bool query=name=="NtQueryEvent";
	// The native waits are the scheduler's (thread_api), which also runs APCs for an alertable one.
	const bool wait=!cooperative && name=="WaitForSingleObject";
	if (!create && !close && !set && !query && !wait) return false;
	const auto args=process.api_arguments(create ? (nt ? 5 : 4) : close ? 1 : set ? (nt ? 2 : 1) : query ? 5 : 2);
	uint32_t status=0;
	uint64_t result=0;
	const auto writable=[&](uint64_t address,size_t size) {
		const auto previous=process.read_memory(address,size); process.write_memory(address,previous);
	};
	try {
		if (create) {
			if (nt) writable(args[0],8);
			// OBJECT_ATTRIBUTES without a name (the Cygwin runtime passes them for inheritance and security) make an unnamed event,
			// inheritable with OBJ_INHERIT; a named native event is not made here.
			bool named=false,inherit=false;
			if (nt && args[2]) {
				const auto attributes=process.read_memory(args[2],32);
				for (size_t byte=16; byte<24; ++byte) named|=attributes[byte]!=0;
				inherit=attributes[24] & 2;
			}
			if (named) status=0xc00000bbU;
			else {
				const auto made=objects.create_event(nt ? uint32_t(args[1]) : 0x1f0003,
					nt ? uint32_t(args[3]) : uint32_t(args[1]) ? 0 : 1,nt ? uint8_t(args[4])!=0 : uint32_t(args[2])!=0);
				status=made.status; result=made.value;
				if (!status && inherit) objects.set_inherit(result,true);
				if (nt && !status) {
					std::array<uint8_t,8> output{}; put(output,0,result,8);
					try { process.write_memory(args[0],output); }
					catch (...) { objects.close(result); throw; }
				}
			}
		} else if (close) {
			status=objects.close(args[0]); result=1;
		} else if (set) {
			if (nt && args[1]) writable(args[1],4);
			const bool signal=name=="NtSetEvent" || name=="SetEvent";
			std::vector<NativeThreads::Waiter> waited;
			if (signal && threads && threads->host_threads())
				waited=waiters_of(objects, *threads, args[0]);
			const auto changed=objects.set_event(args[0],signal);
			status=changed.status; result=1;
			// On one processor the thread the event wakes runs before the setter goes on, as Windows lets it (see hand_over_to).
			if (signal && !status && threads && threads->host_threads())
				threads->hand_over_to(waited);
			else if (signal && !status && threads)
				threads->hand_over();
			if (nt && args[1] && !status) { std::array<uint8_t,4> output{}; put(output,0,changed.value,4); process.write_memory(args[1],output); }
			// The next set or reset of this handle the guest may make itself.
			if (!status) objects.offer_to_guest(args[0]);
		} else if (query) {
			if (uint32_t(args[1])!=0) status=0xc00000bbU;
			else {
				if (args[4]) { std::array<uint8_t,4> length{}; put(length,0,8,4); process.write_memory(args[4],length); }
				if (uint32_t(args[3])<8) status=0xc0000004U;
				else {
					const auto state=objects.query_event(args[0]); status=state.status;
					if (!status) { std::array<uint8_t,8> output{}; put(output,0,state.value,8); process.write_memory(args[2],output); }
					// The next question about this handle the guest may answer itself.
					if (!status) objects.offer_to_guest(args[0]);
				}
			}
		} else {
			std::optional<int64_t> timeout;
			if (uint32_t(args[1])!=UINT32_MAX) timeout=-int64_t(uint32_t(args[1]))*10000;
			const auto waited=objects.wait(args[0],timeout,deadline);
			if (waited.runtime_timeout) throw NativeResult{NativeStop::timeout,0,process.context().registers.rip,0};
			status=waited.status;
		}
	} catch (const std::bad_alloc &) { status=0xc000009aU; }
	catch (const std::runtime_error &failure) {
		const std::string_view message=failure.what();
		if (message.find("readable")==message.npos && message.find("writable")==message.npos) throw;
		status=0xc0000005U;
	}
	if (!nt && status && !(wait && status==0x102)) environment.set_last_error(error(status));
	// CreateEvent clears the last error when it makes a new event, as it sets ERROR_ALREADY_EXISTS for a name already taken.
	if (!nt && create && !status) environment.set_last_error(0);
	if (name=="_lclose" || name=="LZClose") { process.return_api(status && name=="_lclose" ? 0xffffffffU : 0U); return true; }
	process.return_api(nt ? status : wait ? status==0 ? 0 : status==0x102 ? 0x102 : UINT32_MAX : status ? 0 : result);
	return true;
}

}

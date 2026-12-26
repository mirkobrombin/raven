// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The runtime's exceptions, its tracing, its places and its resource manager.

#include "engine.h"

#include <agents.h>

#define EXCEPTION_CLASS(name) \
	name::name(const char *text) noexcept : exception(text) {} \
	name::name() noexcept : exception() {}

namespace {

volatile LONG last_object = -1;

}

int raven::next_object_id()
{
	return static_cast<int>(InterlockedIncrement(&last_object));
}

namespace Concurrency {

EXCEPTION_CLASS(bad_target)
EXCEPTION_CLASS(context_self_unblock)
EXCEPTION_CLASS(context_unblock_unbalanced)
EXCEPTION_CLASS(default_scheduler_exists)
EXCEPTION_CLASS(improper_lock)
EXCEPTION_CLASS(improper_scheduler_attach)
EXCEPTION_CLASS(improper_scheduler_detach)
EXCEPTION_CLASS(improper_scheduler_reference)
EXCEPTION_CLASS(invalid_link_target)
EXCEPTION_CLASS(invalid_multiple_scheduling)
EXCEPTION_CLASS(invalid_oversubscribe_operation)
EXCEPTION_CLASS(invalid_scheduler_policy_key)
EXCEPTION_CLASS(invalid_scheduler_policy_thread_specification)
EXCEPTION_CLASS(invalid_scheduler_policy_value)
EXCEPTION_CLASS(message_not_found)
EXCEPTION_CLASS(missing_wait)
EXCEPTION_CLASS(nested_scheduler_missing_detach)
EXCEPTION_CLASS(operation_timed_out)
EXCEPTION_CLASS(scheduler_not_attached)
EXCEPTION_CLASS(unsupported_os)

scheduler_resource_allocation_error::scheduler_resource_allocation_error(const char *text, HRESULT error) noexcept : exception(text), _Hresult(error) {}

scheduler_resource_allocation_error::scheduler_resource_allocation_error(HRESULT error) noexcept : exception(), _Hresult(error) {}

HRESULT scheduler_resource_allocation_error::get_error_code() const noexcept
{
	return _Hresult;
}

scheduler_worker_creation_error::scheduler_worker_creation_error(const char *text, HRESULT error) noexcept
	: scheduler_resource_allocation_error(text, error)
{
}

scheduler_worker_creation_error::scheduler_worker_creation_error(HRESULT error) noexcept : scheduler_resource_allocation_error(error) {}

// The names under which the runtime's events are known.
extern _CONCRTIMP const GUID AgentEventGuid = {0xb9b5b78c, 0x0713, 0x4898, {0xa2, 0x1a, 0xc6, 0x79, 0x49, 0xdc, 0xed, 0x07}};
extern _CONCRTIMP const GUID ChoreEventGuid = {0x7e854ec7, 0xcdc4, 0x405a, {0xb5, 0xb2, 0xaa, 0xf7, 0xc9, 0xe7, 0xd4, 0x0c}};
extern _CONCRTIMP const GUID ConcRTEventGuid = {0x72b14a7d, 0x704c, 0x423e, {0x92, 0xf8, 0x7e, 0x6d, 0x64, 0xbc, 0xb9, 0x2a}};
extern _CONCRTIMP const GUID ConcRT_ProviderGuid = {0xf7b697a3, 0x4db5, 0x4d3b, {0xbe, 0x71, 0xc4, 0xd2, 0x84, 0xe6, 0x59, 0x2f}};
extern _CONCRTIMP const GUID ContextEventGuid = {0x5727a00f, 0x50be, 0x4519, {0x82, 0x56, 0xf7, 0x69, 0x98, 0x71, 0xfe, 0xcb}};
extern _CONCRTIMP const GUID LockEventGuid = {0x79a60dc6, 0x5fc8, 0x4952, {0xa4, 0x1c, 0x11, 0x63, 0xae, 0xec, 0x5e, 0xb8}};
extern _CONCRTIMP const GUID PPLParallelForEventGuid = {0x31c8da6b, 0x6165, 0x4042, {0x8b, 0x92, 0x94, 0x9e, 0x31, 0x5f, 0x4d, 0x84}};
extern _CONCRTIMP const GUID PPLParallelForeachEventGuid = {0x5cb7d785, 0x9d66, 0x465d, {0xba, 0xe1, 0x46, 0x11, 0x06, 0x1b, 0x54, 0x34}};
extern _CONCRTIMP const GUID PPLParallelInvokeEventGuid = {0xd1b5b133, 0xec3d, 0x49f4, {0x98, 0xa3, 0x46, 0x4d, 0x1a, 0x9e, 0x46, 0x82}};
extern _CONCRTIMP const GUID ResourceManagerEventGuid = {0x2718d25b, 0x5bf5, 0x4479, {0x8e, 0x88, 0xba, 0xbc, 0x64, 0xbd, 0xbf, 0xca}};
extern _CONCRTIMP const GUID ScheduleGroupEventGuid = {0xe8a3bf1f, 0xa86b, 0x4390, {0x9c, 0x60, 0x53, 0x90, 0xb9, 0x69, 0xd2, 0x2c}};
extern _CONCRTIMP const GUID SchedulerEventGuid = {0xe2091f8a, 0x1e0a, 0x4731, {0x84, 0xa2, 0x0d, 0xd5, 0x7c, 0x8a, 0x52, 0x61}};
extern _CONCRTIMP const GUID VirtualProcessorEventGuid = {0x2f27805f, 0x1676, 0x4ecc, {0x96, 0xfa, 0x7e, 0xb0, 0x9d, 0x44, 0x30, 0x2f}};

// Nobody listens to the events, so a program that asks whether they are on hears no.
namespace {

const details::_CONCRT_TRACE_INFO trace_information{};

}

_CONCRTIMP const details::_CONCRT_TRACE_INFO *_GetConcRTTraceInfo()
{
	return &trace_information;
}

HRESULT EnableTracing()
{
	return S_OK;
}

HRESULT DisableTracing()
{
	return S_OK;
}

void _Trace_ppl_function(const GUID &, unsigned char, ConcRT_EventType) {}

void _Trace_agents(Agents_EventType, __int64, ...) {}

namespace details {

_CONCRTIMP void _ConcRT_Trace(int, const wchar_t *, ...) {}

_CONCRTIMP void _ConcRT_CoreAssert(const char *, const char *, int)
{
	DebugBreak();
}

}

// A place names a processor group's node; the scheduler has only the one.
location::location(_Type type, unsigned int id, unsigned int binding_id, void *binding)
	: _M_type(type), _M_reserved(0), _M_bindingId(binding_id), _M_pBinding(binding)
{
	_M_ptr = nullptr;
	_M_id = id;
}

location location::_Current_node()
{
	return location(location::_NumaNode, 0);
}

location location::current()
{
	return location();
}

location location::from_numa_node(unsigned short node)
{
	ULONG highest = 0;
	GetNumaHighestNodeNumber(&highest);
	if (node > highest)
		throw invalid_operation();
	return location(location::_NumaNode, node);
}

IResourceManager::OSVersion GetOSVersion()
{
	// The number of Windows 8.1, the last this function tells apart; the header has no name for it.
	return static_cast<IResourceManager::OSVersion>(6);
}

unsigned int GetSchedulerId()
{
	return static_cast<unsigned int>(raven::next_object_id());
}

unsigned int GetExecutionContextId()
{
	return static_cast<unsigned int>(raven::next_object_id());
}

namespace {

// Programs with schedulers of their own would get their threads from here.
class Manager : public IResourceManager {
public:
	unsigned int Reference() override { return static_cast<unsigned int>(InterlockedIncrement(&references_)); }
	unsigned int Release() override
	{
		const LONG left = InterlockedDecrement(&references_);
		if (!left)
			delete this;
		return static_cast<unsigned int>(left);
	}
	unsigned int GetAvailableNodeCount() const override { return 1; }
	ITopologyNode *GetFirstNode() const override { return nullptr; }
	void CreateNodeTopology(unsigned int, unsigned int *, unsigned int **, unsigned int *) override { throw invalid_operation(); }
	ISchedulerProxy *RegisterScheduler(IScheduler *scheduler, unsigned int version) override
	{
		if (!scheduler)
			throw std::invalid_argument("pScheduler");
		if (version != CONCRT_RM_VERSION_1)
			throw std::invalid_argument("version");
		throw scheduler_resource_allocation_error(E_NOTIMPL);
	}
	virtual ~Manager() = default;

private:
	volatile LONG references_ = 1;
};

}

IResourceManager *CreateResourceManager()
{
	return new Manager;
}

}

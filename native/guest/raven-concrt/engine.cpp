// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "engine.h"

#include <stdarg.h>

namespace raven {

namespace {

constexpr DWORD idle_milliseconds = 5000;

DWORD thread_slot = TLS_OUT_OF_INDEXES;
volatile LONG last_context = -1;
volatile LONG last_scheduler = -1;
volatile LONG last_group = 0;

SRWLOCK free_lock = SRWLOCK_INIT;
ThreadContext *free_contexts;

SRWLOCK default_lock = SRWLOCK_INIT;
Engine *default_engine;
Concurrency::SchedulerPolicy *default_policy;

DWORD_PTR allowed_processors;

DWORD slot()
{
	if (thread_slot == TLS_OUT_OF_INDEXES) {
		const DWORD made = TlsAlloc();
		if (made == TLS_OUT_OF_INDEXES)
			throw Concurrency::scheduler_resource_allocation_error(HRESULT_FROM_WIN32(GetLastError()));
		if (InterlockedCompareExchange(reinterpret_cast<volatile LONG *>(&thread_slot), static_cast<LONG>(made),
			static_cast<LONG>(TLS_OUT_OF_INDEXES)) != static_cast<LONG>(TLS_OUT_OF_INDEXES))
			TlsFree(made);
	}
	return thread_slot;
}

Engine *default_scheduler()
{
	Guard guard(default_lock);
	if (!default_engine)
		default_engine = default_policy ? new Engine(*default_policy) : new Engine(Concurrency::SchedulerPolicy());
	return default_engine;
}

ThreadContext *make_context()
{
	ThreadContext *context;
	{
		Guard guard(free_lock);
		context = free_contexts;
		if (context)
			free_contexts = context->next_free;
	}
	if (!context) {
		context = new ThreadContext;
		context->gate = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!context->gate) {
			const DWORD error = GetLastError();
			delete context;
			throw Concurrency::scheduler_resource_allocation_error(HRESULT_FROM_WIN32(error));
		}
	}
	context->id = static_cast<unsigned int>(InterlockedIncrement(&last_context));
	context->group = 0;
	context->processor = UINT_MAX;
	context->blocked = 0;
	context->collection = nullptr;
	context->worker_of = nullptr;
	context->inline_depth = 0;
	return context;
}

// A schedule group only names the tasks put into it: the scheduler's threads take every task in order.
class Group : public Concurrency::ScheduleGroup {
public:
	explicit Group(Engine *engine) : engine_(engine), id_(static_cast<unsigned int>(InterlockedIncrement(&last_group))) { engine_->Reference(); }
	void ScheduleTask(Concurrency::TaskProc function, void *data) override
	{
		Task *task = new Task{function, data, this};
		Reference();
		try {
			engine_->submit(run, task, nullptr, id_);
		} catch (...) {
			delete task;
			Release();
			throw;
		}
	}
	unsigned int Id() const override { return id_; }
	unsigned int Reference() override { return static_cast<unsigned int>(InterlockedIncrement(&references_)); }
	unsigned int Release() override
	{
		const LONG left = InterlockedDecrement(&references_);
		if (!left)
			delete this;
		return static_cast<unsigned int>(left);
	}
	~Group() override { engine_->Release(); }

private:
	// A task keeps its group.
	struct Task {
		Concurrency::TaskProc function;
		void *data;
		Group *group;
	};
	static void __cdecl run(void *data)
	{
		const Task task = *static_cast<Task *>(data);
		delete static_cast<Task *>(data);
		task.function(task.data);
		task.group->Release();
	}

	Engine *engine_;
	unsigned int id_;
	volatile LONG references_ = 1;
};

}

ThreadContext *known_context()
{
	return thread_slot == TLS_OUT_OF_INDEXES ? nullptr : static_cast<ThreadContext *>(TlsGetValue(thread_slot));
}

ThreadContext *current_context()
{
	const DWORD index = slot();
	auto *context = static_cast<ThreadContext *>(TlsGetValue(index));
	if (!context) {
		context = make_context();
		TlsSetValue(index, context);
	}
	return context;
}

void leave_thread()
{
	ThreadContext *context = known_context();
	if (!context)
		return;
	while (detach()) {}
	TlsSetValue(thread_slot, nullptr);
	Guard guard(free_lock);
	context->next_free = free_contexts;
	free_contexts = context;
}

unsigned int ThreadContext::GetId() const
{
	return id;
}

unsigned int ThreadContext::GetVirtualProcessorId() const
{
	return processor;
}

unsigned int ThreadContext::GetScheduleGroupId() const
{
	return schedulers ? group : UINT_MAX;
}

bool ThreadContext::IsSynchronouslyBlocked() const
{
	return blocked == 1;
}

// The count is one while the thread waits and minus one when it was let go before it began to.
void ThreadContext::Unblock()
{
	if (this == known_context())
		throw Concurrency::context_self_unblock();
	const LONG now = InterlockedDecrement(&blocked);
	if (now == 0) {
		SetEvent(gate);
	} else if (now < -1) {
		InterlockedIncrement(&blocked);
		throw Concurrency::context_unblock_unbalanced();
	}
}

void ThreadContext::block()
{
	if (InterlockedIncrement(&blocked) != 1)
		return;
	WaitScope scope(*this);
	while (blocked == 1)
		WaitForSingleObject(gate, INFINITE);
}

bool ThreadContext::wait(Waiter &waiter, DWORD milliseconds)
{
	if (waiter.ready)
		return true;
	WaitScope scope(*this);
	const ULONGLONG start = GetTickCount64();
	while (!waiter.ready) {
		DWORD left = INFINITE;
		if (milliseconds != INFINITE) {
			const ULONGLONG gone = GetTickCount64() - start;
			if (gone >= milliseconds)
				return false;
			left = static_cast<DWORD>(milliseconds - gone);
		}
		WaitForSingleObject(gate, left);
	}
	return true;
}

// The waiter is on the stack of a thread that goes on as soon as it is ready, so its context is read before.
void ThreadContext::tell(Waiter &waiter)
{
	const HANDLE gate = waiter.context->gate;
	InterlockedExchange(&waiter.ready, 1);
	SetEvent(gate);
}

unsigned int processor_count()
{
	SYSTEM_INFO system;
	GetSystemInfo(&system);
	DWORD_PTR mask = allowed_processors & system.dwActiveProcessorMask;
	if (!mask)
		return system.dwNumberOfProcessors;
	unsigned int count = 0;
	for (; mask; mask &= mask - 1)
		++count;
	return count;
}

Engine *current_engine()
{
	ThreadContext *context = current_context();
	if (!context->schedulers) {
		Engine *engine = default_scheduler();
		context->schedulers = new SchedulerLink{engine, nullptr};
		engine->Reference();
	}
	return context->schedulers->engine;
}

bool detach()
{
	ThreadContext *context = known_context();
	if (!context || !context->schedulers)
		return false;
	SchedulerLink *link = context->schedulers;
	context->schedulers = link->next;
	Engine *engine = link->engine;
	delete link;
	engine->Release();
	return true;
}

Engine::Engine(const Concurrency::SchedulerPolicy &policy) : policy_(policy), id_(static_cast<unsigned int>(InterlockedIncrement(&last_scheduler)))
{
	const unsigned int present = processor_count();
	const unsigned int most = policy_.GetPolicyValue(Concurrency::MaxConcurrency);
	const unsigned int least = policy_.GetPolicyValue(Concurrency::MinConcurrency);
	const unsigned int factor = policy_.GetPolicyValue(Concurrency::TargetOversubscriptionFactor);
	const unsigned long long wanted = static_cast<unsigned long long>(present) * factor;
	processors_ = wanted > most ? most : static_cast<unsigned int>(wanted);
	if (least != Concurrency::MaxExecutionResources && processors_ < least)
		processors_ = least;
	allowed_ = static_cast<int>(processors_);
}

Engine::~Engine()
{
	for (unsigned int event = 0; event < event_count_; ++event) {
		SetEvent(events_[event]);
		CloseHandle(events_[event]);
	}
	HeapFree(GetProcessHeap(), 0, events_);
}

unsigned int Engine::Id() const
{
	return id_;
}

unsigned int Engine::GetNumberOfVirtualProcessors() const
{
	return processors_;
}

Concurrency::SchedulerPolicy Engine::GetPolicy() const
{
	return policy_;
}

unsigned int Engine::Reference()
{
	return static_cast<unsigned int>(InterlockedIncrement(&references_));
}

unsigned int Engine::Release()
{
	const LONG left = InterlockedDecrement(&references_);
	if (!left)
		close_when_done();
	return static_cast<unsigned int>(left);
}

// The threads finish what is queued, and the last one takes the scheduler with it.
void Engine::close_when_done()
{
	bool alone;
	{
		Guard guard(lock_);
		closing_ = true;
		alone = !threads_;
	}
	if (alone)
		delete this;
	else
		WakeAllConditionVariable(&more_);
}

void Engine::RegisterShutdownEvent(HANDLE event)
{
	HANDLE own;
	if (!event || event == INVALID_HANDLE_VALUE)
		throw std::invalid_argument("eventObject");
	if (!DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS))
		throw Concurrency::scheduler_resource_allocation_error(HRESULT_FROM_WIN32(GetLastError()));
	Guard guard(lock_);
	const SIZE_T size = (event_count_ + 1) * sizeof(*events_);
	void *grown = events_ ? HeapReAlloc(GetProcessHeap(), 0, events_, size) : HeapAlloc(GetProcessHeap(), 0, size);
	if (!grown) {
		CloseHandle(own);
		throw std::bad_alloc();
	}
	events_ = static_cast<HANDLE *>(grown);
	events_[event_count_++] = own;
}

void Engine::Attach()
{
	ThreadContext *context = current_context();
	if (context->worker_of || (context->schedulers && context->schedulers->engine == this))
		throw Concurrency::improper_scheduler_attach();
	context->schedulers = new SchedulerLink{this, context->schedulers};
	Reference();
}

Concurrency::ScheduleGroup *Engine::CreateScheduleGroup()
{
	return new Group(this);
}

Concurrency::ScheduleGroup *Engine::CreateScheduleGroup(Concurrency::location &)
{
	return new Group(this);
}

void Engine::ScheduleTask(Concurrency::TaskProc function, void *data)
{
	submit(function, data, nullptr, 0);
}

void Engine::ScheduleTask(Concurrency::TaskProc function, void *data, Concurrency::location &)
{
	submit(function, data, nullptr, 0);
}

bool Engine::IsAvailableLocation(const Concurrency::location &) const
{
	return true;
}

void Engine::submit(void(__cdecl *function)(void *), void *data, Collection *collection, unsigned int group)
{
	Job *job = new Job{nullptr, nullptr, function, data, collection, group};
	Guard guard(lock_);
	job->previous = last_;
	(last_ ? last_->next : first_) = job;
	last_ = job;
	start_or_wake();
}

void Engine::unlink(Job *job)
{
	(job->previous ? job->previous->next : first_) = job->next;
	(job->next ? job->next->previous : last_) = job->previous;
}

Job *Engine::take(const Collection *collection)
{
	Guard guard(lock_);
	for (Job *job = last_; job; job = job->previous)
		if (job->collection == collection) {
			unlink(job);
			return job;
		}
	return nullptr;
}

// The lock is held. A thread that cannot be made is no error as long as another is there to do the work.
void Engine::start_or_wake()
{
	if (!first_ || running_ >= allowed_)
		return;
	if (idle_) {
		WakeConditionVariable(&more_);
		return;
	}
	const SIZE_T stack = static_cast<SIZE_T>(policy_.GetPolicyValue(Concurrency::ContextStackSize)) * 1024;
	++running_;
	++threads_;
	const HANDLE thread = CreateThread(nullptr, stack, run, this, stack ? STACK_SIZE_PARAM_IS_A_RESERVATION : 0, nullptr);
	if (!thread) {
		--running_;
		if (!--threads_)
			throw Concurrency::scheduler_worker_creation_error(HRESULT_FROM_WIN32(GetLastError()));
		return;
	}
	const int priority = static_cast<int>(policy_.GetPolicyValue(Concurrency::ContextPriority));
	if (priority != THREAD_PRIORITY_NORMAL && priority != static_cast<int>(Concurrency::INHERIT_THREAD_PRIORITY))
		SetThreadPriority(thread, priority);
	CloseHandle(thread);
}

void Engine::begin_wait()
{
	Guard guard(lock_);
	--running_;
	try {
		start_or_wake();
	} catch (...) {
	}
}

void Engine::end_wait()
{
	Guard guard(lock_);
	++running_;
}

void Engine::oversubscribe(int change)
{
	Guard guard(lock_);
	allowed_ += change;
	start_or_wake();
}

DWORD WINAPI Engine::run(void *data)
{
	Engine *engine = static_cast<Engine *>(data);
	HMODULE library;
	// The library must stay while one of its threads runs.
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<const wchar_t *>(&Engine::run), &library);
	ThreadContext *context = current_context();
	context->worker_of = engine;
	context->schedulers = new SchedulerLink{engine, nullptr};
	engine->work(*context);
	context->worker_of = nullptr;
	delete context->schedulers;
	context->schedulers = nullptr;
	bool last;
	{
		Guard guard(engine->lock_);
		--engine->threads_;
		last = engine->closing_ && !engine->threads_;
	}
	if (last)
		delete engine;
	leave_thread();
	FreeLibraryAndExitThread(library, 0);
}

// Counts itself as running from the moment it was made.
void Engine::work(ThreadContext &context)
{
	AcquireSRWLockExclusive(&lock_);
	for (;;) {
		while (first_ && running_ <= allowed_) {
			Job *job = first_;
			unlink(job);
			context.processor = static_cast<unsigned int>(running_ - 1);
			// One that was told of several jobs wakes the next thread itself: this one's job may wait for theirs.
			try {
				start_or_wake();
			} catch (...) {
			}
			ReleaseSRWLockExclusive(&lock_);
			context.group = job->group;
			if (job->collection)
				run_chore_job(*job);
			else
				job->function(job->data);
			delete job;
			context.group = 0;
			AcquireSRWLockExclusive(&lock_);
		}
		--running_;
		if (closing_ && !first_)
			break;
		++idle_;
		const bool woken = SleepConditionVariableSRW(&more_, &lock_, idle_milliseconds, 0);
		--idle_;
		if (!woken && !first_)
			break;
		++running_;
	}
	ReleaseSRWLockExclusive(&lock_);
}

}

namespace Concurrency {

using raven::current_context;
using raven::current_engine;
using raven::known_context;

namespace {

// Without a policy of its own every scheduler begins with these.
constexpr unsigned int default_values[MaxPolicyElementKey] = {ThreadScheduler, MaxExecutionResources, 1, 1, 8, 0, THREAD_PRIORITY_NORMAL,
	EnhanceScheduleGroupLocality, ProgressFeedbackEnabled, InitializeWinRTAsMTA};

void check_value(PolicyElementKey key, unsigned int value)
{
	const int priority = static_cast<int>(value);
	switch (key) {
	case SchedulerKind:
		if (value != ThreadScheduler)
			throw invalid_scheduler_policy_value("SchedulerKind");
		break;
	case TargetOversubscriptionFactor:
		if (static_cast<int>(value) <= 0)
			throw invalid_scheduler_policy_value("TargetOversubscriptionFactor");
		break;
	case LocalContextCacheSize:
		if (static_cast<int>(value) < 0)
			throw invalid_scheduler_policy_value("LocalContextCacheSize");
		break;
	case ContextStackSize:
		if (static_cast<int>(value) < 0)
			throw invalid_scheduler_policy_value("ContextStackSize");
		break;
	case ContextPriority:
		if ((priority < -7 || priority > 6) && priority != THREAD_PRIORITY_IDLE && priority != THREAD_PRIORITY_TIME_CRITICAL &&
			value != INHERIT_THREAD_PRIORITY)
			throw invalid_scheduler_policy_value("ContextPriority");
		break;
	case SchedulingProtocol:
		if (value > 1)
			throw invalid_scheduler_policy_value("SchedulingProtocol");
		break;
	case DynamicProgressFeedback:
		if (value > 1)
			throw invalid_scheduler_policy_value("DynamicProgressFeedback");
		break;
	case WinRTInitialization:
		if (value > 1)
			throw invalid_scheduler_policy_value("WinRTInitialization");
		break;
	default:
		break;
	}
}

unsigned int *values_of(void *bag)
{
	return static_cast<unsigned int *>(bag);
}

}

void SchedulerPolicy::_Initialize(size_t count, va_list *arguments)
{
	_M_pPolicyBag = new _PolicyBag;
	unsigned int *values = values_of(_M_pPolicyBag);
	memcpy(values, default_values, sizeof(default_values));
	unsigned int least = values[MinConcurrency];
	unsigned int most = values[MaxConcurrency];
	try {
		for (size_t pair = 0; pair < count; ++pair) {
			const PolicyElementKey key = va_arg(*arguments, PolicyElementKey);
			const unsigned int value = va_arg(*arguments, unsigned int);
			if (key == MinConcurrency)
				least = value;
			else if (key == MaxConcurrency)
				most = value;
			else
				SetPolicyValue(key, value);
		}
		SetConcurrencyLimits(least, most);
	} catch (...) {
		delete _M_pPolicyBag;
		throw;
	}
}

SchedulerPolicy::SchedulerPolicy()
{
	_Initialize(0, nullptr);
}

SchedulerPolicy::SchedulerPolicy(size_t count, ...)
{
	va_list arguments;
	va_start(arguments, count);
	_Initialize(count, &arguments);
	va_end(arguments);
}

SchedulerPolicy::SchedulerPolicy(const SchedulerPolicy &other)
{
	_Initialize(0, nullptr);
	*this = other;
}

SchedulerPolicy &SchedulerPolicy::operator=(const SchedulerPolicy &other)
{
	memcpy(_M_pPolicyBag, other._M_pPolicyBag, sizeof(default_values));
	return *this;
}

SchedulerPolicy::~SchedulerPolicy()
{
	delete _M_pPolicyBag;
}

unsigned int SchedulerPolicy::GetPolicyValue(PolicyElementKey key) const
{
	if (static_cast<unsigned int>(key) >= MaxPolicyElementKey)
		throw invalid_scheduler_policy_key("MaxPolicyElementKey");
	const unsigned int value = values_of(_M_pPolicyBag)[key];
	return value == MaxExecutionResources && (key == MinConcurrency || key == MaxConcurrency) ? raven::processor_count() : value;
}

unsigned int SchedulerPolicy::SetPolicyValue(PolicyElementKey key, unsigned int value)
{
	if (key == MinConcurrency)
		throw invalid_scheduler_policy_key("MinConcurrency");
	if (key == MaxConcurrency)
		throw invalid_scheduler_policy_key("MaxConcurrency");
	if (static_cast<unsigned int>(key) >= MaxPolicyElementKey)
		throw invalid_scheduler_policy_key("MaxPolicyElementKey");
	check_value(key, value);
	unsigned int &kept = values_of(_M_pPolicyBag)[key];
	const unsigned int before = kept;
	kept = value;
	return before;
}

void SchedulerPolicy::SetConcurrencyLimits(unsigned int least, unsigned int most)
{
	if (least > most && least != MaxExecutionResources)
		throw invalid_scheduler_policy_thread_specification();
	if (!most)
		throw invalid_scheduler_policy_value("MaxConcurrency");
	unsigned int *values = values_of(_M_pPolicyBag);
	values[MinConcurrency] = least;
	values[MaxConcurrency] = most;
}

Scheduler *Scheduler::Create(const SchedulerPolicy &policy)
{
	return new raven::Engine(policy);
}

void Scheduler::SetDefaultSchedulerPolicy(const SchedulerPolicy &policy)
{
	raven::Guard guard(raven::default_lock);
	if (raven::default_engine)
		throw default_scheduler_exists();
	SchedulerPolicy *own = new SchedulerPolicy(policy);
	delete raven::default_policy;
	raven::default_policy = own;
}

void Scheduler::ResetDefaultSchedulerPolicy()
{
	raven::Guard guard(raven::default_lock);
	delete raven::default_policy;
	raven::default_policy = nullptr;
}

unsigned int CurrentScheduler::Id()
{
	const raven::ThreadContext *context = known_context();
	return context && context->schedulers ? context->schedulers->engine->Id() : UINT_MAX;
}

SchedulerPolicy CurrentScheduler::GetPolicy()
{
	return current_engine()->GetPolicy();
}

Scheduler *CurrentScheduler::Get()
{
	return current_engine();
}

unsigned int CurrentScheduler::GetNumberOfVirtualProcessors()
{
	const raven::ThreadContext *context = known_context();
	return context && context->schedulers ? context->schedulers->engine->GetNumberOfVirtualProcessors() : UINT_MAX;
}

void CurrentScheduler::Create(const SchedulerPolicy &policy)
{
	Scheduler *scheduler = Scheduler::Create(policy);
	try {
		scheduler->Attach();
	} catch (...) {
		scheduler->Release();
		throw;
	}
	scheduler->Release();
}

void CurrentScheduler::Detach()
{
	const raven::ThreadContext *context = known_context();
	if (!context || !context->schedulers)
		throw scheduler_not_attached();
	if (context->worker_of || context->schedulers->engine == raven::default_engine)
		throw improper_scheduler_detach();
	raven::detach();
}

void CurrentScheduler::RegisterShutdownEvent(HANDLE event)
{
	const raven::ThreadContext *context = known_context();
	if (!context || !context->schedulers)
		throw scheduler_not_attached();
	context->schedulers->engine->RegisterShutdownEvent(event);
}

ScheduleGroup *CurrentScheduler::CreateScheduleGroup()
{
	return current_engine()->CreateScheduleGroup();
}

ScheduleGroup *CurrentScheduler::CreateScheduleGroup(location &placement)
{
	return current_engine()->CreateScheduleGroup(placement);
}

void CurrentScheduler::ScheduleTask(TaskProc function, void *data)
{
	current_engine()->ScheduleTask(function, data);
}

void CurrentScheduler::ScheduleTask(TaskProc function, void *data, location &placement)
{
	current_engine()->ScheduleTask(function, data, placement);
}

bool CurrentScheduler::IsAvailableLocation(const location &placement)
{
	const raven::ThreadContext *context = known_context();
	return context && context->schedulers && context->schedulers->engine->IsAvailableLocation(placement);
}

Context *Context::CurrentContext()
{
	current_engine();
	return current_context();
}

unsigned int Context::Id()
{
	const raven::ThreadContext *context = known_context();
	return context ? context->GetId() : UINT_MAX;
}

unsigned int Context::VirtualProcessorId()
{
	const raven::ThreadContext *context = known_context();
	return context ? context->GetVirtualProcessorId() : UINT_MAX;
}

unsigned int Context::ScheduleGroupId()
{
	const raven::ThreadContext *context = known_context();
	return context ? context->GetScheduleGroupId() : UINT_MAX;
}

void Context::Block()
{
	current_context()->block();
}

void Context::Yield()
{
	SwitchToThread();
}

void Context::_SpinYield()
{
	SwitchToThread();
}

void Context::Oversubscribe(bool begin)
{
	raven::ThreadContext *context = known_context();
	if (context && context->worker_of)
		context->worker_of->oversubscribe(begin ? 1 : -1);
}

namespace details {

_Context _Context::_CurrentContext()
{
	return _Context(Context::CurrentContext());
}

void _Context::_Yield()
{
	Context::Yield();
}

void _Context::_Oversubscribe(bool begin)
{
	Context::Oversubscribe(begin);
}

bool _Context::_IsSynchronouslyBlocked() const
{
	return _M_pContext->IsSynchronouslyBlocked();
}

unsigned int _Scheduler::_Reference()
{
	return _M_pScheduler->Reference();
}

unsigned int _Scheduler::_Release()
{
	return _M_pScheduler->Release();
}

_Scheduler _CurrentScheduler::_Get()
{
	return _Scheduler(CurrentScheduler::Get());
}

unsigned int _CurrentScheduler::_GetNumberOfVirtualProcessors()
{
	return current_engine()->GetNumberOfVirtualProcessors();
}

unsigned int _CurrentScheduler::_Id()
{
	return current_engine()->Id();
}

void _CurrentScheduler::_ScheduleTask(TaskProc function, void *data)
{
	current_engine()->ScheduleTask(function, data);
}

size_t &_StackGuard::_GetCurrentInlineDepth()
{
	return current_context()->inline_depth;
}

unsigned int _GetConcurrency()
{
	return raven::processor_count();
}

}

void set_task_execution_resources(DWORD_PTR mask)
{
	DWORD_PTR process;
	DWORD_PTR system;
	GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
	if (!(mask & process))
		throw std::invalid_argument("dwProcessAffinityMask");
	raven::Guard guard(raven::default_lock);
	if (raven::default_engine)
		throw invalid_operation();
	raven::allowed_processors = mask & process;
}

void set_task_execution_resources(unsigned short count, PGROUP_AFFINITY groups)
{
	if (!count || !groups)
		throw std::invalid_argument("count");
	for (unsigned short group = 0; group < count; ++group)
		if (!groups[group].Group) {
			set_task_execution_resources(static_cast<DWORD_PTR>(groups[group].Mask));
			return;
		}
	throw invalid_operation();
}

unsigned int GetProcessorCount()
{
	return raven::processor_count();
}

unsigned int GetProcessorNodeCount()
{
	return 1;
}

}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, void *)
{
	if (reason == DLL_THREAD_DETACH)
		raven::leave_thread();
	return TRUE;
}

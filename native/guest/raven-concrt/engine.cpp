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

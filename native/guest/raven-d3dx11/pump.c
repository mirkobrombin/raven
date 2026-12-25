/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The thread pump: threads that load and threads that process, while objects of the device are made on the thread that asks for them. */
#include "helper.h"

/* Threads of each kind when the program leaves the number to the library. */
enum { LOADERS = 2, MOST_THREADS = 64 };

enum stage { LOADING, PROCESSING, WAITING, STAGES };

typedef struct item {
	struct item *next;
	data_loader *loader;
	data_processor *processor;
	HRESULT *result;
	void **object;
} item;

typedef struct {
	item *first, **last;
	UINT count;                /* with the ones a thread is at */
} queue;

typedef struct {
	thread_pump iface;
	LONG references;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE changed;
	queue queues[STAGES];
	HRESULT failure;
	BOOL ends;
	HANDLE threads[2 * MOST_THREADS];
	UINT thread_count;
} pump_object;

static void enqueue(queue *into, item *work)
{
	work->next = NULL;
	*into->last = work;
	into->last = &work->next;
	++into->count;
}

static item *dequeue(queue *from)
{
	item *const work = from->first;
	if (work && !(from->first = work->next))
		from->last = &from->first;
	return work;
}

static HRESULT finish(item *work, HRESULT result)
{
	if (work->result)
		*work->result = result;
	CALL(work->loader, Destroy);
	CALL(work->processor, Destroy);
	return result;
}

static HRESULT process(item *work)
{
	void *data = NULL;
	SIZE_T size = 0;
	const HRESULT result = CALL(work->loader, Decompress, &data, &size);
	return SUCCEEDED(result) ? CALL(work->processor, Process, data, size) : result;
}

static void serve(pump_object *self, enum stage stage)
{
	EnterCriticalSection(&self->lock);
	while (!self->ends) {
		item *const work = dequeue(&self->queues[stage]);
		if (!work) {
			SleepConditionVariableCS(&self->changed, &self->lock, INFINITE);
			continue;
		}
		LeaveCriticalSection(&self->lock);
		const HRESULT result = stage == LOADING ? CALL(work->loader, Load) : process(work);
		if (FAILED(result))
			finish(work, result);
		EnterCriticalSection(&self->lock);
		if (FAILED(result)) {
			self->failure = result;
			FREE(work);
		} else {
			enqueue(&self->queues[stage + 1], work);
		}
		--self->queues[stage].count;
		WakeAllConditionVariable(&self->changed);
	}
	LeaveCriticalSection(&self->lock);
}

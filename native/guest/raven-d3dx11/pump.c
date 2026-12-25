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

static DWORD WINAPI load_thread(void *self)
{
	serve(self, LOADING);
	return 0;
}

static DWORD WINAPI process_thread(void *self)
{
	const HRESULT result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	serve(self, PROCESSING);
	if (SUCCEEDED(result))
		CoUninitialize();
	return 0;
}

static UINT items_left(const pump_object *self)
{
	return self->queues[LOADING].count + self->queues[PROCESSING].count + self->queues[WAITING].count;
}

/* Makes the object of the item that waits longest. The lock is held before and after. */
static BOOL make_one(pump_object *self)
{
	item *const work = dequeue(&self->queues[WAITING]);
	if (!work)
		return FALSE;
	LeaveCriticalSection(&self->lock);
	const HRESULT result = finish(work, CALL(work->processor, CreateDeviceObject, work->object));
	FREE(work);
	EnterCriticalSection(&self->lock);
	if (FAILED(result))
		self->failure = result;
	--self->queues[WAITING].count;
	WakeAllConditionVariable(&self->changed);
	return TRUE;
}

static HRESULT WINAPI pump_query(thread_pump *iface, REFIID iid, void **out)
{
	static const GUID own = {0xc93fecfa, 0x6967, 0x478a, {0xab, 0xbc, 0x40, 0x2d, 0x90, 0x62, 0x1f, 0xcb}};
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &own) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	CALL(iface, AddRef);
	return S_OK;
}

static ULONG WINAPI pump_add(thread_pump *iface)
{
	return InterlockedIncrement(&((pump_object *)iface)->references);
}

static HRESULT WINAPI pump_purge(thread_pump *iface)
{
	pump_object *const self = (pump_object *)iface;
	EnterCriticalSection(&self->lock);
	for (int stage = 0; stage < STAGES; ++stage)
		for (item *work; (work = dequeue(&self->queues[stage])); --self->queues[stage].count) {
			finish(work, E_ABORT);
			FREE(work);
		}
	WakeAllConditionVariable(&self->changed);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static ULONG WINAPI pump_release(thread_pump *iface)
{
	pump_object *const self = (pump_object *)iface;
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	EnterCriticalSection(&self->lock);
	self->ends = TRUE;
	WakeAllConditionVariable(&self->changed);
	LeaveCriticalSection(&self->lock);
	for (UINT index = 0; index < self->thread_count; ++index) {
		WaitForSingleObject(self->threads[index], INFINITE);
		CloseHandle(self->threads[index]);
	}
	pump_purge(iface);
	DeleteCriticalSection(&self->lock);
	FREE(self);
	return 0;
}

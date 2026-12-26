/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the work queues, and the whole platform, as tasks of the multimedia scheduler. */
#include "mfplat.h"
#include <avrt.h>

typedef struct {
	const WCHAR *class;
	DWORD task, error;
} asked_task;

/* The calling thread may be in a task already, and stays out of this one. */
static DWORD WINAPI ask(void *parameter)
{
	asked_task *const asked = parameter;
	const HANDLE joined = AvSetMmThreadCharacteristicsW(asked->class, &asked->task);
	asked->error = joined ? ERROR_SUCCESS : GetLastError();
	if (joined)
		AvRevertMmThreadCharacteristics(joined);
	return 0;
}

/* The instance of a task that threads of the class join: the one named, or a new one. */
HRESULT task_of_class(const WCHAR *class, DWORD *task)
{
	asked_task asked = {class ? class : L"", *task, ERROR_NOT_ENOUGH_MEMORY};
	const HANDLE thread = CreateThread(NULL, 0, ask, &asked, 0, NULL);
	if (thread) {
		WaitForSingleObject(thread, INFINITE);
		CloseHandle(thread);
	}
	*task = asked.task;
	return HRESULT_FROM_WIN32(asked.error);
}

/* Tells the callback how it went, with the task among what the result holds for an operation. */
static HRESULT tell(IMFAsyncCallback *callback, IUnknown *state, HRESULT status, DWORD task)
{
	IMFAsyncResult *result;
	HRESULT error;
	if (!callback)
		return S_OK;
	if (FAILED(error = MFCreateAsyncResult(NULL, callback, state, &result)))
		return error;
	IMFAsyncResult_SetStatus(result, status);
	((MFASYNCRESULT *)result)->dwBytesTransferred = task;
	error = MFInvokeCallback(result);
	IMFAsyncResult_Release(result);
	return error;
}

__declspec(dllexport) HRESULT WINAPI MFBeginRegisterWorkQueueWithMMCSSEx(DWORD queue, LPCWSTR class, DWORD task, LONG priority, IMFAsyncCallback *callback, IUnknown *state)
{
	HRESULT error = queue_exists(queue);
	if (FAILED(error) || FAILED(error = task_of_class(class, &task)) || FAILED(error = set_queue_class(queue, class, task, priority)))
		return error;
	return tell(callback, state, S_OK, task);
}

__declspec(dllexport) HRESULT WINAPI MFBeginRegisterWorkQueueWithMMCSS(DWORD queue, LPCWSTR class, DWORD task, IMFAsyncCallback *callback, IUnknown *state)
{
	return MFBeginRegisterWorkQueueWithMMCSSEx(queue, class, task, 0, callback, state);
}

__declspec(dllexport) HRESULT WINAPI MFEndRegisterWorkQueueWithMMCSS(IMFAsyncResult *result, DWORD *task)
{
	if (!result || !task)
		return E_POINTER;
	*task = ((MFASYNCRESULT *)result)->dwBytesTransferred;
	return IMFAsyncResult_GetStatus(result);
}

/* A queue that is in no task is told so in both ways. */
__declspec(dllexport) HRESULT WINAPI MFBeginUnregisterWorkQueueWithMMCSS(DWORD queue, IMFAsyncCallback *callback, IUnknown *state)
{
	const HRESULT status = set_queue_class(queue, NULL, 0, 0);
	if (status == S_OK || status == MF_E_NOT_INITIALIZED)
		tell(callback, state, status, 0);
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFEndUnregisterWorkQueueWithMMCSS(IMFAsyncResult *result) { return result ? IMFAsyncResult_GetStatus(result) : E_POINTER; }

/* The platform ----------------------------------------------------------------------------------------------- */

/* What the queues without a class of their own are in. The first who asks says it, for as long as anybody who asked has not left. */
static SRWLOCK platform_lock = SRWLOCK_INIT;
static queue_class platform_class;
static DWORD platform_users;

queue_class class_of_platform(void)
{
	AcquireSRWLockShared(&platform_lock);
	const queue_class class = platform_class;
	ReleaseSRWLockShared(&platform_lock);
	return class;
}

__declspec(dllexport) HRESULT WINAPI MFRegisterPlatformWithMMCSS(PCWSTR class, DWORD *task, LONG priority)
{
	HRESULT error = S_FALSE;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	if (!class || !task)
		return E_POINTER;
	AcquireSRWLockExclusive(&platform_lock);
	if (!platform_users && SUCCEEDED(error = task_of_class(class, task))) {
		lstrcpynW(platform_class.name, class, ARRAYSIZE(platform_class.name));
		platform_class.task = *task;
		platform_class.priority = priority;
	}
	if (SUCCEEDED(error)) {
		*task = platform_class.task;
		++platform_users;
	}
	ReleaseSRWLockExclusive(&platform_lock);
	return error;
}

__declspec(dllexport) HRESULT WINAPI MFUnregisterPlatformFromMMCSS(void)
{
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&platform_lock);
	if (platform_users && !--platform_users)
		ZeroMemory(&platform_class, sizeof platform_class);
	ReleaseSRWLockExclusive(&platform_lock);
	return S_OK;
}

/* What a queue is in ----------------------------------------------------------------------------------------- */

__declspec(dllexport) HRESULT WINAPI MFGetWorkQueueMMCSSClass(DWORD queue, LPWSTR name, DWORD *length)
{
	queue_class class;
	const HRESULT error = get_queue_class(queue, &class);
	if (FAILED(error))
		return error;
	if (!length)
		return E_POINTER;
	const DWORD needed = lstrlenW(class.name) + 1;
	if (!name || *length < needed) {
		*length = needed;
		return MF_E_BUFFERTOOSMALL;
	}
	lstrcpynW(name, class.name, needed);
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFGetWorkQueueMMCSSTaskId(DWORD queue, DWORD *task)
{
	queue_class class;
	const HRESULT error = get_queue_class(queue, &class);
	if (FAILED(error))
		return error;
	if (!task)
		return E_POINTER;
	if (!class.task)
		return E_FAIL;
	*task = class.task;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFGetWorkQueueMMCSSPriority(DWORD queue, LONG *priority)
{
	queue_class class;
	const HRESULT error = get_queue_class(queue, &class);
	if (FAILED(error))
		return error;
	if (!priority)
		return E_POINTER;
	*priority = class.priority;
	return S_OK;
}

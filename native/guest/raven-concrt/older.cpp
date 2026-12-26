// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Names the runtime had while it was part of msvcr100.dll, msvcr110.dll and msvcr120.dll and that later headers keep to themselves. Those
// libraries pass them on to this one. The newer headers would say how they are linked, so none is included here.

#include <Windows.h>
#include <stdarg.h>
#include <stdio.h>

#include <exception>

#define OLDER __declspec(dllexport)
#define OLDER_EXCEPTION(name) \
	class name : public std::exception { \
	public: \
		OLDER name(const char *text) noexcept : exception(text) {} \
		OLDER name() noexcept : exception() {} \
	};

namespace Concurrency {

OLDER_EXCEPTION(invalid_operation)
OLDER_EXCEPTION(task_canceled)

namespace details {

OLDER_EXCEPTION(_Interruption_exception)
// The first version had it here.
OLDER_EXCEPTION(task_canceled)

namespace {

void(__cdecl *volatile unobserved)();

}

// What becomes of an exception of a task nobody asked for.
OLDER void __cdecl _SetUnobservedExceptionHandler(void(__cdecl *handler)())
{
	unobserved = handler;
}

OLDER void __cdecl _ReportUnobservedException()
{
	if (const auto handler = unobserved)
		handler();
	std::terminate();
}

OLDER void __cdecl _ConcRT_Assert(const char *, const char *, int)
{
	DebugBreak();
}

OLDER void __cdecl _ConcRT_DumpMessage(const wchar_t *format, ...)
{
	wchar_t text[1024];
	va_list arguments;
	va_start(arguments, format);
	_vsnwprintf_s(text, _TRUNCATE, format, arguments);
	va_end(arguments);
	OutputDebugStringW(text);
}

namespace platform {

OLDER long __cdecl GetCurrentThreadId()
{
	return static_cast<long>(::GetCurrentThreadId());
}

OLDER size_t __cdecl CaptureCallstack(void **frames, size_t skipped, size_t count)
{
	return RtlCaptureStackBackTrace(static_cast<DWORD>(skipped + 1), static_cast<DWORD>(count), frames, nullptr);
}

}

}

}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Cancellation tokens, which were functions of msvcr110.dll and are in the headers since. The lists of exported names give these their names.

#include "engine.h"

#include <ppl.h>

using State = Concurrency::details::_CancellationTokenState;
using Registration = Concurrency::details::_CancellationTokenRegistration;

// A member function takes its object where a __fastcall function has its first argument; on x86 the second register is unused.
#ifdef _WIN64
#define MEMBER(...) (__VA_ARGS__)
#else
#define MEMBER_ARGUMENTS(object, ...) (object, void *, __VA_ARGS__)
#define MEMBER(...) MEMBER_ARGUMENTS(__VA_ARGS__)
#endif

extern "C" {

State *__cdecl raven_token_create()
{
	return State::_NewTokenState();
}

void __fastcall raven_token_cancel(State *state)
{
	state->_Cancel();
}

Registration *__fastcall raven_token_watch MEMBER(State *state, void(__cdecl *action)(void *), void *data, int scheduling)
{
	return state->_RegisterCallback(action, data, scheduling);
}

void __fastcall raven_token_add MEMBER(State *state, Registration *registration)
{
	state->_RegisterCallback(registration);
}

void __fastcall raven_token_remove MEMBER(State *state, Registration *registration)
{
	state->_DeregisterCallback(registration);
}

}

// link.exe cuts a name with another name in a list at its first @, so the lists hold the names alone and these say what they stand for.
#define STANDS_FOR(name, function) __pragma(comment(linker, "/alternatename:" name "=" function))
#ifdef _WIN64
STANDS_FOR("??1_Timer@details@Concurrency@@IEAA@XZ", "??1_Timer@details@Concurrency@@MEAA@XZ")
STANDS_FOR("?_NewTokenState@_CancellationTokenState@details@Concurrency@@SAPEAV123@XZ", "raven_token_create")
STANDS_FOR("?_Cancel@_CancellationTokenState@details@Concurrency@@QEAAXXZ", "raven_token_cancel")
STANDS_FOR("?_RegisterCallback@_CancellationTokenState@details@Concurrency@@QEAAPEAV_CancellationTokenRegistration@23@P6AXPEAX@Z0H@Z", "raven_token_watch")
STANDS_FOR("?_RegisterCallback@_CancellationTokenState@details@Concurrency@@QEAAXPEAV_CancellationTokenRegistration@23@@Z", "raven_token_add")
STANDS_FOR("?_DeregisterCallback@_CancellationTokenState@details@Concurrency@@QEAAXPEAV_CancellationTokenRegistration@23@@Z", "raven_token_remove")
#else
STANDS_FOR("??1_Timer@details@Concurrency@@IAE@XZ", "??1_Timer@details@Concurrency@@MAE@XZ")
STANDS_FOR("?_NewTokenState@_CancellationTokenState@details@Concurrency@@SAPAV123@XZ", "_raven_token_create")
STANDS_FOR("?_Cancel@_CancellationTokenState@details@Concurrency@@QAEXXZ", "@raven_token_cancel@4")
STANDS_FOR("?_RegisterCallback@_CancellationTokenState@details@Concurrency@@QAEPAV_CancellationTokenRegistration@23@P6AXPAX@Z0H@Z", "@raven_token_watch@20")
STANDS_FOR("?_RegisterCallback@_CancellationTokenState@details@Concurrency@@QAEXPAV_CancellationTokenRegistration@23@@Z", "@raven_token_add@12")
STANDS_FOR("?_DeregisterCallback@_CancellationTokenState@details@Concurrency@@QAEXPAV_CancellationTokenRegistration@23@@Z", "@raven_token_remove@12")
#endif

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Microsoft.UI.Windowing.Core: the message loop's first look at a message, which lets content islands take keyboard input meant for
 * their own windows before TranslateMessage. Raven's islands are child windows that receive their messages as any window does, so
 * every message goes on to the usual translation and dispatch. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

__declspec(dllexport) BOOL WINAPI ContentPreTranslateMessage(const MSG *message)
{
	return FALSE;
}

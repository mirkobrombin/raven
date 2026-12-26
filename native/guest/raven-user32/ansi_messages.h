/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_ANSI_MESSAGES_H
#define RAVEN_ANSI_MESSAGES_H

#include <windows.h>

/* Where a converted message goes. Dialog procedures answer through the dialog's words, and a message that is sent may meet a narrow procedure
 * at the other end, which then takes it as it was. */
struct ansi_way {
	LRESULT (*pass)(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy);
	void *procedure;
	BOOL dialog;
	BOOL sent;
	const void *options;
};

struct ansi_passage {
	struct ansi_passage *next;
	HWND window;
	UINT message;
	WPARAM wide;
	LPARAM lengthy;
	WPARAM sent_wide;
	LPARAM sent_lengthy;
	BOOL taken;
};

LRESULT ansi_to_narrow(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy);
LRESULT ansi_to_wide(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy);

void ansi_passage_begin(struct ansi_passage *passage);
BOOL ansi_passage_end(struct ansi_passage *passage);

/* A message's first word when it is a character: from a sender, for a receiver, and from a program that posts it. */
WPARAM ansi_wide_word(UINT message, WPARAM given);
WPARAM ansi_narrow_word(UINT message, WPARAM given);
WPARAM ansi_posted_word(UINT message, WPARAM given);

BOOL ansi_carries_text(UINT message);
BOOL ansi_carries_pointer(UINT message);

#endif

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

// The record behind a FILE of the runtimes up to 2013. Their getc and putc were macros, so its layout never changed.
struct OlderFile {
	char *pointer;
	int count;
	char *base;
	int flags, descriptor, character, buffer_size;
	char *temporary;
};

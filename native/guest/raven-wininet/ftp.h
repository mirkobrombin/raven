/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_WININET_FTP_H
#define RAVEN_WININET_FTP_H

#include "internet.h"

/* The control connection to an FTP server, which one transfer at a time belongs to. */
struct ftp {
	CRITICAL_SECTION lock;
	SOCKET control;
	struct bytes received;
	struct handle *transfer;
};

struct ftp_file {
	SOCKET data;
	BOOL writing, ended, has_size;
	ULONGLONG size;
};

struct listing {
	struct bytes lines;
	/* What the names must match, or null when the server chose them. */
	WCHAR *pattern;
	SYSTEMTIME now;
};

/* ftp.c: errors are those of WinINet; the server's answer is kept for InternetGetLastResponseInfo. */
DWORD ftp_command(struct handle *connection, const char *verb, const WCHAR *argument, DWORD *code, char **answer);
DWORD ftp_open(struct handle *file, const char *verb, const WCHAR *argument, DWORD type, BOOL writing);
DWORD ftp_end(struct handle *file);

/* listing.c */
struct listing *read_listing(struct handle *transfer, const WCHAR *pattern, DWORD *error);

#endif

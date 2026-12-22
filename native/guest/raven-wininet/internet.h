/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the files of wininet.dll share. A handle is a session, a connection or something opened on one, counted while an operation uses it,
 * so that closing it from another thread or from a callback ends what is under way without taking the memory away. */
#ifndef RAVEN_WININET_INTERNET_H
#define RAVEN_WININET_INTERNET_H

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stddef.h>
/* The header declares its functions as imported ones, and here they are defined. */
#undef DECLSPEC_IMPORT
#define DECLSPEC_IMPORT
#include <wininet.h>
#undef DECLSPEC_IMPORT
#define DECLSPEC_IMPORT __declspec(dllimport)
#include "wire.h"

void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);

/* A text that grows. */
struct text {
	WCHAR *data;
	SIZE_T length, room;
};

struct header {
	WCHAR *name, *value;
};

struct headers {
	struct header *list;
	DWORD count, room;
};

/* Bytes that wait: read from the network and not yet by the program, or gathered for a request. */
struct bytes {
	BYTE *data;
	SIZE_T start, length, room;
};

struct ftp;
struct ftp_file;
struct listing;

struct handle {
	LONG references;
	DWORD kind;
	HINTERNET name;
	struct handle *parent;
	volatile LONG closed;
	DWORD flags;
	DWORD_PTR context;
	INTERNET_STATUS_CALLBACK callback;
	BOOL wide_callback;
	DWORD connect_timeout, send_timeout, receive_timeout;
	/* Work of the asynchronous mode, done in the order it was asked for. */
	CRITICAL_SECTION lock;
	struct task *first, *last;
	BOOL working;
	WCHAR *user, *password;
	/* A session. */
	WCHAR *agent, *proxy, *bypass;
	DWORD access;
	void *line;
	/* A connection. */
	WCHAR *host;
	INTERNET_PORT port;
	DWORD service;
	BOOL announced;
	struct ftp *ftp;
	/* An HTTP request. */
	WCHAR *verb, *path;
	DWORD security;
	struct headers sent, answered;
	DWORD status;
	WCHAR *status_text, *version;
	void *volatile wire;
	struct bytes upload;
	BOOL gathering, complete, decode, moved, has_size;
	ULONGLONG position, size;
	/* The file that keeps what is read, or that an answer from the cache comes from. */
	HANDLE file, source;
	WCHAR *file_name;
	/* A file or a listing on an FTP server. */
	struct ftp_file *ftp_file;
	struct listing *listing;
};

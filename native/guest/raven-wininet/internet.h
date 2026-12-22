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

struct task {
	struct task *next;
	struct handle *handle;
	void (*run)(struct task *task);
};

/* memory.c */
void *take(SIZE_T size);
void give_back(void *block);
WCHAR *copy_text(const WCHAR *text);
WCHAR *copy_part(const WCHAR *text, SIZE_T length);
WCHAR *widen(const char *text);
WCHAR *widen_part(const char *text, DWORD length);
char *narrow(const WCHAR *text);
BOOL add_part(struct text *to, const WCHAR *part, SIZE_T length);
BOOL add_text(struct text *to, const WCHAR *part);
BOOL add_number(struct text *to, ULONGLONG value);
BOOL add_bytes(struct bytes *to, const void *data, SIZE_T size);
SIZE_T take_bytes(struct bytes *from, void *out, SIZE_T size);
WCHAR *escape_path(const WCHAR *path);
void clear_bytes(struct bytes *bytes);
BOOL starts_with(const WCHAR *text, const WCHAR *start);
const WCHAR *find_character(const WCHAR *text, WCHAR character);
ULONGLONG read_number(const WCHAR *text);
BOOL give_text(const WCHAR *text, void *buffer, DWORD *size, BOOL wide, BOOL characters);
BOOL fail(DWORD error);

/* handles.c */
extern HINSTANCE this_module;
struct handle *make_handle(DWORD kind, struct handle *parent, DWORD flags, DWORD_PTR context);
struct handle *hold(HINTERNET name, DWORD kind);
void release(struct handle *handle);
void close_handle(struct handle *handle);
void forget_name(struct handle *handle);
struct handle *session_of(struct handle *handle);
void notify(struct handle *handle, DWORD status, void *information, DWORD size);
void notify_text(struct handle *handle, DWORD status, const WCHAR *text);
void complete(struct handle *handle, DWORD_PTR result, DWORD error);
BOOL runs_later(struct handle *handle, DWORD_PTR context);
BOOL run_later(struct handle *handle, struct task *task, void (*run)(struct task *));
void announce(struct handle *handle, struct handle *connection);
void remember_response(DWORD error, const char *text, SIZE_T length);

/* headers.c */
void clear_headers(struct headers *headers);
const WCHAR *find_header(const struct headers *headers, const WCHAR *name, DWORD index);
BOOL put_header(struct headers *headers, const WCHAR *name, const WCHAR *value, DWORD modifiers);
BOOL put_lines(struct headers *headers, const WCHAR *lines, SIZE_T length, DWORD modifiers);

/* http.c */
DWORD perform(struct handle *request, const void *body, DWORD size);
DWORD read_response(struct handle *request, void *buffer, DWORD size, DWORD *got);
BOOL request_url(struct handle *request, struct text *url);
DWORD open_data_file(struct handle *request);
void end_request(struct handle *request);

/* authorize.c */
WCHAR *authorization(struct handle *request, const WCHAR *challenge, const WCHAR *user, const WCHAR *password);

/* proxy.c */
WCHAR *proxy_for(struct handle *request);
BOOL give_proxy(struct handle *session, void *buffer, DWORD *size, BOOL wide);
BOOL take_proxy(struct handle *session, const INTERNET_PROXY_INFO *in, BOOL wide);
BOOL connection_options(void *buffer, BOOL set, BOOL wide);

/* cookies.c */
void keep_cookie(const WCHAR *host, const WCHAR *path, const WCHAR *line, DWORD flags);
WCHAR *cookies_for(const WCHAR *host, const WCHAR *path, BOOL secure, BOOL hidden, const WCHAR *name);

void end_cookie_session(void);

/* url.c */
struct url {
	WCHAR *host, *user, *password, *path;
	INTERNET_PORT port;
	INTERNET_SCHEME scheme;
};
DWORD split_url(const WCHAR *text, struct url *url);
void clear_url(struct url *url);

/* times.c */
BOOL parse_time(const WCHAR *text, FILETIME *time);

/* cachestore.c */
BOOL cache_folder(WCHAR *folder);
BOOL new_cache_file(const WCHAR *url, const WCHAR *extension, WCHAR *file);

/* ftp.c and listing.c */
DWORD ftp_connect(struct handle *connection);
void ftp_abort(struct handle *handle);
void ftp_release(struct handle *handle);
DWORD ftp_read(struct handle *file, void *buffer, DWORD size, DWORD *got);
DWORD ftp_write(struct handle *file, const void *buffer, DWORD size, DWORD *put);
DWORD ftp_available(struct handle *file, DWORD *available);
BOOL ftp_next(struct handle *listing, WIN32_FIND_DATAW *out);

#endif

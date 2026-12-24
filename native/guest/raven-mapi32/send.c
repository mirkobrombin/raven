/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mapi32 component: Simple MAPI without a mail client of Windows. The user's mail program writes the message, with everything the
 * program put into it; nothing is known of what was sent or received. */
#include "mail.h"
#include <shellapi.h>

/* A mailto address that grows; `length` goes on counting when it is full. */
typedef struct {
	WCHAR *text;
	DWORD length, room;
	BOOL question;
} address;

static void put(address *self, WCHAR unit)
{
	if (self->length < self->room)
		self->text[self->length] = unit;
	++self->length;
}

/* Text as an address has it: the bytes of its UTF-8, all but a few letters written as numbers, and its lines ended by both characters. */
static void put_escaped(address *self, const WCHAR *text)
{
	static const char digits[] = "0123456789ABCDEF", plain[] = "-._~@";
	WCHAR last = 0;
	for (; text && *text; last = *text++) {
		const BOOL pair = IS_HIGH_SURROGATE(text[0]) && IS_LOW_SURROGATE(text[1]);
		char bytes[8];
		int count = WideCharToMultiByte(CP_UTF8, 0, text, pair ? 2 : 1, bytes, sizeof bytes, NULL, NULL), index;
		if (*text == '\n' && last != '\r') {
			bytes[0] = '\r';
			bytes[1] = '\n';
			count = 2;
		}
		for (index = 0; index < count; ++index) {
			const BYTE byte = bytes[index];
			const char *kept = plain;
			while (*kept && *kept != (char)byte)
				++kept;
			if ((byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || (byte && *kept)) {
				put(self, byte);
			} else {
				put(self, '%');
				put(self, digits[byte >> 4]);
				put(self, digits[byte & 15]);
			}
		}
		if (pair)
			++text;
	}
}

static void put_field(address *self, const WCHAR *name, const WCHAR *text)
{
	put(self, self->question ? '&' : '?');
	self->question = TRUE;
	while (*name)
		put(self, *name++);
	put(self, '=');
	put_escaped(self, text);
}

/* The address of a recipient, which may begin with its kind, or its name when it has none. */
static const WCHAR *address_of(const MapiRecipDescW *recipient)
{
	const WCHAR *const text = recipient->lpszAddress && *recipient->lpszAddress ? recipient->lpszAddress : recipient->lpszName;
	const BOOL kind = text && lstrlenW(text) > 5 && CompareStringOrdinal(text, 5, L"SMTP:", 5, TRUE) == CSTR_EQUAL;
	return kind ? text + 5 : text;
}

static void put_recipients(address *self, const MapiMessageW *message, ULONG kind, const WCHAR *name)
{
	ULONG index;
	BOOL any = FALSE;
	for (index = 0; index < message->nRecipCount; ++index) {
		const MapiRecipDescW *const recipient = message->lpRecips + index;
		if (recipient->ulRecipClass != kind)
			continue;
		if (any)
			put(self, ',');
		else if (name)
			put_field(self, name, NULL);
		any = TRUE;
		put_escaped(self, address_of(recipient));
	}
}

static void write_address(address *self, const MapiMessageW *message)
{
	static const WCHAR scheme[] = L"mailto:";
	const WCHAR *at;
	for (at = scheme; *at; ++at)
		put(self, *at);
	put_recipients(self, message, MAPI_TO, NULL);
	put_recipients(self, message, MAPI_CC, L"cc");
	put_recipients(self, message, MAPI_BCC, L"bcc");
	if (message->lpszSubject && *message->lpszSubject)
		put_field(self, L"subject", message->lpszSubject);
	if (message->lpszNoteText && *message->lpszNoteText)
		put_field(self, L"body", message->lpszNoteText);
	put(self, 0);
}

static const WCHAR *leaf_of(const WCHAR *path)
{
	const WCHAR *leaf = path;
	for (; *path; ++path)
		if (*path == '\\' || *path == '/' || *path == ':')
			leaf = path + 1;
	return leaf;
}

/* Where the copies of attachments go: below the folder for temporary files, a folder for each message. Those of an earlier day go away. */
static BOOL make_folder(WCHAR *out)
{
	WCHAR root[MAX_PATH], path[MAX_PATH];
	WIN32_FIND_DATAW found;
	ULARGE_INTEGER now, made;
	HANDLE search;
	static LONG serial;
	if (!GetTempPathW(MAX_PATH - 80, root))
		return FALSE;
	lstrcatW(root, L"Mail attachments");
	CreateDirectoryW(root, NULL);
	GetSystemTimeAsFileTime((FILETIME *)&now);
	wsprintfW(path, L"%s\\*", root);
	search = FindFirstFileW(path, &found);
	if (search != INVALID_HANDLE_VALUE) {
		do {
			SHFILEOPSTRUCTW removal = {NULL, FO_DELETE, path, NULL, FOF_NO_UI};
			made.LowPart = found.ftCreationTime.dwLowDateTime;
			made.HighPart = found.ftCreationTime.dwHighDateTime;
			if (found.cFileName[0] == '.' || now.QuadPart - made.QuadPart < 864000000000ull)
				continue;
			path[wsprintfW(path, L"%s\\%s", root, found.cFileName) + 1] = 0;
			SHFileOperationW(&removal);
		} while (FindNextFileW(search, &found));
		FindClose(search);
	}
	wsprintfW(out, L"%s\\%lx-%lx-%lx", root, GetCurrentProcessId(), GetTickCount(), InterlockedIncrement(&serial));
	return CreateDirectoryW(out, NULL);
}

/* The files of a message under the names the program gives them. They are copied, as a program may delete its own as soon as it has its
 * answer, long before the user sends the message. */
static ULONG copy_files(const MapiMessageW *message, WCHAR **out)
{
	WCHAR folder[MAX_PATH], target[MAX_PATH];
	WCHAR *const files = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ((SIZE_T)message->nFileCount * MAX_PATH + 1) * sizeof *files), *at = files;
	ULONG index, result = SUCCESS_SUCCESS;
	if (!files)
		return MAPI_E_INSUFFICIENT_MEMORY;
	if (message->nFileCount && !make_folder(folder))
		result = MAPI_E_ATTACHMENT_WRITE_FAILURE;
	for (index = 0; index < message->nFileCount && !result; ++index) {
		const MapiFileDescW *const file = message->lpFiles + index;
		const WCHAR *const path = file->lpszPathName, *name = file->lpszFileName;
		if (!path || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
			result = MAPI_E_ATTACHMENT_NOT_FOUND;
			break;
		}
		name = leaf_of(name && *name ? name : path);
		if (lstrlenW(folder) + lstrlenW(name) + 12 > MAX_PATH) {
			result = MAPI_E_ATTACHMENT_WRITE_FAILURE;
			break;
		}
		wsprintfW(target, L"%s\\%s", folder, name);
		/* Two files of the same name keep it, each in a folder of its own. */
		if (GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES) {
			wsprintfW(target, L"%s\\%lu", folder, index);
			CreateDirectoryW(target, NULL);
			wsprintfW(target, L"%s\\%lu\\%s", folder, index, name);
		}
		if (!CopyFileW(path, target, FALSE)) {
			result = MAPI_E_ATTACHMENT_OPEN_FAILURE;
			break;
		}
		lstrcpyW(at, target);
		at += lstrlenW(at) + 1;
	}
	if (result)
		drop(files);
	else
		*out = files;
	return result;
}

ULONG WINAPI own_MAPISendMailW(LHANDLE session, ULONG_PTR parent, lpMapiMessageW message, FLAGS flags, ULONG reserved)
{
	address made = {NULL, 0, 0, FALSE};
	WCHAR *files = NULL;
	ULONG result, index;
	if (!message || (message->nRecipCount && !message->lpRecips) || (message->nFileCount && !message->lpFiles))
		return MAPI_E_FAILURE;
	for (index = 0; index < message->nRecipCount; ++index)
		if (message->lpRecips[index].ulRecipClass > MAPI_BCC)
			return MAPI_E_BAD_RECIPTYPE;
	write_address(&made, message);
	made.room = made.length;
	made.length = 0;
	made.question = FALSE;
	/* No program is started with an argument of more than 128 KB. */
	if (made.room > 0x1f000)
		return MAPI_E_TEXT_TOO_LARGE;
	if (!(made.text = HeapAlloc(GetProcessHeap(), 0, made.room * sizeof *made.text)))
		return MAPI_E_INSUFFICIENT_MEMORY;
	write_address(&made, message);
	if (!(result = copy_files(message, &files)) && !RavenComposeMail(made.text, files))
		result = MAPI_E_FAILURE;
	drop(files);
	drop(made.text);
	return result;
}

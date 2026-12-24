/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mapi32 component: the simple functions in the code page, and those that need to know the user's mail, which is not known. */
#include "mail.h"

/* The wide form of a recipient and a file, for drop_message. */
static void widen_recipient(MapiRecipDescW *out, const MapiRecipDesc *given)
{
	out->ulRecipClass = given->ulRecipClass;
	out->lpszName = widen(given->lpszName);
	out->lpszAddress = widen(given->lpszAddress);
}

static void drop_message(MapiMessageW *message)
{
	ULONG index;
	for (index = 0; message->lpRecips && index < message->nRecipCount; ++index) {
		drop(message->lpRecips[index].lpszName);
		drop(message->lpRecips[index].lpszAddress);
	}
	for (index = 0; message->lpFiles && index < message->nFileCount; ++index) {
		drop(message->lpFiles[index].lpszPathName);
		drop(message->lpFiles[index].lpszFileName);
	}
	drop(message->lpRecips);
	drop(message->lpFiles);
	drop(message->lpszSubject);
	drop(message->lpszNoteText);
}

ULONG WINAPI own_MAPISendMail(LHANDLE session, ULONG_PTR parent, lpMapiMessage message, FLAGS flags, ULONG reserved)
{
	MapiMessageW wide = {0};
	ULONG index, result = MAPI_E_INSUFFICIENT_MEMORY;
	if (!message || (message->nRecipCount && !message->lpRecips) || (message->nFileCount && !message->lpFiles))
		return MAPI_E_FAILURE;
	wide.lpszSubject = widen(message->lpszSubject);
	wide.lpszNoteText = widen(message->lpszNoteText);
	wide.nRecipCount = message->nRecipCount;
	wide.nFileCount = message->nFileCount;
	wide.lpRecips = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)wide.nRecipCount * sizeof *wide.lpRecips + 1);
	wide.lpFiles = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)wide.nFileCount * sizeof *wide.lpFiles + 1);
	if (wide.lpRecips && wide.lpFiles) {
		for (index = 0; index < wide.nRecipCount; ++index)
			widen_recipient(wide.lpRecips + index, message->lpRecips + index);
		for (index = 0; index < wide.nFileCount; ++index) {
			wide.lpFiles[index].lpszPathName = widen(message->lpFiles[index].lpszPathName);
			wide.lpFiles[index].lpszFileName = widen(message->lpFiles[index].lpszFileName);
		}
		result = own_MAPISendMailW(session, parent, &wide, flags, reserved);
	}
	drop_message(&wide);
	return result;
}

/* The next of the texts that a list separates, or NULL after the last. */
static char *next_text(char **list, char separator)
{
	char *const text = *list;
	char *end = text;
	if (!text || !*text)
		return NULL;
	while (*end && *end != separator)
		end = CharNextA(end);
	*list = *end ? end + 1 : end;
	*end = 0;
	return text;
}

ULONG WINAPI own_MAPISendDocuments(ULONG_PTR parent, LPSTR separator, LPSTR paths, LPSTR names, ULONG reserved)
{
	const char between = separator && *separator ? *separator : ';';
	const int path_length = paths ? lstrlenA(paths) + 1 : 1, name_length = names ? lstrlenA(names) + 1 : 1;
	MapiMessage message = {0};
	/* No list has more texts than letters. */
	char *const copy = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, path_length + name_length), *path = copy, *name = copy + path_length, *text;
	MapiFileDesc *const files = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, path_length * sizeof *files);
	ULONG result = MAPI_E_INSUFFICIENT_MEMORY;
	if (copy && files) {
		if (paths)
			CopyMemory(path, paths, path_length);
		if (names)
			CopyMemory(name, names, name_length);
		while ((text = next_text(&path, between))) {
			files[message.nFileCount].lpszPathName = text;
			files[message.nFileCount++].lpszFileName = next_text(&name, between);
		}
		message.lpFiles = files;
		result = own_MAPISendMail(0, parent, &message, MAPI_DIALOG, 0);
	}
	drop(files);
	drop(copy);
	return result;
}

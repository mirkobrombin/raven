/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Asking for the user name and password of a server, and keeping them in the credential store. */
#include "credui.h"

/* Credentials to keep once the program says they were right. */
struct pending {
	struct pending *next;
	WCHAR *target, *user, *password;
	DWORD kind;
};

static SRWLOCK pending_lock = SRWLOCK_INIT;
static struct pending *pending;

static WCHAR *copy_text(const WCHAR *text)
{
	WCHAR *const copy = allocate((lstrlenW(text) + 1) * sizeof *copy);

	if (copy)
		lstrcpyW(copy, text);
	return copy;
}

static DWORD keep(const WCHAR *target, const WCHAR *user, const WCHAR *password, DWORD kind)
{
	CREDENTIALW credential = {0};

	credential.Type = kind;
	credential.TargetName = (WCHAR *)target;
	credential.UserName = (WCHAR *)user;
	credential.CredentialBlob = (BYTE *)password;
	credential.CredentialBlobSize = lstrlenW(password) * sizeof *password;
	credential.Persist = CRED_PERSIST_ENTERPRISE;
	return CredWriteW(&credential, 0) ? ERROR_SUCCESS : GetLastError();
}

static void free_pending(struct pending *item)
{
	release(item->target);
	release(item->user);
	wipe_text(item->password);
	release(item);
}

/* Takes what waits for a target out of the list. */
static struct pending *take_pending(const WCHAR *target)
{
	struct pending **at, *found;

	AcquireSRWLockExclusive(&pending_lock);
	for (at = &pending; *at && lstrcmpiW((*at)->target, target); at = &(*at)->next)
		;
	found = *at;
	if (found)
		*at = found->next;
	ReleaseSRWLockExclusive(&pending_lock);
	return found;
}

static DWORD keep_later(const WCHAR *target, const struct question *question, DWORD kind)
{
	struct pending *const old = take_pending(target), *const item = allocate(sizeof *item);

	if (old)
		free_pending(old);
	if (!item)
		return ERROR_NOT_ENOUGH_MEMORY;
	item->target = copy_text(target);
	item->user = copy_text(question->user);
	item->password = copy_text(question->password);
	item->kind = kind;
	if (!item->target || !item->user || !item->password) {
		free_pending(item);
		return ERROR_NOT_ENOUGH_MEMORY;
	}
	AcquireSRWLockExclusive(&pending_lock);
	item->next = pending;
	pending = item;
	ReleaseSRWLockExclusive(&pending_lock);
	return ERROR_SUCCESS;
}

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

EXPORT DWORD WINAPI CredUIConfirmCredentialsW(PCWSTR target, WINBOOL confirm)
{
	struct pending *item;
	DWORD status = ERROR_SUCCESS;

	if (!target)
		return ERROR_INVALID_PARAMETER;
	item = take_pending(target);
	if (!item)
		return ERROR_NOT_FOUND;
	if (confirm)
		status = keep(item->target, item->user, item->password, item->kind);
	free_pending(item);
	return status;
}

EXPORT DWORD WINAPI CredUIConfirmCredentialsA(PCSTR target, WINBOOL confirm)
{
	WCHAR *const wide = widen(target);
	const DWORD status = CredUIConfirmCredentialsW(wide, confirm);

	release(wide);
	return status;
}

/* What the store has for a target; the password only of a generic credential, which is the only one a program gets to see. */
static BOOL recall(const WCHAR *target, DWORD kind, struct question *question)
{
	CREDENTIALW *stored;
	BOOL usable;

	if (!CredReadW(target, kind, 0, &stored))
		return FALSE;
	usable = stored->UserName && lstrlenW(stored->UserName) < (int)ARRAYSIZE(question->user) &&
		stored->CredentialBlobSize / sizeof(WCHAR) < ARRAYSIZE(question->password);
	if (usable) {
		lstrcpyW(question->user, stored->UserName);
		if (kind == CRED_TYPE_GENERIC)
			CopyMemory(question->password, stored->CredentialBlob, stored->CredentialBlobSize & ~1u);
	}
	CredFree(stored);
	return usable;
}

static BOOL valid(const CREDUI_INFOW *info, const WCHAR *target, const WCHAR *user, ULONG user_room, const WCHAR *password, ULONG password_room,
	const WINBOOL *save, DWORD flags)
{
	const DWORD persistence = flags & (CREDUI_FLAGS_DO_NOT_PERSIST | CREDUI_FLAGS_PERSIST);

	if (flags & ~CREDUI_FLAGS_PROMPT_VALID || persistence == (CREDUI_FLAGS_DO_NOT_PERSIST | CREDUI_FLAGS_PERSIST))
		return FALSE;
	if (flags & CREDUI_FLAGS_SHOW_SAVE_CHECK_BOX && !save)
		return FALSE;
	/* Only for a generic credential does the question depend on what is stored. */
	if (flags & CREDUI_FLAGS_ALWAYS_SHOW_UI && !(flags & CREDUI_FLAGS_GENERIC_CREDENTIALS))
		return FALSE;
	if (info && info->cbSize != sizeof *info)
		return FALSE;
	return target && target[0] && lstrlenW(target) <= CREDUI_MAX_GENERIC_TARGET_LENGTH && user && password && user_room > 1 && password_room > 1 &&
		user_room <= CREDUI_MAX_USERNAME_LENGTH + 1 && password_room <= CREDUI_MAX_PASSWORD_LENGTH + 1;
}

/* A name without a domain is one of the server's own, when the program wants it told so. */
static void complete_name(struct question *question, const WCHAR *target)
{
	const int target_length = lstrlenW(target), length = lstrlenW(question->user);
	const WCHAR *at;

	for (at = question->user; *at; ++at)
		if (*at == L'\\' || *at == L'@')
			return;
	if (!length || target_length + 1 + length >= (int)ARRAYSIZE(question->user))
		return;
	MoveMemory(question->user + target_length + 1, question->user, (length + 1) * sizeof(WCHAR));
	CopyMemory(question->user, target, target_length * sizeof(WCHAR));
	question->user[target_length] = L'\\';
}

static const WCHAR *message_for(const CREDUI_INFOW *info, const WCHAR *target, WCHAR *own)
{
	if (info && info->pszMessageText && info->pszMessageText[0])
		return info->pszMessageText;
	lstrcpyW(own, L"Connect to ");
	lstrcpynW(own + lstrlenW(own), target, 200);
	return own;
}

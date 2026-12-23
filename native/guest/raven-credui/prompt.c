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

/* The texts may be wider than what they become in the program's code page, so the rooms the caller has are checked by the callers. */
static DWORD prompt(const CREDUI_INFOW *info, const WCHAR *target, DWORD error, struct question *question, WINBOOL *save, DWORD flags)
{
	const DWORD kind = flags & CREDUI_FLAGS_GENERIC_CREDENTIALS ? CRED_TYPE_GENERIC : CRED_TYPE_DOMAIN_PASSWORD;
	const BOOL wrong = error || flags & CREDUI_FLAGS_INCORRECT_PASSWORD;
	WCHAR message[256], given[ARRAYSIZE(question->user)];
	DWORD status;

	lstrcpyW(given, question->user);
	if (!(flags & CREDUI_FLAGS_KEEP_USERNAME) && recall(target, kind, question)) {
		if (kind == CRED_TYPE_GENERIC && !wrong && !(flags & CREDUI_FLAGS_ALWAYS_SHOW_UI)) {
			if (save)
				*save = TRUE;
			return ERROR_SUCCESS;
		}
		SecureZeroMemory(question->password, sizeof question->password);
		if (given[0])
			lstrcpyW(question->user, given);
	}
	question->title = info && info->pszCaptionText && info->pszCaptionText[0] ? info->pszCaptionText : L"Windows Security";
	question->message = message_for(info, target, message);
	question->banner = info ? info->hbmBanner : NULL;
	question->owner = info ? info->hwndParent : NULL;
	question->keep_user = (flags & CREDUI_FLAGS_KEEP_USERNAME) != 0;
	question->show_save = flags & CREDUI_FLAGS_SHOW_SAVE_CHECK_BOX || !(flags & (CREDUI_FLAGS_DO_NOT_PERSIST | CREDUI_FLAGS_PERSIST));
	question->save = save ? *save : FALSE;
	status = ask(question);
	if (status)
		return status;
	if (flags & CREDUI_FLAGS_COMPLETE_USERNAME && kind != CRED_TYPE_GENERIC)
		complete_name(question, target);
	if (save && question->show_save)
		*save = question->save;
	if (flags & CREDUI_FLAGS_DO_NOT_PERSIST || !(flags & CREDUI_FLAGS_PERSIST || question->save))
		return ERROR_SUCCESS;
	return flags & CREDUI_FLAGS_EXPECT_CONFIRMATION ? keep_later(target, question, kind) : keep(target, question->user, question->password, kind);
}

static void free_question(struct question *question)
{
	if (question)
		SecureZeroMemory(question, sizeof *question);
	release(question);
}

EXPORT DWORD WINAPI CredUIPromptForCredentialsW(PCREDUI_INFOW info, PCWSTR target, PCtxtHandle context, DWORD error, PWSTR user, ULONG user_room,
	PWSTR password, ULONG password_room, WINBOOL *save, DWORD flags)
{
	struct question *question;
	DWORD status;

	if (!valid(info, target, user, user_room, password, password_room, save, flags))
		return flags & ~CREDUI_FLAGS_PROMPT_VALID ? ERROR_INVALID_FLAGS : ERROR_INVALID_PARAMETER;
	question = allocate(sizeof *question);
	if (!question)
		return ERROR_NOT_ENOUGH_MEMORY;
	lstrcpynW(question->user, user, user_room);
	status = prompt(info, target, error, question, save, flags);
	if (!status && ((ULONG)lstrlenW(question->user) >= user_room || (ULONG)lstrlenW(question->password) >= password_room))
		status = ERROR_INSUFFICIENT_BUFFER;
	if (!status) {
		lstrcpyW(user, question->user);
		lstrcpyW(password, question->password);
	}
	free_question(question);
	return status;
}

EXPORT DWORD WINAPI CredUIPromptForCredentialsA(PCREDUI_INFOA info, PCSTR target, PCtxtHandle context, DWORD error, PSTR user, ULONG user_room,
	PSTR password, ULONG password_room, WINBOOL *save, DWORD flags)
{
	CREDUI_INFOW wide = {0};
	WCHAR *message, *title, *wide_target, *wide_user;
	struct question *question;
	DWORD status = ERROR_INVALID_PARAMETER;

	if (info && info->cbSize != sizeof *info)
		return ERROR_INVALID_PARAMETER;
	question = allocate(sizeof *question);
	if (!question)
		return ERROR_NOT_ENOUGH_MEMORY;
	message = widen(info ? info->pszMessageText : NULL);
	title = widen(info ? info->pszCaptionText : NULL);
	wide_target = widen(target);
	wide_user = widen(user);
	wide.cbSize = sizeof wide;
	wide.hwndParent = info ? info->hwndParent : NULL;
	wide.hbmBanner = info ? info->hbmBanner : NULL;
	wide.pszMessageText = message;
	wide.pszCaptionText = title;
	if (valid(&wide, wide_target, wide_user, user_room, password ? question->password : NULL, password_room, save, flags)) {
		lstrcpynW(question->user, wide_user, ARRAYSIZE(question->user));
		status = prompt(&wide, wide_target, error, question, save, flags);
		if (!status && (narrow(question->user, user, user_room) > user_room || narrow(question->password, password, password_room) > password_room))
			status = ERROR_INSUFFICIENT_BUFFER;
	} else if (flags & ~CREDUI_FLAGS_PROMPT_VALID) {
		status = ERROR_INVALID_FLAGS;
	}
	release(message);
	release(title);
	release(wide_target);
	release(wide_user);
	free_question(question);
	return status;
}

/* ---- names ---- */

/* Splits DOMAIN\user and user@domain. A name with neither names no account. */
static DWORD split_name(const WCHAR *name, const WCHAR **user, int *user_length, const WCHAR **domain, int *domain_length)
{
	const int length = name ? lstrlenW(name) : 0;
	int at;

	if (!length || length > CREDUI_MAX_USERNAME_LENGTH)
		return ERROR_INVALID_ACCOUNT_NAME;
	for (at = 0; at < length && name[at] != L'\\'; ++at)
		;
	if (at && at < length - 1) {
		*domain = name;
		*domain_length = at;
		*user = name + at + 1;
		*user_length = length - at - 1;
		return ERROR_SUCCESS;
	}
	if (at < length)
		return ERROR_INVALID_ACCOUNT_NAME;
	for (at = length - 1; at > 0 && name[at] != L'@'; --at)
		;
	if (at <= 0 || at == length - 1)
		return ERROR_INVALID_ACCOUNT_NAME;
	*user = name;
	*user_length = at;
	*domain = name + at + 1;
	*domain_length = length - at - 1;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI CredUIParseUserNameW(CONST WCHAR *name, WCHAR *user, ULONG user_room, WCHAR *domain, ULONG domain_room)
{
	const WCHAR *user_part, *domain_part;
	int user_length, domain_length;
	DWORD status;

	if (!name || !user || !user_room || !domain || !domain_room)
		return ERROR_INVALID_PARAMETER;
	status = split_name(name, &user_part, &user_length, &domain_part, &domain_length);
	if (status)
		return status;
	if ((ULONG)user_length >= user_room || (ULONG)domain_length >= domain_room)
		return ERROR_INSUFFICIENT_BUFFER;
	lstrcpynW(user, user_part, user_length + 1);
	lstrcpynW(domain, domain_part, domain_length + 1);
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI CredUIParseUserNameA(CONST CHAR *name, CHAR *user, ULONG user_room, CHAR *domain, ULONG domain_room)
{
	WCHAR wide_user[CREDUI_MAX_USERNAME_LENGTH + 1], wide_domain[CREDUI_MAX_USERNAME_LENGTH + 1], *wide;
	DWORD status;

	if (!name || !user || !user_room || !domain || !domain_room)
		return ERROR_INVALID_PARAMETER;
	wide = widen(name);
	status = CredUIParseUserNameW(wide, wide_user, ARRAYSIZE(wide_user), wide_domain, ARRAYSIZE(wide_domain));
	release(wide);
	if (!status && (narrow(wide_user, user, user_room) > user_room || narrow(wide_domain, domain, domain_room) > domain_room))
		status = ERROR_INSUFFICIENT_BUFFER;
	return status;
}

/* ---- single sign-on ---- */

/* The user name and password of a realm, in the store under a name of their own. */
static WCHAR *realm_target(const WCHAR *realm)
{
	static const WCHAR prefix[] = L"SSO:";
	WCHAR *const target = allocate((ARRAYSIZE(prefix) + (realm ? lstrlenW(realm) : 0)) * sizeof *target);

	if (target) {
		lstrcpyW(target, prefix);
		if (realm)
			lstrcatW(target, realm);
	}
	return target;
}

EXPORT DWORD WINAPI CredUIStoreSSOCredW(PCWSTR realm, PCWSTR user, PCWSTR password, WINBOOL persist)
{
	CREDENTIALW credential = {0};
	DWORD status;

	if (!user || !password)
		return ERROR_INVALID_PARAMETER;
	credential.Type = CRED_TYPE_GENERIC;
	credential.TargetName = realm_target(realm);
	credential.UserName = (WCHAR *)user;
	credential.CredentialBlob = (BYTE *)password;
	credential.CredentialBlobSize = lstrlenW(password) * sizeof *password;
	credential.Persist = persist ? CRED_PERSIST_ENTERPRISE : CRED_PERSIST_SESSION;
	status = credential.TargetName && CredWriteW(&credential, 0) ? ERROR_SUCCESS : GetLastError();
	release(credential.TargetName);
	return status;
}

EXPORT DWORD WINAPI CredUIReadSSOCredW(PCWSTR realm, PWSTR *user)
{
	WCHAR *const target = realm_target(realm);
	CREDENTIALW *stored;
	DWORD status = ERROR_SUCCESS;

	if (!user) {
		release(target);
		return ERROR_INVALID_PARAMETER;
	}
	*user = NULL;
	if (!target || !CredReadW(target, CRED_TYPE_GENERIC, 0, &stored)) {
		status = GetLastError();
		release(target);
		return status;
	}
	/* The caller frees the name with LocalFree. */
	if (stored->UserName)
		*user = LocalAlloc(LMEM_FIXED, (lstrlenW(stored->UserName) + 1) * sizeof(WCHAR));
	if (*user)
		lstrcpyW(*user, stored->UserName);
	else
		status = ERROR_NOT_ENOUGH_MEMORY;
	CredFree(stored);
	release(target);
	return status;
}

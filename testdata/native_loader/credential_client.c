/* A credential written, read back in both character sets, enumerated by a filter, written again without its secret and deleted. The exit
   code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincred.h>

static BOOL same(const BYTE *left, const char *right, DWORD size)
{
	for (DWORD at = 0; at < size; ++at)
		if (left[at] != (BYTE)right[at])
			return FALSE;
	return TRUE;
}

int raven_entry(void)
{
	static CREDENTIALW entry;
	static CREDENTIAL_ATTRIBUTEW attribute;
	CREDENTIALW *read = NULL, **list = NULL;
	CREDENTIALA *narrow = NULL;
	DWORD count = 7;
	if (CredReadW(L"raven:one", CRED_TYPE_GENERIC, 0, &read) || GetLastError() != ERROR_NOT_FOUND || read)
		return 1;
	if (CredEnumerateW(NULL, 0, &count, &list) || GetLastError() != ERROR_NOT_FOUND || count || list)
		return 2;

	attribute.Keyword = (WCHAR *)L"kind";
	attribute.ValueSize = 3;
	attribute.Value = (BYTE *)"abc";
	entry.Type = CRED_TYPE_GENERIC;
	entry.TargetName = (WCHAR *)L"raven:one";
	entry.UserName = (WCHAR *)L"somebody";
	entry.Comment = (WCHAR *)L"a comment";
	entry.CredentialBlobSize = 6;
	entry.CredentialBlob = (BYTE *)"secret";
	entry.Persist = CRED_PERSIST_LOCAL_MACHINE;
	entry.AttributeCount = 1;
	entry.Attributes = &attribute;
	if (!CredWriteW(&entry, 0))
		return 3;
	if (!CredReadW(L"RAVEN:ONE", CRED_TYPE_GENERIC, 0, &read) || !read)
		return 4;
	if (lstrcmpW(read->TargetName, L"raven:one") || lstrcmpW(read->UserName, L"somebody") || lstrcmpW(read->Comment, L"a comment") ||
		read->CredentialBlobSize != 6 || !same(read->CredentialBlob, "secret", 6) || read->Persist != CRED_PERSIST_LOCAL_MACHINE ||
		!read->LastWritten.dwHighDateTime || read->TargetAlias)
		return 5;
	if (read->AttributeCount != 1 || lstrcmpW(read->Attributes[0].Keyword, L"kind") || read->Attributes[0].ValueSize != 3 ||
		!same(read->Attributes[0].Value, "abc", 3))
		return 6;
	CredFree(read);
	if (!CredReadA("raven:one", CRED_TYPE_GENERIC, 0, &narrow) || lstrcmpA(narrow->UserName, "somebody") || !same(narrow->CredentialBlob, "secret", 6))
		return 7;
	CredFree(narrow);
	if (CredReadW(L"raven:one", CRED_TYPE_DOMAIN_PASSWORD, 0, &read) || GetLastError() != ERROR_NOT_FOUND)
		return 8;

	entry.TargetName = (WCHAR *)L"other";
	entry.Persist = CRED_PERSIST_SESSION;
	entry.AttributeCount = 0;
	if (!CredWriteW(&entry, 0) || !CredEnumerateW(L"raven:*", 0, &count, &list) || count != 1 || lstrcmpW(list[0]->TargetName, L"raven:one"))
		return 9;
	CredFree(list);
	if (!CredEnumerateW(NULL, 0, &count, &list) || count != 2)
		return 10;
	CredFree(list);

	/* A new name for the user, the secret kept. */
	entry.UserName = (WCHAR *)L"another";
	entry.CredentialBlobSize = 0;
	entry.CredentialBlob = NULL;
	if (!CredWriteW(&entry, CRED_PRESERVE_CREDENTIAL_BLOB) || !CredReadW(L"other", CRED_TYPE_GENERIC, 0, &read) ||
		lstrcmpW(read->UserName, L"another") || read->CredentialBlobSize != 6)
		return 11;
	CredFree(read);
	entry.Persist = 0;
	if (CredWriteW(&entry, 0) || GetLastError() != ERROR_INVALID_PARAMETER)
		return 12;
	if (!CredDeleteW(L"other", CRED_TYPE_GENERIC, 0) || CredDeleteW(L"other", CRED_TYPE_GENERIC, 0) || GetLastError() != ERROR_NOT_FOUND ||
		!CredDeleteA("raven:one", CRED_TYPE_GENERIC, 0))
		return 13;
	return 0;
}

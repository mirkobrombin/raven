/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the loader, which finds the files of music by their names and identities and keeps what it has read, and containers. */
#include "track.h"

typedef struct {
	DMUS_OBJECTDESC about;
	/* Once it is read, while the cache of its class is on. */
	IDirectMusicObject *object;
} entry;

/* What a program has said about a class. */
typedef struct {
	GUID identity;
	BOOL uncached;
	WCHAR folder[MAX_PATH];
} class_rule;

typedef struct {
	thing thing;
	CRITICAL_SECTION lock;
	entry *entries;
	DWORD count;
	class_rule *rules;
	DWORD rule_count;
} loader;

static loader *of_loader(IDirectMusicLoader8 *self) { return (loader *)self; }

/* ---- what is known ---- */

static BOOL fits(const DMUS_OBJECTDESC *one, const DMUS_OBJECTDESC *wanted)
{
	const DWORD both = one->dwValidData & wanted->dwValidData;
	if (both & DMUS_OBJ_OBJECT)
		return same(&one->guidObject, &wanted->guidObject);
	if (both & DMUS_OBJ_CLASS && !same(&one->guidClass, &wanted->guidClass))
		return FALSE;
	if (both & DMUS_OBJ_MEMORY)
		return one->pbMemData == wanted->pbMemData && one->llMemLength == wanted->llMemLength;
	if (both & DMUS_OBJ_STREAM)
		return one->pStream == wanted->pStream;
	if (both & DMUS_OBJ_FILENAME)
		return !lstrcmpiW(one->wszFileName, wanted->wszFileName);
	if (both & DMUS_OBJ_NAME)
		return !lstrcmpW(one->wszName, wanted->wszName) && (!(both & DMUS_OBJ_CATEGORY) || !lstrcmpW(one->wszCategory, wanted->wszCategory));
	return FALSE;
}

static entry *find_entry(loader *self, const DMUS_OBJECTDESC *wanted)
{
	DWORD index;
	for (index = 0; index < self->count; ++index)
		if (fits(&self->entries[index].about, wanted))
			return &self->entries[index];
	return NULL;
}

static entry *add_entry(loader *self, const DMUS_OBJECTDESC *about)
{
	entry *const grown = self->entries ? LocalReAlloc(self->entries, (self->count + 1) * sizeof *grown, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return NULL;
	self->entries = grown;
	memset(&grown[self->count], 0, sizeof *grown);
	memcpy(&grown[self->count].about, about, min(about->dwSize, (DWORD)sizeof *about));
	grown[self->count].about.dwSize = sizeof *about;
	if (about->dwValidData & DMUS_OBJ_STREAM && about->pStream)
		IStream_AddRef(about->pStream);
	return &grown[self->count++];
}

static void drop_entry(entry *entry)
{
	if (entry->object)
		IDirectMusicObject_Release(entry->object);
	if (entry->about.dwValidData & DMUS_OBJ_STREAM && entry->about.pStream)
		IStream_Release(entry->about.pStream);
}

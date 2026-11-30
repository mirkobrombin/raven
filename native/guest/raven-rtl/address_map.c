/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* A map from block addresses to addresses, open addressed over slots of the process heap. Keys are never 0 or 1, which mark a slot never used and a
 * slot whose entry went. The caller keeps one thread at a time on a map. */

#define SLOT_EMPTY 0
#define SLOT_GONE 1

static ULONG index_of(const address_map *map, ULONG_PTR key)
{
	return (ULONG)(((key >> 4) * 0x9e3779b97f4a7c15ull) >> 32) & (map->capacity - 1);
}

address_slot *address_map_find(const address_map *map, ULONG_PTR key)
{
	if (!map->capacity)
		return NULL;
	for (ULONG index = index_of(map, key);; index = (index + 1) & (map->capacity - 1)) {
		address_slot *item = &map->slots[index];
		if (item->key == key)
			return item;
		if (item->key == SLOT_EMPTY)
			return NULL;
	}
}

/* Once three slots in four are taken, gone ones included, the map moves to four slots for each entry it holds, so that a probe ends soon. */
static BOOLEAN grow(address_map *map)
{
	ULONG capacity = 16;
	while (capacity < (map->live + 1) * 4)
		capacity *= 2;
	address_slot *slots = RtlAllocateHeap(PEB_PROCESS_HEAP, HEAP_ZERO_MEMORY, capacity * sizeof(address_slot));
	if (!slots)
		return FALSE;
	address_map old = *map;
	map->slots = slots;
	map->capacity = capacity;
	map->used = map->live = 0;
	for (ULONG index = 0; index < old.capacity; ++index)
		if (old.slots[index].key > SLOT_GONE)
			address_map_put(map, old.slots[index].key, old.slots[index].value, TRUE);
	if (old.slots)
		RtlFreeHeap(PEB_PROCESS_HEAP, 0, old.slots);
	return TRUE;
}

BOOLEAN address_map_put(address_map *map, ULONG_PTR key, ULONG_PTR value, BOOLEAN replace)
{
	if ((map->used + 1) * 4 > map->capacity * 3 && !grow(map))
		return FALSE;
	address_slot *gone = NULL;
	for (ULONG index = index_of(map, key);; index = (index + 1) & (map->capacity - 1)) {
		address_slot *item = &map->slots[index];
		if (item->key == key) {
			if (replace)
				item->value = value;
			return TRUE;
		}
		if (item->key == SLOT_GONE && !gone)
			gone = item;
		if (item->key == SLOT_EMPTY) {
			if (!gone) {
				gone = item;
				++map->used;
			}
			gone->key = key;
			gone->value = value;
			++map->live;
			return TRUE;
		}
	}
}

void address_map_drop(address_map *map, ULONG_PTR key)
{
	address_slot *item = address_map_find(map, key);
	if (item) {
		item->key = SLOT_GONE;
		--map->live;
	}
}

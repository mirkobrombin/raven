/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter mapper, which registers the filters of installers and finds the ones that take a kind of media. */
#include "devices.h"
#include "graph.h"
#include <olectl.h>

/* ---- the data of a filter in the registry ---- */

/* How FilterData starts: then come the pins, each with its types and media, and the identifiers those point at. */
typedef struct {
	DWORD version, merit, pins, unused;
} data_head;

typedef struct {
	char mark[4];
	DWORD flags, instances, types, media, category;
} data_pin;

typedef struct {
	char mark[4];
	DWORD unused, major, minor;
} data_type;

enum { HAS_OUTPUT = REG_PINFLAG_B_OUTPUT, SHOWS = REG_PINFLAG_B_RENDERER };

typedef struct {
	const BYTE *bytes;
	DWORD size, at, pins;
} reader;

/* A part of the data that lies inside of it, or NULL. */
static const void *part(const reader *self, DWORD at, DWORD size) { return size <= self->size && at <= self->size - size ? self->bytes + at : NULL; }

static const data_pin *next_pin(reader *self, const data_type **types)
{
	const data_pin *pin;
	if (!self->pins || !(pin = part(self, self->at, sizeof *pin)) || pin->types > self->size / sizeof **types || pin->media > self->size / sizeof(DWORD))
		return NULL;
	--self->pins;
	self->at += sizeof *pin;
	*types = part(self, self->at, pin->types * sizeof **types);
	self->at += pin->types * sizeof **types + pin->media * sizeof(DWORD) + (pin->category ? sizeof(DWORD) : 0);
	return *types || !pin->types ? pin : NULL;
}

static BOOL covers(const GUID *kept, const GUID *wanted, BOOL exact)
{
	return same(kept, wanted) || (!exact && (same(kept, &GUID_NULL) || same(wanted, &GUID_NULL)));
}

/* Whether the pin takes one of the types, which come in pairs. */
static BOOL takes(const reader *self, const data_pin *pin, const data_type *types, const GUID *wanted, DWORD count, BOOL exact)
{
	DWORD index, pair;
	if (!count)
		return TRUE;
	for (index = 0; index < pin->types; ++index) {
		const GUID *const major = part(self, types[index].major, sizeof *major), *const minor = part(self, types[index].minor, sizeof *minor);
		for (pair = 0; major && minor && pair < count; ++pair)
			if (covers(major, wanted + 2 * pair, exact) && covers(minor, wanted + 2 * pair + 1, exact))
				return TRUE;
	}
	return FALSE;
}

typedef struct {
	BOOL exact, needs_input, shows, needs_output;
	DWORD least, inputs, outputs;
	const GUID *input_types, *output_types;
} search;

/* The merit of the filter when it does what is looked for, and 0 when it does not. */
static DWORD judge(const BYTE *bytes, DWORD size, const search *wanted)
{
	reader data = {bytes, size, sizeof(data_head), 0};
	const data_head *const head = part(&data, 0, sizeof *head);
	const data_type *types;
	const data_pin *pin;
	BOOL input = !wanted->needs_input, output = !wanted->needs_output, shows = !wanted->shows;
	if (!head || head->merit < wanted->least)
		return 0;
	data.pins = head->pins;
	while ((pin = next_pin(&data, &types)))
		if (pin->flags & HAS_OUTPUT)
			output |= takes(&data, pin, types, wanted->output_types, wanted->outputs, wanted->exact);
		else if (takes(&data, pin, types, wanted->input_types, wanted->inputs, wanted->exact)) {
			input = TRUE;
			shows |= (pin->flags & SHOWS) != 0;
		}
	return input && output && shows ? max(head->merit, 1) : 0;
}

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the controls that extend what is asked, those for pages, orders and views among them. */
#include "directory.h"

/* ---- lists of them; the structures of both widths are the same but for their texts ---- */

void put_controls(writer *to, void *const *controls, BOOL narrow)
{
	DWORD list;
	if (!controls || !*controls)
		return;
	list = begin(to, 0xa0);
	for (; *controls; ++controls) {
		const LDAPControlA *const one = *controls;
		const DWORD whole = begin(to, SEQUENCE_TAG);
		char *const identity = to_utf8(one->ldctl_oid, narrow);
		put_text(to, OCTETS_TAG, identity);
		give_back(identity);
		if (one->ldctl_iscritical)
			put_flag(to, BOOLEAN_TAG, TRUE);
		if (one->ldctl_value.bv_val)
			put_bytes(to, OCTETS_TAG, one->ldctl_value.bv_val, one->ldctl_value.bv_len);
		end(to, whole);
	}
	end(to, list);
}

void free_control(void *control)
{
	LDAPControlA *const gone = control;
	if (!gone)
		return;
	give_back(gone->ldctl_oid);
	give_back(gone->ldctl_value.bv_val);
	give_back(gone);
}

void free_controls(void **controls)
{
	void **one;
	for (one = controls; one && *one; ++one)
		free_control(*one);
	give_back(controls);
}

void *new_control(const char *identity, writer *value, BOOL critical, BOOL narrow)
{
	LDAPControlA *const made = value && value->failed ? NULL : make_room(sizeof *made);
	if (!made)
		return NULL;
	made->ldctl_oid = from_utf8(identity, -1, narrow);
	made->ldctl_iscritical = critical != 0;
	if (value && (made->ldctl_value.bv_val = copy_bytes(value->bytes, value->size)))
		made->ldctl_value.bv_len = value->size;
	return made;
}

void **read_controls(const part *from, BOOL narrow)
{
	part rest = *from, one, identity, value;
	DWORD count = 0;
	void **made;
	while (take_part(&rest, SEQUENCE_TAG, &one))
		++count;
	if (!count || !(made = make_room((count + 1) * sizeof *made)))
		return NULL;
	rest = *from;
	for (count = 0; take_part(&rest, SEQUENCE_TAG, &one);) {
		LDAPControlA *const control = make_room(sizeof *control);
		if (!control)
			break;
		made[count++] = control;
		if (take_part(&one, OCTETS_TAG, &identity))
			control->ldctl_oid = shown_text(&identity, narrow);
		if (take_part(&one, BOOLEAN_TAG, &value))
			control->ldctl_iscritical = number_of(&value) != 0;
		if (take_part(&one, OCTETS_TAG, &value) && (control->ldctl_value.bv_val = text_of(&value)))
			control->ldctl_value.bv_len = (ULONG)(value.end - value.at);
	}
	return made;
}

const LDAPControlA *find_control(void *const *controls, const char *identity, BOOL narrow)
{
	for (; controls && *controls; ++controls) {
		const LDAPControlA *const one = *controls;
		char *const text = to_utf8(one->ldctl_oid, narrow);
		const BOOL found = text && !lstrcmpA(text, identity);
		give_back(text);
		if (found)
			return one;
	}
	return NULL;
}

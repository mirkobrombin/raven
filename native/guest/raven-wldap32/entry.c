/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the entries of a search, their attributes and their values. */
#include "directory.h"

/* ---- through the messages ---- */

static LDAPMessage *next_of(LDAPMessage *from, ULONG type)
{
	while (from && from->lm_msgtype != type)
		from = from->lm_chain;
	return from;
}

static ULONG count_of(LDAPMessage *from, ULONG type)
{
	ULONG count = 0;
	for (from = next_of(from, type); from; from = next_of(from->lm_chain, type))
		++count;
	return count;
}

LDAPMessage *__cdecl ldap_first_entry(LDAP *ld, LDAPMessage *answer) { return ld ? next_of(answer, LDAP_RES_SEARCH_ENTRY) : NULL; }
LDAPMessage *__cdecl ldap_next_entry(LDAP *ld, LDAPMessage *entry) { return ld && entry ? next_of(entry->lm_chain, LDAP_RES_SEARCH_ENTRY) : NULL; }
LDAPMessage *__cdecl ldap_first_reference(LDAP *ld, LDAPMessage *answer) { return ld ? next_of(answer, LDAP_RES_REFERRAL) : NULL; }
LDAPMessage *__cdecl ldap_next_reference(LDAP *ld, LDAPMessage *entry) { return ld && entry ? next_of(entry->lm_chain, LDAP_RES_REFERRAL) : NULL; }
ULONG __cdecl ldap_count_references(LDAP *ld, LDAPMessage *answer) { return ld ? count_of(answer, LDAP_RES_REFERRAL) : 0; }

ULONG __cdecl ldap_count_entries(LDAP *ld, LDAPMessage *answer)
{
	if (!ld) {
		set_last_error(LDAP_PARAM_ERROR);
		return ~0u;
	}
	return count_of(answer, LDAP_RES_SEARCH_ENTRY);
}

/* ---- an entry ---- */

/* The name of an entry, and the list of its attributes. */
static BOOL open_entry(const LDAPMessage *entry, part *name, part *attributes)
{
	part body;
	if (!entry || entry->lm_msgtype != LDAP_RES_SEARCH_ENTRY)
		return FALSE;
	body = CONTAINING_RECORD(entry, message, public)->body;
	return take_part(&body, OCTETS_TAG, name) && take_part(&body, SEQUENCE_TAG, attributes);
}

static void *entry_name(LDAP *ld, const LDAPMessage *entry, BOOL narrow)
{
	part name, attributes;
	const BOOL good = ld && open_entry(entry, &name, &attributes);
	void *const made = good ? shown_text(&name, narrow) : NULL;
	report(connection_of(ld), !good ? LDAP_PARAM_ERROR : made ? LDAP_SUCCESS : LDAP_NO_MEMORY);
	return made;
}

PWCHAR __cdecl ldap_get_dnW(LDAP *ld, LDAPMessage *entry) { return entry_name(ld, entry, FALSE); }
PCHAR __cdecl ldap_get_dnA(LDAP *ld, LDAPMessage *entry) { return entry_name(ld, entry, TRUE); }

/* The next attribute of a list, with its name and the set of its values. */
static BOOL next_attribute(part *from, part *name, part *values)
{
	part one;
	return take_part(from, SEQUENCE_TAG, &one) && take_part(&one, OCTETS_TAG, name) && take_part(&one, SET_TAG, values);
}

static void *walk_on(LDAP *ld, BerElement *walk, BOOL narrow)
{
	part name, values;
	const BOOL more = walk && next_attribute(walk_of(walk), &name, &values);
	void *const made = more ? shown_text(&name, narrow) : NULL;
	report(connection_of(ld), more && !made ? LDAP_NO_MEMORY : LDAP_SUCCESS);
	return made;
}

static void *begin_walk(LDAP *ld, const LDAPMessage *entry, BerElement **walk, BOOL narrow)
{
	part name, attributes;
	if (walk)
		*walk = NULL;
	if (!ld || !walk || !open_entry(entry, &name, &attributes)) {
		report(connection_of(ld), LDAP_PARAM_ERROR);
		return NULL;
	}
	if (!(*walk = new_walk(&attributes))) {
		report(connection_of(ld), LDAP_NO_MEMORY);
		return NULL;
	}
	return walk_on(ld, *walk, narrow);
}

PWCHAR __cdecl ldap_first_attributeW(LDAP *ld, LDAPMessage *entry, BerElement **walk) { return begin_walk(ld, entry, walk, FALSE); }
PCHAR __cdecl ldap_first_attributeA(LDAP *ld, LDAPMessage *entry, BerElement **walk) { return begin_walk(ld, entry, walk, TRUE); }

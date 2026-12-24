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

ULONG __cdecl ldap_control_freeW(LDAPControlW *control) { return free_control(control), LDAP_SUCCESS; }
ULONG __cdecl ldap_control_freeA(LDAPControlA *control) { return free_control(control), LDAP_SUCCESS; }
ULONG __cdecl ldap_controls_freeW(LDAPControlW **controls) { return free_controls((void **)controls), LDAP_SUCCESS; }
ULONG __cdecl ldap_controls_freeA(LDAPControlA **controls) { return free_controls((void **)controls), LDAP_SUCCESS; }
ULONG __cdecl ldap_free_controlsW(LDAPControlW **controls) { return free_controls((void **)controls), LDAP_SUCCESS; }
ULONG __cdecl ldap_free_controlsA(LDAPControlA **controls) { return free_controls((void **)controls), LDAP_SUCCESS; }

static ULONG hand_over(LDAP *ld, const char *identity, writer *value, BOOL critical, void **out, BOOL narrow)
{
	*out = new_control(identity, value, critical, narrow);
	drop_writer(value);
	return report(connection_of(ld), *out ? LDAP_SUCCESS : LDAP_NO_MEMORY);
}

/* The value of the control as an open sequence. */
static ULONG open_control(LDAP *ld, void *const *controls, const char *identity, BOOL narrow, part *out)
{
	const LDAPControlA *const found = ld && controls ? find_control(controls, identity, narrow) : NULL;
	part value;
	if (!found)
		return !ld || !controls ? LDAP_PARAM_ERROR : LDAP_CONTROL_NOT_FOUND;
	value.at = (const BYTE *)found->ldctl_value.bv_val;
	value.end = value.at + found->ldctl_value.bv_len;
	return take_part(&value, SEQUENCE_TAG, out) ? LDAP_SUCCESS : LDAP_DECODING_ERROR;
}

/* ---- pages, RFC 2696 ---- */

static ULONG make_page(LDAP *ld, ULONG size, const struct berval *mark, BOOL critical, void **out, BOOL narrow)
{
	writer value = {0};
	DWORD whole;
	if (!ld || !out || size > 0x7fffffff)
		return LDAP_PARAM_ERROR;
	whole = begin(&value, SEQUENCE_TAG);
	put_number(&value, INTEGER_TAG, size);
	put_bytes(&value, OCTETS_TAG, mark ? mark->bv_val : NULL, mark ? mark->bv_len : 0);
	end(&value, whole);
	return hand_over(ld, LDAP_PAGED_RESULT_OID_STRING, &value, critical, out, narrow);
}

static ULONG read_page(LDAP *ld, void *const *controls, ULONG *total, struct berval **mark, BOOL narrow)
{
	part value, found;
	LONG size = 0;
	ULONG status = open_control(ld, controls, LDAP_PAGED_RESULT_OID_STRING, narrow, &value);
	if (!status && (!take_number(&value, INTEGER_TAG, &size) || !take_part(&value, OCTETS_TAG, &found)))
		status = LDAP_DECODING_ERROR;
	if (!status && total)
		*total = size;
	if (!status && mark && !(*mark = value_of(&found)))
		status = LDAP_NO_MEMORY;
	return report(connection_of(ld), status);
}

ULONG __cdecl ldap_create_page_controlW(PLDAP ld, ULONG size, struct berval *mark, UCHAR critical, PLDAPControlW *out)
{
	return make_page(ld, size, mark, critical, (void **)out, FALSE);
}

ULONG __cdecl ldap_create_page_controlA(PLDAP ld, ULONG size, struct berval *mark, UCHAR critical, PLDAPControlA *out)
{
	return make_page(ld, size, mark, critical, (void **)out, TRUE);
}

ULONG __cdecl ldap_parse_page_controlW(PLDAP ld, PLDAPControlW *controls, ULONG *total, struct berval **mark)
{
	return read_page(ld, (void **)controls, total, mark, FALSE);
}

ULONG __cdecl ldap_parse_page_controlA(PLDAP ld, PLDAPControlA *controls, ULONG *total, struct berval **mark)
{
	return read_page(ld, (void **)controls, total, mark, TRUE);
}

/* ---- the order of entries, RFC 2891 ---- */

static void put_order(writer *to, const LDAPSortKeyA *const *keys, BOOL narrow)
{
	const DWORD whole = begin(to, SEQUENCE_TAG);
	for (; *keys; ++keys) {
		const DWORD one = begin(to, SEQUENCE_TAG);
		char *const name = to_utf8((*keys)->sk_attrtype, narrow), *const rule = to_utf8((*keys)->sk_matchruleoid, narrow);
		put_text(to, OCTETS_TAG, name);
		if (rule)
			put_text(to, 0x80, rule);
		if ((*keys)->sk_reverseorder)
			put_flag(to, 0x81, TRUE);
		give_back(name);
		give_back(rule);
		end(to, one);
	}
	end(to, whole);
}

static ULONG make_order(LDAP *ld, const void *keys, BOOL critical, void **out, BOOL narrow)
{
	writer value = {0};
	if (!ld || !keys || !out)
		return LDAP_PARAM_ERROR;
	put_order(&value, keys, narrow);
	return hand_over(ld, LDAP_SERVER_SORT_OID, &value, critical, out, narrow);
}

/* Fills a control that the program has made. */
static ULONG fill_order(LDAP *ld, const void *keys, LDAPControlA *out, BOOL critical, BOOL narrow)
{
	LDAPControlA *made;
	ULONG status;
	if (!out)
		return LDAP_PARAM_ERROR;
	if ((status = make_order(ld, keys, critical, (void **)&made, narrow)))
		return status;
	*out = *made;
	give_back(made);
	return LDAP_SUCCESS;
}

static ULONG read_order(LDAP *ld, void *const *controls, ULONG *result, void **attribute, BOOL narrow)
{
	part value, found;
	LONG code = 0;
	ULONG status = open_control(ld, controls, LDAP_SERVER_RESP_SORT_OID, narrow, &value);
	if (!status && !take_number(&value, ENUM_TAG, &code))
		status = LDAP_DECODING_ERROR;
	if (!status && result)
		*result = code;
	if (!status && attribute)
		*attribute = take_part(&value, 0x80, &found) ? shown_text(&found, narrow) : NULL;
	return report(connection_of(ld), status);
}

ULONG __cdecl ldap_create_sort_controlW(PLDAP ld, PLDAPSortKeyW *keys, UCHAR critical, PLDAPControlW *out) { return make_order(ld, keys, critical, (void **)out, FALSE); }
ULONG __cdecl ldap_create_sort_controlA(PLDAP ld, PLDAPSortKeyA *keys, UCHAR critical, PLDAPControlA *out) { return make_order(ld, keys, critical, (void **)out, TRUE); }
ULONG __cdecl ldap_encode_sort_controlW(PLDAP ld, PLDAPSortKeyW *keys, PLDAPControlW out, BOOLEAN critical) { return fill_order(ld, keys, (LDAPControlA *)out, critical, FALSE); }
ULONG __cdecl ldap_encode_sort_controlA(PLDAP ld, PLDAPSortKeyA *keys, PLDAPControlA out, BOOLEAN critical) { return fill_order(ld, keys, out, critical, TRUE); }

ULONG __cdecl ldap_parse_sort_controlW(PLDAP ld, PLDAPControlW *controls, ULONG *result, PWCHAR *attribute)
{
	return read_order(ld, (void **)controls, result, (void **)attribute, FALSE);
}

ULONG __cdecl ldap_parse_sort_controlA(PLDAP ld, PLDAPControlA *controls, ULONG *result, PCHAR *attribute)
{
	return read_order(ld, (void **)controls, result, (void **)attribute, TRUE);
}

/* ---- a view of a long list ---- */

static INT make_view(LDAP *ld, const LDAPVLVInfo *view, BOOL critical, void **out, BOOL narrow)
{
	writer value = {0};
	DWORD whole, place;
	if (!ld || !view || !out)
		return LDAP_PARAM_ERROR;
	whole = begin(&value, SEQUENCE_TAG);
	put_number(&value, INTEGER_TAG, view->ldvlv_before_count);
	put_number(&value, INTEGER_TAG, view->ldvlv_after_count);
	if (view->ldvlv_attrvalue) {
		put_bytes(&value, 0x81, view->ldvlv_attrvalue->bv_val, view->ldvlv_attrvalue->bv_len);
	} else {
		place = begin(&value, 0xa0);
		put_number(&value, INTEGER_TAG, view->ldvlv_offset);
		put_number(&value, INTEGER_TAG, view->ldvlv_count);
		end(&value, place);
	}
	if (view->ldvlv_context)
		put_bytes(&value, OCTETS_TAG, view->ldvlv_context->bv_val, view->ldvlv_context->bv_len);
	end(&value, whole);
	return hand_over(ld, LDAP_CONTROL_VLVREQUEST, &value, critical, out, narrow);
}

static INT read_view(LDAP *ld, void *const *controls, ULONG *target, ULONG *count, struct berval **context, INT *result, BOOL narrow)
{
	part value, found;
	LONG numbers[3] = {0};
	ULONG status = open_control(ld, controls, LDAP_CONTROL_VLVRESPONSE, narrow, &value);
	if (!status && (!take_number(&value, INTEGER_TAG, &numbers[0]) || !take_number(&value, INTEGER_TAG, &numbers[1]) ||
		!take_number(&value, ENUM_TAG, &numbers[2])))
		status = LDAP_DECODING_ERROR;
	if (status)
		return report(connection_of(ld), status);
	if (target)
		*target = numbers[0];
	if (count)
		*count = numbers[1];
	if (result)
		*result = numbers[2];
	if (context)
		*context = take_part(&value, OCTETS_TAG, &found) ? value_of(&found) : NULL;
	return report(connection_of(ld), LDAP_SUCCESS);
}

INT __cdecl ldap_create_vlv_controlW(PLDAP ld, PLDAPVLVInfo view, UCHAR critical, PLDAPControlW *out) { return make_view(ld, view, critical, (void **)out, FALSE); }
INT __cdecl ldap_create_vlv_controlA(PLDAP ld, PLDAPVLVInfo view, UCHAR critical, PLDAPControlA *out) { return make_view(ld, view, critical, (void **)out, TRUE); }

INT __cdecl ldap_parse_vlv_controlW(PLDAP ld, PLDAPControlW *controls, PULONG target, PULONG count, PBERVAL *context, PINT result)
{
	return read_view(ld, (void **)controls, target, count, context, result, FALSE);
}

INT __cdecl ldap_parse_vlv_controlA(PLDAP ld, PLDAPControlA *controls, PULONG target, PULONG count, PBERVAL *context, PINT result)
{
	return read_view(ld, (void **)controls, target, count, context, result, TRUE);
}

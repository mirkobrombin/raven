/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Recordset. It shows rows of a table in an order and choice of its own, and stands on one of them. */
#include "ado.h"

enum { BEFORE_FIRST = -1, WHOLE = 0x7fffffff };

static HRESULT set_text(WCHAR **into, const WCHAR *text)
{
	WCHAR *const made = copy_text(text ? text : L"");
	if (!made)
		return E_OUTOFMEMORY;
	release_memory(*into);
	*into = made;
	return S_OK;
}

static HRESULT give_text(const WCHAR *text, BSTR *out) { return !out ? E_POINTER : (*out = text_of(text)) ? S_OK : E_OUTOFMEMORY; }

static HRESULT give_number(LONG number, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT give_size(ADO_LONGPTR number, ADO_LONGPTR *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT give_truth(BOOL is, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = is ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

/* the rows in view */

static HRESULT view_add(recordset *self, int index)
{
	rows_view *const view = &self->view;
	if (view->count == view->room) {
		const int room = view->room * 2 + 64;
		int *const grown = allocate(room * sizeof *grown);
		if (!grown)
			return E_OUTOFMEMORY;
		CopyMemory(grown, view->order, view->count * sizeof *grown);
		release_memory(view->order);
		view->order = grown;
		view->room = room;
	}
	view->order[view->count++] = index;
	return S_OK;
}

static LONG filter_group(const recordset *self) { return V_VT(&self->filter) == VT_I4 ? V_I4(&self->filter) : adFilterNone; }

static BOOL is_pending(const record *row) { return (row->status & (adRecNew | adRecModified | adRecDeleted)) != 0; }

static BOOL is_chosen(const recordset *self, const record *row)
{
	switch (filter_group(self)) {
	case adFilterPendingRecords:
		return is_pending(row);
	case adFilterAffectedRecords:
		return row->touched;
	case adFilterConflictingRecords:
		return is_pending(row) && row->status & adRecConcurrencyViolation;
	}
	return !row->removed && (!self->chosen || criteria_match(self->chosen, row));
}

static BOOL by_bookmarks(const recordset *self) { return (V_VT(&self->filter) & VT_ARRAY) != 0; }

HRESULT recordset_reach(recordset *self, int index, BOOL *there)
{
	HRESULT status = S_OK;
	while (index >= self->view.count && !by_bookmarks(self)) {
		if (!table_reach(self->data, self->seen, &status))
			break;
		if (is_chosen(self, self->data->records[self->seen]) && FAILED(status = view_add(self, self->seen)))
			break;
		++self->seen;
	}
	*there = index < self->view.count;
	return FAILED(status) ? provider_failed(self->active, status) : S_OK;
}

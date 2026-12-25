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

/* Rows another recordset of the same table deleted leave this one as well. */
static void leave_out_removed(recordset *self)
{
	int from, into = 0, position = self->position;
	if (!self->data || self->removals == self->data->removals)
		return;
	self->removals = self->data->removals;
	if (filter_group(self) != adFilterNone)
		return;
	for (from = 0; from < self->view.count; ++from) {
		if (!self->data->records[self->view.order[from]]->removed) {
			self->view.order[into++] = self->view.order[from];
		} else if (from < self->position) {
			--position;
		} else if (from == self->position) {
			self->gone = TRUE;
		}
	}
	self->view.count = into;
	self->position = position;
}

static HRESULT place_bookmarks(recordset *self)
{
	const SAFEARRAY *const marks = V_ARRAY(&self->filter);
	const VARIANT *const values = marks->pvData;
	HRESULT status = S_OK;
	ULONG index;
	for (index = 0; index < marks->rgsabound[0].cElements && SUCCEEDED(status); ++index) {
		const int place = V_VT(values + index) == VT_R8 ? (int)V_R8(values + index) - 1 : -1;
		if (place < 0 || !table_reach(self->data, place, &status))
			return fail(adErrInvalidArgument);
		if (!self->data->records[place]->removed)
			status = view_add(self, place);
	}
	return status;
}

static HRESULT to_first(recordset *self)
{
	BOOL there;
	self->position = 0;
	self->gone = FALSE;
	return recordset_reach(self, 0, &there);
}

HRESULT recordset_rebuild(recordset *self)
{
	HRESULT status = S_OK;
	BOOL there;
	self->view.count = 0;
	self->seen = 0;
	self->removals = self->data->removals;
	if (by_bookmarks(self))
		status = place_bookmarks(self);
	if (SUCCEEDED(status) && self->key_count && SUCCEEDED(status = recordset_reach(self, WHOLE, &there)))
		sort_rows(self->data, self->view.order, self->view.count, self->keys, self->key_count);
	return FAILED(status) ? status : to_first(self);
}

record *recordset_current(const recordset *self)
{
	if (!self->open || self->gone || self->position < 0 || self->position >= self->view.count)
		return NULL;
	return self->data->records[self->view.order[self->position]];
}

static HRESULT need_open(const recordset *self) { return self->open ? S_OK : fail(adErrObjectClosed); }

static HRESULT need_row(const recordset *self, record **out)
{
	const HRESULT status = need_open(self);
	*out = NULL;
	if (FAILED(status))
		return status;
	return (*out = recordset_current(self)) ? S_OK : fail(self->gone ? DB_E_DELETEDROW : adErrNoCurrentRecord);
}

static BOOL is_forward_only(const recordset *self) { return self->cursor == adOpenForwardOnly && !self->fabricated && self->location != adUseClient; }

static BOOL is_connected(const recordset *self) { return self->active && connection_is_open(self->active); }

/* Whether changes wait for UpdateBatch. */
static BOOL waits(const recordset *self) { return self->lock == adLockBatchOptimistic || self->fabricated || !is_connected(self); }

/* changes */

HRESULT recordset_begin_edit(recordset *self)
{
	record *const row = recordset_current(self);
	if (self->edited == row)
		return S_OK;
	if (!recordset_event(self, 11, adRsnFirstChange, 1, S_OK))
		return fail(adErrOperationCancelled);
	if (!(self->kept = copy_values(row->now, self->data->column_count)))
		return E_OUTOFMEMORY;
	self->edited = row;
	self->adding = FALSE;
	recordset_event(self, 12, adRsnFirstChange, 1, S_OK);
	return S_OK;
}

static void end_edit(recordset *self)
{
	free_values(self->kept, self->data->column_count);
	self->kept = NULL;
	self->edited = NULL;
	self->adding = FALSE;
}

static void now_unchanged(recordset *self, record *row)
{
	free_values(row->before, self->data->column_count);
	row->before = NULL;
	row->status = adRecUnmodified;
}

static HRESULT finish_edit(recordset *self)
{
	const EventReasonEnum reason = self->adding ? adRsnAddNew : adRsnUpdate;
	record *const row = self->edited;
	HRESULT status = S_OK;
	if (!row)
		return S_OK;
	if (!recordset_event(self, 11, reason, 1, S_OK))
		return fail(adErrOperationCancelled);
	if (waits(self)) {
		if (self->adding) {
			row->status = adRecNew;
		} else if (row->status != adRecNew) {
			row->status = adRecModified;
			if (!row->before) {
				row->before = self->kept;
				self->kept = NULL;
			}
		}
	} else if (SUCCEEDED(status = write_record(self, row, self->adding ? adRecNew : adRecModified, self->kept))) {
		now_unchanged(self, row);
	}
	if (SUCCEEDED(status))
		end_edit(self);
	recordset_event(self, 12, reason, 1, status);
	return status;
}

static void take_out(recordset *self, record *row, LONG as)
{
	row->removed = TRUE;
	row->status = as;
	++self->data->removals;
}

static HRESULT undo_edit(recordset *self)
{
	const EventReasonEnum reason = self->adding ? adRsnUndoAddNew : adRsnUndoUpdate;
	record *const row = self->edited;
	if (!row)
		return S_OK;
	if (!recordset_event(self, 11, reason, 1, S_OK))
		return fail(adErrOperationCancelled);
	if (self->adding) {
		const int from = self->from;
		end_edit(self);
		take_out(self, row, adRecCanceled);
		leave_out_removed(self);
		self->position = from;
		self->gone = FALSE;
	} else {
		free_values(row->now, self->data->column_count);
		row->now = self->kept;
		self->kept = NULL;
		end_edit(self);
	}
	recordset_event(self, 12, reason, 1, S_OK);
	return S_OK;
}

/* moving */

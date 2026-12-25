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

/* Goes to a place among the rows; those beyond the ends are BOF and EOF. */
static HRESULT go_to(recordset *self, int place, EventReasonEnum reason)
{
	HRESULT status;
	BOOL there;
	if (!recordset_event(self, 15, reason, 0, S_OK))
		return fail(adErrOperationCancelled);
	if (SUCCEEDED(status = recordset_reach(self, max(place, 0), &there))) {
		self->position = place < 0 ? BEFORE_FIRST : there ? place : self->view.count;
		self->gone = FALSE;
	}
	if (SUCCEEDED(status) && place >= 0 && !there)
		recordset_event(self, 17, reason, 0, S_OK);
	recordset_event(self, 16, reason, 0, status);
	return status;
}

/* Before the recordset goes elsewhere, what was changed is written. */
static HRESULT leave_row(recordset *self)
{
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	leave_out_removed(self);
	return finish_edit(self);
}

static HRESULT find_bookmark(recordset *self, const VARIANT *mark, int *place)
{
	const int wanted = V_VT(mark) == VT_R8 ? (int)V_R8(mark) - 1 : -1;
	BOOL there = TRUE;
	HRESULT status = S_OK;
	for (*place = 0; wanted >= 0; ++*place) {
		if (*place >= self->view.count && (FAILED(status = recordset_reach(self, *place, &there)) || !there))
			break;
		if (self->view.order[*place] == wanted)
			return S_OK;
	}
	return FAILED(status) ? status : fail(DB_E_BADBOOKMARK);
}

/* Where a method starts: at a bookmark, at one of the ends, or at the current row. */
static HRESULT start_place(recordset *self, const VARIANT *start, int *place)
{
	HRESULT status;
	BOOL there;
	VARIANT number;
	while (V_VT(start) == (VT_BYREF | VT_VARIANT))
		start = V_VARIANTREF(start);
	*place = self->position;
	if (is_missing(start))
		return S_OK;
	if (is_forward_only(self))
		return fail(adErrFeatureNotAvailable);
	if (V_VT(start) == VT_R8)
		return find_bookmark(self, start, place);
	VariantInit(&number);
	if (FAILED(VariantChangeType(&number, (VARIANT *)start, 0, VT_I4)))
		return fail(adErrInvalidArgument);
	switch (V_I4(&number)) {
	case adBookmarkCurrent:
		return S_OK;
	case adBookmarkFirst:
		*place = 0;
		return S_OK;
	case adBookmarkLast:
		if (SUCCEEDED(status = recordset_reach(self, WHOLE, &there)))
			*place = self->view.count - 1;
		return status;
	}
	return fail(adErrInvalidArgument);
}

/* opening and closing */

void recordset_reset(recordset *self)
{
	if (self->data && self->edited)
		end_edit(self);
	fields_empty(self);
	collection_clear(&self->properties);
	table_drop(self->data);
	self->data = NULL;
	release_memory(self->view.order);
	ZeroMemory(&self->view, sizeof self->view);
	self->seen = self->position = 0;
	self->open = self->gone = self->fabricated = FALSE;
	VariantClear(&self->filter);
	criteria_free(self->chosen);
	self->chosen = NULL;
	self->key_count = 0;
	release_memory(self->sorting);
	self->sorting = NULL;
	execution_drop(self->results);
	self->results = NULL;
}

HRESULT recordset_hold(recordset *self, table *data)
{
	HRESULT status;
	self->data = data;
	if (FAILED(status = fields_fill(self)))
		return status;
	self->open = TRUE;
	return recordset_rebuild(self);
}

HRESULT recordset_take(recordset *self, IUnknown *rows, execution *from)
{
	table *data;
	HRESULT status;
	if (from) {
		execution_add(from);
		execution_drop(self->results);
		self->results = from;
	}
	if (!rows)
		return S_OK;
	if (self->cursor == adOpenUnspecified)
		self->cursor = adOpenForwardOnly;
	/* What it has read it keeps, so that it moves freely among its rows, which stay as they were. */
	if (self->location == adUseClient || self->cursor != adOpenForwardOnly)
		self->cursor = adOpenStatic;
	if (FAILED(status = table_from_rows(rows, from, (LONG)self->most, &data)))
		return provider_failed(self->active, status);
	if (FAILED(status = recordset_hold(self, data))) {
		recordset_reset(self);
		return status;
	}
	if (self->location == adUseClient) {
		BOOL there;
		if (self->lock != adLockReadOnly)
			table_describe(data);
		status = recordset_reach(self, WHOLE, &there);
	}
	return status;
}

static HRESULT load_file(recordset *self, const WCHAR *path)
{
	IStream *from;
	HRESULT status = open_file(path, FALSE, FALSE, &from);
	if (SUCCEEDED(status)) {
		status = load_recordset(self, from);
		IStream_Release(from);
	}
	if (SUCCEEDED(status))
		set_text(&self->path, path);
	return status;
}

static HRESULT open_command(recordset *self, LONG options)
{
	connection *const on = command_connection(self->command);
	execution *from = NULL;
	IUnknown *rows = NULL;
	LONG affected;
	HRESULT status;
	if (on != self->active) {
		if (on)
			object_add(on);
		if (self->active)
			object_drop(self->active);
		self->active = on;
	}
	if (SUCCEEDED(status = command_run(self->command, options, (LONG)self->most, FALSE, &affected, &rows, &from)))
		status = recordset_take(self, rows, from);
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	return status;
}

static HRESULT open_text(recordset *self, LONG options)
{
	request what = {0};
	execution *from = NULL;
	IUnknown *rows = NULL;
	LONG affected;
	HRESULT status;
	WCHAR *words;
	if (options != -1 && options & adCmdFile)
		return load_file(self, self->source);
	if (!self->active)
		return GetFileAttributesW(self->source) != INVALID_FILE_ATTRIBUTES ? load_file(self, self->source) : fail(adErrInvalidConnection);
	if (!connection_is_open(self->active))
		return fail(adErrInvalidConnection);
	if (!(words = statement_text(self->source, options, TRUE, FALSE, 0)))
		return E_OUTOFMEMORY;
	what.text = words;
	what.timeout = self->active->timeout;
	what.most = (LONG)self->most;
	collection_clear(&self->active->errors);
	status = run_request(self->active, &what, &affected, &rows, &from);
	release_memory(words);
	if (SUCCEEDED(status))
		status = recordset_take(self, rows, from);
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	return status;
}

static HRESULT open_again(recordset *self)
{
	if (self->command)
		return open_command(self, self->options);
	if (self->source && *self->source)
		return open_text(self, self->options);
	if (self->path)
		return load_file(self, self->path);
	return fail(DB_E_NOCOMMAND);
}

static void set_command(recordset *self, object *command)
{
	if (self->command)
		object_drop(self->command);
	self->command = command;
	if (command) {
		release_memory(self->source);
		self->source = NULL;
	}
}

static HRESULT set_active(recordset *self, const VARIANT *from)
{
	connection *known = NULL;
	HRESULT status;
	while (V_VT(from) == (VT_BYREF | VT_VARIANT))
		from = V_VARIANTREF(from);
	if (V_VT(from) != VT_EMPTY && V_VT(from) != VT_NULL) {
		/* This provider reads files a recordset was saved to, and nothing else. */
		if (V_VT(from) == VT_BSTR && V_BSTR(from) && StrStrIW(V_BSTR(from), L"MSPersist"))
			self->options = adCmdFile;
		else if (FAILED(status = connection_of(from, &known)))
			return status;
	}
	if (self->open && !known) {
		/* It lives on without its connection. */
		BOOL there;
		if (self->location != adUseClient)
			return fail(adErrIllegalOperation);
		if (FAILED(status = recordset_reach(self, WHOLE, &there)))
			return status;
		table_describe(self->data);
		table_close(self->data);
	}
	if (self->active)
		object_drop(self->active);
	self->active = known;
	return S_OK;
}

static HRESULT set_source(recordset *self, const VARIANT *source, IStream **stream)
{
	object *command;
	*stream = NULL;
	while (V_VT(source) == (VT_BYREF | VT_VARIANT))
		source = V_VARIANTREF(source);
	if (is_missing(source))
		return S_OK;
	if (V_VT(source) == VT_DISPATCH || V_VT(source) == VT_UNKNOWN || V_VT(source) == (VT_BYREF | VT_DISPATCH)) {
		IUnknown *const what = V_VT(source) & VT_BYREF ? (IUnknown *)*V_DISPATCHREF(source) : V_UNKNOWN(source);
		if (is_command(what, &command)) {
			set_command(self, command);
			return S_OK;
		}
		return what && SUCCEEDED(IUnknown_QueryInterface(what, &IID_IStream, (void **)stream)) ? S_OK : fail(adErrInvalidArgument);
	}
	if (V_VT(source) != VT_BSTR && V_VT(source) != (VT_BYREF | VT_BSTR))
		return fail(adErrInvalidArgument);
	set_command(self, NULL);
	return set_text(&self->source, V_VT(source) == VT_BSTR ? V_BSTR(source) : *V_BSTRREF(source));
}

static HRESULT WINAPI recordset_Open(_ADORecordset *face, VARIANT source, VARIANT on, CursorTypeEnum cursor, LockTypeEnum lock, LONG options)
{
	recordset *const self = (recordset *)face;
	IStream *stream = NULL;
	HRESULT status;
	if (self->open)
		return fail(adErrObjectOpen);
	if (cursor != adOpenUnspecified)
		self->cursor = cursor;
	if (lock != adLockUnspecified)
		self->lock = lock;
	/* A recordset the program made the fields of has no source. */
	if (self->fabricated && is_missing(&source)) {
		self->open = TRUE;
		if (lock == adLockUnspecified && self->lock == adLockReadOnly)
			self->lock = adLockOptimistic;
		if (self->cursor == adOpenForwardOnly)
			self->cursor = adOpenStatic;
		return recordset_rebuild(self);
	}
	self->options = options;
	if (FAILED(status = set_source(self, &source, &stream)))
		return status;
	if (!is_missing(&on)) {
		if (self->command && command_connection(self->command))
			status = fail(adErrBoundToCommand);
		else if (SUCCEEDED(status = set_active(self, &on)) && self->command) {
			_ADOCommand *const with = (_ADOCommand *)self->command;
			status = with->lpVtbl->putref_ActiveADOConnection(with, (_ADOConnection *)self->active);
		}
	}
	recordset_reset(self);
	if (SUCCEEDED(status))
		status = stream ? load_recordset(self, stream) : open_again(self);
	if (stream)
		IStream_Release(stream);
	/* What comes from a file waits with its changes until there is a connection for them. */
	if (SUCCEEDED(status) && self->open && !self->data->rows && self->location == adUseClient && lock == adLockUnspecified && self->lock == adLockReadOnly &&
		!self->active)
		self->lock = adLockBatchOptimistic;
	if (SUCCEEDED(status))
		recordset_event(self, 16, adRsnMove, 0, S_OK);
	return status;
}

static HRESULT WINAPI recordset_Close(_ADORecordset *face)
{
	recordset *const self = (recordset *)face;
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	if (self->edited && !waits(self))
		return fail(adErrIllegalOperation);
	recordset_event(self, 14, adRsnClose, 0, S_OK);
	recordset_reset(self);
	return S_OK;
}

static HRESULT WINAPI recordset_Requery(_ADORecordset *face, LONG options)
{
	recordset *const self = (recordset *)face;
	HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	if (self->edited || self->fabricated)
		return fail(adErrIllegalOperation);
	recordset_reset(self);
	return open_again(self);
}

/* what it is like */

static HRESULT WINAPI recordset_get_Properties(_ADORecordset *face, ADOProperties **out)
{
	/* These are of ADO itself, and tell how changes are written. */
	static const struct {
		const WCHAR *name;
		LONG value;
	} own[] = {{L"Update Criteria", 2}, {L"Update Resync", 1}, {L"Batch Size", 15}};
	recordset *const self = (recordset *)face;
	IDBProperties *describer;
	VARIANT value;
	int index;
	if (!out)
		return E_POINTER;
	if (!self->properties.count) {
		if (is_connected(self) && SUCCEEDED(IDBInitialize_QueryInterface(self->active->source, &IID_IDBProperties, (void **)&describer))) {
			const DBPROPIDSET sets[] = {{NULL, 0, DBPROPSET_ROWSETALL}};
			properties_fill(&self->properties, describer, self->data ? self->data->rows : NULL, sets, ARRAYSIZE(sets));
			IDBProperties_Release(describer);
		}
		V_VT(&value) = VT_I4;
		for (index = 0; index < (int)ARRAYSIZE(own); ++index) {
			V_I4(&value) = own[index].value;
			properties_add(&self->properties, own[index].name, DBTYPE_I4, adPropRead | adPropWrite | adPropOptional, &value, NULL);
		}
		V_VT(&value) = VT_BSTR;
		V_BSTR(&value) = NULL;
		properties_add(&self->properties, L"Unique Table", DBTYPE_BSTR, adPropRead | adPropWrite | adPropOptional, &value, NULL);
		properties_add(&self->properties, L"Resync Command", DBTYPE_BSTR, adPropRead | adPropWrite | adPropOptional, &value, NULL);
	}
	object_add(&self->properties);
	*out = (ADOProperties *)&self->properties;
	return S_OK;
}

static HRESULT WINAPI recordset_get_AbsolutePosition(_ADORecordset *face, PositionEnum_Param *out)
{
	const recordset *const self = (recordset *)face;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (FAILED(status = need_open(self)))
		return status;
	*out = is_forward_only(self) || self->gone ? adPosUnknown : self->position < 0 || !self->view.count ? adPosBOF :
		self->position >= self->view.count ? adPosEOF : self->position + 1;
	return S_OK;
}

static HRESULT WINAPI recordset_put_AbsolutePosition(_ADORecordset *face, PositionEnum_Param position)
{
	recordset *const self = (recordset *)face;
	const HRESULT status = leave_row(self);
	if (FAILED(status))
		return status;
	if (is_forward_only(self))
		return fail(adErrFeatureNotAvailable);
	if (position == adPosBOF)
		return go_to(self, BEFORE_FIRST, adRsnMove);
	if (position == adPosEOF)
		return go_to(self, WHOLE, adRsnMove);
	return position < 1 ? fail(adErrInvalidArgument) : go_to(self, (int)min(position, WHOLE) - 1, adRsnMove);
}

static HRESULT WINAPI recordset_put_ActiveConnection(_ADORecordset *face, VARIANT what)
{
	recordset *const self = (recordset *)face;
	if (self->open && self->command && V_VT(&what) == VT_DISPATCH && V_DISPATCH(&what))
		return fail(adErrBoundToCommand);
	return set_active(self, &what);
}

static HRESULT WINAPI recordset_putref_ActiveConnection(_ADORecordset *face, IDispatch *what)
{
	VARIANT from;
	V_VT(&from) = VT_DISPATCH;
	V_DISPATCH(&from) = what;
	return recordset_put_ActiveConnection(face, from);
}

static HRESULT WINAPI recordset_get_ActiveConnection(_ADORecordset *face, VARIANT *out)
{
	const recordset *const self = (recordset *)face;
	if (!out)
		return E_POINTER;
	V_VT(out) = VT_DISPATCH;
	if ((V_DISPATCH(out) = (IDispatch *)self->active))
		object_add(self->active);
	return S_OK;
}

static HRESULT WINAPI recordset_get_BOF(_ADORecordset *face, VARIANT_BOOL *out)
{
	recordset *const self = (recordset *)face;
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	leave_out_removed(self);
	return give_truth(!self->gone && (self->position < 0 || !self->view.count), out);
}

static HRESULT WINAPI recordset_get_EOF(_ADORecordset *face, VARIANT_BOOL *out)
{
	recordset *const self = (recordset *)face;
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	leave_out_removed(self);
	return give_truth(!self->gone && (self->position >= self->view.count || !self->view.count), out);
}

static HRESULT WINAPI recordset_get_Bookmark(_ADORecordset *face, VARIANT *out)
{
	const recordset *const self = (recordset *)face;
	HRESULT status;
	record *row;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (FAILED(status = need_row(self, &row)))
		return status;
	if (is_forward_only(self))
		return fail(adErrFeatureNotAvailable);
	/* The number of the row in the table; its type tells it from a place such as the first. */
	V_VT(out) = VT_R8;
	V_R8(out) = self->view.order[self->position] + 1;
	return S_OK;
}

static HRESULT WINAPI recordset_put_Bookmark(_ADORecordset *face, VARIANT mark)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	int place;
	if (FAILED(status) || FAILED(status = start_place(self, &mark, &place)))
		return status;
	return go_to(self, place, adRsnMove);
}

static HRESULT WINAPI recordset_get_CacheSize(_ADORecordset *face, long *out) { return give_number(((recordset *)face)->cache, out); }

static HRESULT WINAPI recordset_put_CacheSize(_ADORecordset *face, long size)
{
	if (size < 1)
		return fail(adErrInvalidArgument);
	((recordset *)face)->cache = size;
	return S_OK;
}

static HRESULT WINAPI recordset_get_CursorType(_ADORecordset *face, CursorTypeEnum *out) { return give_number(((recordset *)face)->cursor, (LONG *)out); }

static HRESULT WINAPI recordset_put_CursorType(_ADORecordset *face, CursorTypeEnum cursor)
{
	recordset *const self = (recordset *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	if (cursor < adOpenUnspecified || cursor > adOpenStatic)
		return fail(adErrInvalidArgument);
	self->cursor = cursor;
	return S_OK;
}

static HRESULT WINAPI recordset_get_Fields(_ADORecordset *face, ADOFields **out)
{
	recordset *const self = (recordset *)face;
	if (!out)
		return E_POINTER;
	object_add(&self->fields);
	*out = (ADOFields *)&self->fields;
	return S_OK;
}

static HRESULT WINAPI recordset_get_LockType(_ADORecordset *face, LockTypeEnum *out) { return give_number(((recordset *)face)->lock, (LONG *)out); }

static HRESULT WINAPI recordset_put_LockType(_ADORecordset *face, LockTypeEnum lock)
{
	recordset *const self = (recordset *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	if (lock < adLockUnspecified || lock > adLockBatchOptimistic || !lock)
		return fail(adErrInvalidArgument);
	self->lock = lock;
	return S_OK;
}

static HRESULT WINAPI recordset_get_MaxRecords(_ADORecordset *face, ADO_LONGPTR *out) { return give_size(((recordset *)face)->most, out); }

static HRESULT WINAPI recordset_put_MaxRecords(_ADORecordset *face, ADO_LONGPTR most)
{
	recordset *const self = (recordset *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	if (most < 0)
		return fail(adErrInvalidArgument);
	self->most = min(most, WHOLE);
	return S_OK;
}

/* How many rows there are, or -1 when a recordset that only goes forward cannot tell. */
static HRESULT count_rows(recordset *self, ADO_LONGPTR *out)
{
	HRESULT status = need_open(self);
	BOOL there;
	if (FAILED(status))
		return status;
	leave_out_removed(self);
	*out = -1;
	if (is_forward_only(self) && filter_group(self) == adFilterNone && !self->chosen)
		return S_OK;
	if (SUCCEEDED(status = recordset_reach(self, WHOLE, &there)))
		*out = self->view.count;
	return status;
}

static HRESULT WINAPI recordset_get_RecordCount(_ADORecordset *face, ADO_LONGPTR *out) { return out ? count_rows((recordset *)face, out) : E_POINTER; }

static HRESULT WINAPI recordset_putref_Source(_ADORecordset *face, IDispatch *what)
{
	recordset *const self = (recordset *)face;
	object *command;
	if (self->open)
		return fail(adErrObjectOpen);
	if (!is_command((IUnknown *)what, &command))
		return fail(adErrInvalidArgument);
	set_command(self, command);
	return S_OK;
}

static HRESULT WINAPI recordset_put_Source(_ADORecordset *face, BSTR source)
{
	recordset *const self = (recordset *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	set_command(self, NULL);
	return set_text(&self->source, source);
}

static HRESULT WINAPI recordset_get_Source(_ADORecordset *face, VARIANT *out)
{
	const recordset *const self = (recordset *)face;
	if (!out)
		return E_POINTER;
	V_VT(out) = VT_BSTR;
	return give_text(self->command ? command_words(self->command) : self->source, &V_BSTR(out));
}

/* changing rows */

/* Sets the values of a list of fields, or of one. */
static HRESULT set_values(recordset *self, const VARIANT *fields, const VARIANT *values)
{
	const SAFEARRAY *names = NULL, *given = NULL;
	HRESULT status = S_OK;
	int place;
	ULONG index;
	while (V_VT(fields) == (VT_BYREF | VT_VARIANT))
		fields = V_VARIANTREF(fields);
	while (V_VT(values) == (VT_BYREF | VT_VARIANT))
		values = V_VARIANTREF(values);
	if (V_VT(fields) & VT_ARRAY)
		names = V_VT(fields) & VT_BYREF ? *V_ARRAYREF(fields) : V_ARRAY(fields);
	if (V_VT(values) & VT_ARRAY)
		given = V_VT(values) & VT_BYREF ? *V_ARRAYREF(values) : V_ARRAY(values);
	if (!names)
		return FAILED(status = field_column(self, fields, &place)) ? status : field_set(self, place, values);
	if (!given || names->cbElements != sizeof(VARIANT) || given->cbElements != sizeof(VARIANT) || names->rgsabound[0].cElements != given->rgsabound[0].cElements)
		return fail(adErrInvalidArgument);
	for (index = 0; index < names->rgsabound[0].cElements && SUCCEEDED(status); ++index)
		if (SUCCEEDED(status = field_column(self, (const VARIANT *)names->pvData + index, &place)))
			status = field_set(self, place, (const VARIANT *)given->pvData + index);
	return status;
}

static HRESULT WINAPI recordset_AddNew(_ADORecordset *face, VARIANT fields, VARIANT values)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	record *made;
	BOOL there;
	if (FAILED(status))
		return status;
	if (self->lock == adLockReadOnly && !self->fabricated)
		return fail(adErrFeatureNotAvailable);
	if (!recordset_event(self, 11, adRsnAddNew, 1, S_OK))
		return fail(adErrOperationCancelled);
	/* The new row comes after all those that were read, also after the ones not in view yet. */
	while (self->seen < self->data->count && SUCCEEDED(status) && !by_bookmarks(self))
		status = recordset_reach(self, self->view.count, &there);
	if (FAILED(status))
		return status;
	if (!(made = table_append(self->data)) || !(self->kept = copy_values(made->now, self->data->column_count)) ||
		FAILED(view_add(self, self->data->count - 1)))
		return E_OUTOFMEMORY;
	self->seen = self->data->count;
	made->status = adRecNew;
	self->from = self->position;
	self->position = self->view.count - 1;
	self->gone = FALSE;
	self->edited = made;
	self->adding = TRUE;
	recordset_event(self, 12, adRsnAddNew, 1, S_OK);
	if (is_missing(&fields))
		return S_OK;
	if (SUCCEEDED(status = set_values(self, &fields, &values)))
		status = finish_edit(self);
	return status;
}

static HRESULT WINAPI recordset_CancelUpdate(_ADORecordset *face)
{
	const HRESULT status = need_open((recordset *)face);
	return FAILED(status) ? status : undo_edit((recordset *)face);
}

static HRESULT WINAPI recordset_Update(_ADORecordset *face, VARIANT fields, VARIANT values)
{
	recordset *const self = (recordset *)face;
	HRESULT status = need_open(self);
	if (SUCCEEDED(status) && !is_missing(&fields))
		status = set_values(self, &fields, &values);
	return FAILED(status) ? status : finish_edit(self);
}

static HRESULT delete_row(recordset *self, record *row)
{
	HRESULT status = S_OK;
	if (self->edited == row)
		undo_edit(self);
	if (row->removed)
		return S_OK;
	if (waits(self)) {
		/* One that was never written only goes away; the others wait for the batch. */
		take_out(self, row, row->status == adRecNew ? adRecCanceled : adRecDeleted);
		return S_OK;
	}
	if (SUCCEEDED(status = write_record(self, row, adRecDeleted, row->before ? row->before : row->now)))
		take_out(self, row, adRecDBDeleted);
	return status;
}

/* The rows a method is for: that it stands on, those in view, or all there are. */
static HRESULT for_rows(recordset *self, AffectEnum which, HRESULT (*what)(recordset *self, record *row))
{
	HRESULT status = S_OK, worst = S_OK;
	int index, count;
	BOOL there;
	if (which == adAffectCurrent) {
		record *const row = recordset_current(self);
		return row ? what(self, row) : fail(adErrNoCurrentRecord);
	}
	if (which != adAffectGroup && which != adAffectAll && which != adAffectAllChapters)
		return fail(adErrInvalidArgument);
	if (which == adAffectGroup && FAILED(status = recordset_reach(self, WHOLE, &there)))
		return status;
	count = which == adAffectGroup ? self->view.count : self->data->count;
	for (index = 0; index < count; ++index) {
		status = what(self, self->data->records[which == adAffectGroup ? self->view.order[index] : index]);
		if (FAILED(status))
			worst = status;
	}
	return worst;
}

static HRESULT WINAPI recordset_Delete(_ADORecordset *face, AffectEnum which)
{
	recordset *const self = (recordset *)face;
	HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	if (self->lock == adLockReadOnly && !self->fabricated)
		return fail(adErrFeatureNotAvailable);
	leave_out_removed(self);
	if (!recordset_event(self, 11, adRsnDelete, 1, S_OK))
		return fail(adErrOperationCancelled);
	status = for_rows(self, which, delete_row);
	leave_out_removed(self);
	recordset_event(self, 12, adRsnDelete, 1, status);
	return status;
}

static HRESULT write_waiting(recordset *self, record *row)
{
	const LONG as = row->status & (adRecNew | adRecModified | adRecDeleted);
	HRESULT status;
	if (!as)
		return S_OK;
	row->touched = TRUE;
	status = self->fabricated ? S_OK : write_record(self, row, as, row->before ? row->before : row->now);
	if (FAILED(status)) {
		row->status = as | (status == DB_E_CONCURRENCYVIOLATION ? adRecConcurrencyViolation : status == DB_E_INTEGRITYVIOLATION ? adRecIntegrityViolation : adRecInvalid);
		return status;
	}
	now_unchanged(self, row);
	if (as == adRecDeleted)
		row->status = adRecDBDeleted;
	return S_OK;
}

static HRESULT untouch(recordset *self, record *row)
{
	row->touched = FALSE;
	return S_OK;
}

static HRESULT WINAPI recordset_UpdateBatch(_ADORecordset *face, AffectEnum which)
{
	recordset *const self = (recordset *)face;
	HRESULT status = need_open(self);
	if (FAILED(status) || FAILED(status = finish_edit(self)))
		return status;
	if (!self->fabricated && !is_connected(self))
		return fail(adErrInvalidConnection);
	for_rows(self, adAffectAll, untouch);
	return for_rows(self, which, write_waiting);
}

static HRESULT take_back(recordset *self, record *row)
{
	const LONG as = row->status & (adRecNew | adRecModified | adRecDeleted);
	if (!as)
		return S_OK;
	row->touched = TRUE;
	if (as == adRecNew) {
		take_out(self, row, adRecCanceled);
		return S_OK;
	}
	if (row->before) {
		free_values(row->now, self->data->column_count);
		row->now = row->before;
		row->before = NULL;
	}
	row->removed = FALSE;
	row->status = adRecUnmodified;
	return S_OK;
}

static HRESULT WINAPI recordset_CancelBatch(_ADORecordset *face, AffectEnum which)
{
	recordset *const self = (recordset *)face;
	const record *row;
	HRESULT status = need_open(self);
	int index;
	if (FAILED(status))
		return status;
	undo_edit(self);
	row = recordset_current(self);
	for_rows(self, adAffectAll, untouch);
	if (FAILED(status = for_rows(self, which, take_back)) || FAILED(status = recordset_rebuild(self)))
		return status;
	/* Deleted rows are back; it stays on the one it was on if that is still there. */
	for (index = 0; row && index < self->view.count; ++index)
		if (self->data->records[self->view.order[index]] == row)
			self->position = index;
	return S_OK;
}

static HRESULT read_again(recordset *self, record *row)
{
	if (row->removed || row->status == adRecNew)
		return S_OK;
	row->touched = TRUE;
	return read_record(self, row);
}

static HRESULT WINAPI recordset_Resync(_ADORecordset *face, AffectEnum which, ResyncEnum values)
{
	recordset *const self = (recordset *)face;
	HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	if (!is_connected(self))
		return fail(adErrInvalidConnection);
	undo_edit(self);
	for_rows(self, adAffectAll, untouch);
	return for_rows(self, which, read_again);
}

static HRESULT WINAPI recordset_OldResync(_ADORecordset *face, AffectEnum which) { return recordset_Resync(face, which, adResyncAllValues); }

/* many values at once */

static HRESULT WINAPI recordset_GetRows(_ADORecordset *face, long rows, VARIANT start, VARIANT fields, VARIANT *out)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	const VARIANT *wanted = &fields;
	const SAFEARRAY *names = NULL;
	int *columns, count, place, index, last;
	SAFEARRAYBOUND bounds[2];
	SAFEARRAY *made;
	VARIANT *into;
	BOOL there;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (FAILED(status) || FAILED(status = start_place(self, &start, &place)))
		return status;
	if (FAILED(status = recordset_reach(self, max(place, 0), &there)))
		return status;
	if (!there || place < 0)
		return fail(adErrNoCurrentRecord);
	last = rows < 0 || rows > WHOLE - place ? WHOLE : place + rows;
	if (FAILED(status = recordset_reach(self, last - (last != WHOLE), &there)))
		return status;
	last = min(last, self->view.count);
	while (V_VT(wanted) == (VT_BYREF | VT_VARIANT))
		wanted = V_VARIANTREF(wanted);
	if (V_VT(wanted) & VT_ARRAY)
		names = V_VT(wanted) & VT_BYREF ? *V_ARRAYREF(wanted) : V_ARRAY(wanted);
	if (names && names->cbElements != sizeof(VARIANT))
		return fail(adErrInvalidArgument);
	count = names ? (int)names->rgsabound[0].cElements : is_missing(wanted) ? self->data->column_count : 1;
	if (!(columns = allocate(max(count, 1) * sizeof *columns)))
		return E_OUTOFMEMORY;
	for (index = 0; index < count && SUCCEEDED(status); ++index) {
		if (names)
			status = field_column(self, (const VARIANT *)names->pvData + index, columns + index);
		else if (is_missing(wanted))
			columns[index] = index;
		else
			status = field_column(self, wanted, columns);
	}
	if (SUCCEEDED(status)) {
		bounds[0].lLbound = bounds[1].lLbound = 0;
		bounds[0].cElements = count;
		bounds[1].cElements = last - place;
		if ((made = SafeArrayCreate(VT_VARIANT, 2, bounds))) {
			/* The values of a row lie next to each other. */
			SafeArrayAccessData(made, (void **)&into);
			for (; place < last; ++place)
				for (index = 0; index < count; ++index)
					VariantCopy(into++, self->data->records[self->view.order[place]]->now + columns[index]);
			SafeArrayUnaccessData(made);
			V_VT(out) = VT_ARRAY | VT_VARIANT;
			V_ARRAY(out) = made;
			status = go_to(self, last, adRsnMove);
		} else {
			status = E_OUTOFMEMORY;
		}
	}
	release_memory(columns);
	return status;
}

typedef struct {
	WCHAR *text;
	size_t length, room;
	BOOL failed;
} writer;

static void write_text(writer *into, const WCHAR *text, size_t length)
{
	if (into->length + length > into->room && !into->failed) {
		const size_t room = (into->length + length) * 2 + 256;
		WCHAR *const grown = allocate(room * sizeof *grown);
		if (grown) {
			CopyMemory(grown, into->text, into->length * sizeof *grown);
			release_memory(into->text);
			into->text = grown;
			into->room = room;
		} else {
			into->failed = TRUE;
		}
	}
	if (into->failed)
		return;
	CopyMemory(into->text + into->length, text, length * sizeof *text);
	into->length += length;
}

static HRESULT WINAPI recordset_GetString(_ADORecordset *face, StringFormatEnum format, long rows, BSTR between_columns, BSTR after_rows, BSTR nothing, BSTR *out)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	writer into = {0};
	BOOL there = TRUE;
	int place;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status))
		return status;
	if (!recordset_current(self))
		return fail(adErrNoCurrentRecord);
	for (place = self->position; (rows < 0 || rows-- > 0) && SUCCEEDED(status = recordset_reach(self, place, &there)) && there; ++place) {
		const record *const row = self->data->records[self->view.order[place]];
		int index;
		for (index = 0; index < self->data->column_count; ++index) {
			VARIANT text;
			VariantInit(&text);
			if (index)
				write_text(&into, between_columns ? between_columns : L"\t", between_columns ? SysStringLen(between_columns) : 1);
			if (V_VT(row->now + index) == VT_NULL)
				write_text(&into, nothing ? nothing : L"", SysStringLen(nothing));
			else if (SUCCEEDED(VariantChangeType(&text, row->now + index, 0, VT_BSTR)))
				write_text(&into, V_BSTR(&text), SysStringLen(V_BSTR(&text)));
			VariantClear(&text);
		}
		write_text(&into, after_rows ? after_rows : L"\r", after_rows ? SysStringLen(after_rows) : 1);
	}
	if (SUCCEEDED(status))
		status = go_to(self, place, adRsnMove);
	if (SUCCEEDED(status) && (into.failed || !(*out = SysAllocStringLen(into.text, (UINT)into.length))))
		status = E_OUTOFMEMORY;
	release_memory(into.text);
	return status;
}

/* moving about */

static HRESULT WINAPI recordset_Move(_ADORecordset *face, ADO_LONGPTR rows, VARIANT start)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	ADO_LONGPTR to;
	int place;
	if (FAILED(status) || FAILED(status = start_place(self, &start, &place)))
		return status;
	if (rows < 0 && is_forward_only(self))
		return fail(DB_E_CANTFETCHBACKWARDS);
	if (!self->gone && ((rows > 0 && place >= self->view.count && self->data->whole) || (rows < 0 && place < 0)))
		return fail(adErrNoCurrentRecord);
	/* The row that was deleted lay between the one before and the one it now stands for. */
	to = place + rows - (self->gone && rows > 0);
	return go_to(self, (int)max(min(to, WHOLE), BEFORE_FIRST), adRsnMove);
}

static HRESULT WINAPI recordset_MoveNext(_ADORecordset *face)
{
	recordset *const self = (recordset *)face;
	const HRESULT status = leave_row(self);
	if (FAILED(status))
		return status;
	if (!self->gone && self->position >= self->view.count)
		return fail(adErrNoCurrentRecord);
	return go_to(self, self->position + !self->gone, adRsnMoveNext);
}

static HRESULT WINAPI recordset_MovePrevious(_ADORecordset *face)
{
	recordset *const self = (recordset *)face;
	const HRESULT status = leave_row(self);
	if (FAILED(status))
		return status;
	if (is_forward_only(self))
		return fail(DB_E_CANTFETCHBACKWARDS);
	if (self->position < 0 || !self->view.count)
		return fail(adErrNoCurrentRecord);
	return go_to(self, self->position - 1, adRsnMovePrevious);
}

static HRESULT WINAPI recordset_MoveFirst(_ADORecordset *face)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	BOOL there;
	if (FAILED(status) || FAILED(status = recordset_reach(self, 0, &there)))
		return status;
	return there ? go_to(self, 0, adRsnMoveFirst) : fail(adErrNoCurrentRecord);
}

static HRESULT WINAPI recordset_MoveLast(_ADORecordset *face)
{
	recordset *const self = (recordset *)face;
	HRESULT status = leave_row(self);
	BOOL there;
	if (FAILED(status) || FAILED(status = recordset_reach(self, WHOLE, &there)))
		return status;
	return self->view.count ? go_to(self, self->view.count - 1, adRsnMoveLast) : fail(adErrNoCurrentRecord);
}

static HRESULT WINAPI recordset_get_AbsolutePage(_ADORecordset *face, PositionEnum_Param *out)
{
	const HRESULT status = recordset_get_AbsolutePosition(face, out);
	if (SUCCEEDED(status) && *out > 0)
		*out = (*out - 1) / ((recordset *)face)->page + 1;
	return status;
}

static HRESULT WINAPI recordset_put_AbsolutePage(_ADORecordset *face, PositionEnum_Param page)
{
	return recordset_put_AbsolutePosition(face, page > 0 ? (page - 1) * ((recordset *)face)->page + 1 : page);
}

static HRESULT WINAPI recordset_get_EditMode(_ADORecordset *face, EditModeEnum *out)
{
	const recordset *const self = (recordset *)face;
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	return give_number(self->gone ? adEditDelete : !self->edited ? adEditNone : self->adding ? adEditAdd : adEditInProgress, (LONG *)out);
}

/* choosing and sorting */

static HRESULT WINAPI recordset_get_Filter(_ADORecordset *face, VARIANT *out)
{
	const recordset *const self = (recordset *)face;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (V_VT(&self->filter) != VT_EMPTY)
		return VariantCopy(out, (VARIANT *)&self->filter);
	V_VT(out) = VT_I4;
	V_I4(out) = adFilterNone;
	return S_OK;
}

static HRESULT WINAPI recordset_put_Filter(_ADORecordset *face, VARIANT wanted)
{
	recordset *const self = (recordset *)face;
	criteria *chosen = NULL;
	VARIANT given;
	HRESULT status = leave_row(self);
	VariantInit(&given);
	if (FAILED(status) || FAILED(status = VariantCopyInd(&given, &wanted)))
		return status;
	if (V_VT(&given) == VT_BSTR) {
		const WCHAR *text = V_BSTR(&given);
		while (text && *text == ' ')
			++text;
		if (!text || !*text)
			VariantClear(&given);
		else
			status = criteria_parse(self->data, text, &chosen);
	} else if (V_VT(&given) == (VT_ARRAY | VT_VARIANT)) {
		status = SafeArrayGetDim(V_ARRAY(&given)) == 1 ? S_OK : fail(adErrInvalidArgument);
	} else if (V_VT(&given) != VT_EMPTY && (FAILED(VariantChangeType(&given, &given, 0, VT_I4)) || V_I4(&given) < adFilterNone ||
		V_I4(&given) > adFilterConflictingRecords)) {
		status = fail(adErrInvalidArgument);
	}
	if (FAILED(status)) {
		VariantClear(&given);
		return status;
	}
	criteria_free(self->chosen);
	self->chosen = chosen;
	VariantClear(&self->filter);
	self->filter = given;
	return recordset_rebuild(self);
}

static HRESULT WINAPI recordset_get_PageCount(_ADORecordset *face, ADO_LONGPTR *out)
{
	recordset *const self = (recordset *)face;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (SUCCEEDED(status = count_rows(self, out)) && *out > 0)
		*out = (*out + self->page - 1) / self->page;
	return status;
}

static HRESULT WINAPI recordset_get_PageSize(_ADORecordset *face, long *out) { return give_number(((recordset *)face)->page, out); }

static HRESULT WINAPI recordset_put_PageSize(_ADORecordset *face, long size)
{
	if (size < 1)
		return fail(adErrInvalidArgument);
	((recordset *)face)->page = size;
	return S_OK;
}

static HRESULT WINAPI recordset_get_Sort(_ADORecordset *face, BSTR *out) { return give_text(((recordset *)face)->sorting, out); }

static HRESULT WINAPI recordset_put_Sort(_ADORecordset *face, BSTR wanted)
{
	recordset *const self = (recordset *)face;
	sort_key keys[ARRAYSIZE(self->keys)];
	HRESULT status = leave_row(self);
	int count;
	if (FAILED(status))
		return status;
	if (is_forward_only(self))
		return fail(adErrFeatureNotAvailable);
	if (FAILED(status = parse_sorting(self->data, wanted ? wanted : L"", keys, ARRAYSIZE(keys), &count)) || FAILED(status = set_text(&self->sorting, wanted)))
		return status;
	CopyMemory(self->keys, keys, sizeof keys);
	self->key_count = count;
	return recordset_rebuild(self);
}

static HRESULT WINAPI recordset_get_Status(_ADORecordset *face, long *out)
{
	record *row;
	HRESULT status;
	if (!out)
		return E_POINTER;
	if (((recordset *)face)->gone)
		return give_number(adRecDeleted, out);
	if (FAILED(status = need_row((recordset *)face, &row)))
		return status;
	*out = row->status;
	return S_OK;
}

static HRESULT WINAPI recordset_get_State(_ADORecordset *face, LONG *out)
{
	return give_number(((recordset *)face)->open ? adStateOpen : adStateClosed, out);
}

static HRESULT WINAPI recordset_get_CursorLocation(_ADORecordset *face, CursorLocationEnum *out)
{
	return give_number(((recordset *)face)->location, (LONG *)out);
}

static HRESULT WINAPI recordset_put_CursorLocation(_ADORecordset *face, CursorLocationEnum location)
{
	recordset *const self = (recordset *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	if (location < adUseNone || location > adUseClient)
		return fail(adErrInvalidArgument);
	self->location = location;
	return S_OK;
}

static HRESULT WINAPI recordset_NextRecordset(_ADORecordset *face, VARIANT *affected, _ADORecordset **out)
{
	recordset *const self = (recordset *)face;
	execution *const from = self->results;
	recordset *made = NULL;
	IUnknown *rows = NULL;
	LONG count = -1;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!from)
		return S_OK;
	/* The provider gives the next result once the rows of this one are closed. */
	execution_add(from);
	recordset_reset(self);
	status = execution_next(from, &count, &rows);
	if (FAILED(status)) {
		provider_failed(self->active, status);
	} else if (status == S_OK && SUCCEEDED(status = recordset_new(self->active, &made))) {
		made->cursor = self->cursor;
		made->lock = self->lock;
		made->location = self->location;
		if (SUCCEEDED(status = recordset_take(made, rows, from)))
			*out = (_ADORecordset *)made;
		else
			object_drop(made);
	}
	if (affected) {
		VariantClear(affected);
		V_VT(affected) = VT_I4;
		V_I4(affected) = count;
	}
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	return FAILED(status) ? status : S_OK;
}

static HRESULT WINAPI recordset_Supports(_ADORecordset *face, CursorOptionEnum options, VARIANT_BOOL *out)
{
	const recordset *const self = (recordset *)face;
	const HRESULT status = need_open(self);
	LONG able = adFind | adHoldRecords | adNotify;
	if (FAILED(status))
		return status;
	if (!is_forward_only(self))
		able |= adMovePrevious | adBookmark | adApproxPosition;
	if (self->lock != adLockReadOnly || self->fabricated)
		able |= adAddNew | adDelete | adUpdate | (is_connected(self) ? adResync : 0);
	if (self->lock == adLockBatchOptimistic)
		able |= adUpdateBatch;
	return give_truth((options & able) == options, out);
}

static HRESULT WINAPI recordset_get_Collect(_ADORecordset *face, VARIANT index, VARIANT *out)
{
	recordset *const self = (recordset *)face;
	HRESULT status;
	int place;
	if (!out)
		return E_POINTER;
	return FAILED(status = field_column(self, &index, &place)) ? status : field_get(self, place, out);
}

static HRESULT WINAPI recordset_put_Collect(_ADORecordset *face, VARIANT index, VARIANT value)
{
	recordset *const self = (recordset *)face;
	HRESULT status;
	int place;
	return FAILED(status = field_column(self, &index, &place)) ? status : field_set(self, place, &value);
}

static HRESULT WINAPI recordset_get_MarshalOptions(_ADORecordset *face, MarshalOptionsEnum *out)
{
	return give_number(((recordset *)face)->marshal, (LONG *)out);
}

static HRESULT WINAPI recordset_put_MarshalOptions(_ADORecordset *face, MarshalOptionsEnum options)
{
	((recordset *)face)->marshal = options;
	return S_OK;
}

static HRESULT WINAPI recordset_Find(_ADORecordset *face, BSTR text, ADO_LONGPTR skip, SearchDirectionEnum direction, VARIANT start)
{
	recordset *const self = (recordset *)face;
	const int step = direction == adSearchBackward ? -1 : 1;
	criteria *wanted;
	HRESULT status = leave_row(self);
	BOOL there = TRUE;
	int place;
	if (FAILED(status) || FAILED(status = start_place(self, &start, &place)))
		return status;
	if (step < 0 && is_forward_only(self))
		return fail(DB_E_CANTFETCHBACKWARDS);
	if (place < 0 && is_missing(&start))
		return fail(adErrNoCurrentRecord);
	if (FAILED(status = criteria_parse(self->data, text ? text : L"", &wanted)))
		return status;
	place = (int)max(min(place + skip * step, WHOLE), BEFORE_FIRST);
	for (; place >= 0 && SUCCEEDED(status = recordset_reach(self, place, &there)) && there; place += step)
		if (criteria_match(wanted, self->data->records[self->view.order[place]]))
			break;
	criteria_free(wanted);
	return FAILED(status) ? status : go_to(self, place, adRsnMove);
}

static HRESULT WINAPI recordset_Cancel(_ADORecordset *face) { return S_OK; }

static HRESULT WINAPI recordset_get_DataSource(_ADORecordset *face, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return S_OK;
}

static HRESULT WINAPI recordset_putref_DataSource(_ADORecordset *face, IUnknown *source) { return source ? fail(adErrFeatureNotAvailable) : S_OK; }

static HRESULT WINAPI recordset_Save(_ADORecordset *face, VARIANT into, PersistFormatEnum format)
{
	recordset *const self = (recordset *)face;
	const VARIANT *where = &into;
	const WCHAR *path = self->path;
	IStream *stream = NULL;
	HRESULT status = leave_row(self);
	BOOL again = TRUE;
	if (FAILED(status))
		return status;
	while (V_VT(where) == (VT_BYREF | VT_VARIANT))
		where = V_VARIANTREF(where);
	if ((V_VT(where) == VT_DISPATCH || V_VT(where) == VT_UNKNOWN) && V_UNKNOWN(where)) {
		if (FAILED(IUnknown_QueryInterface(V_UNKNOWN(where), &IID_IStream, (void **)&stream)))
			return fail(adErrInvalidArgument);
	} else {
		if (!is_missing(where)) {
			if (V_VT(where) != VT_BSTR && V_VT(where) != (VT_BYREF | VT_BSTR))
				return fail(adErrInvalidArgument);
			path = V_VT(where) == VT_BSTR ? V_BSTR(where) : *V_BSTRREF(where);
			again = self->path && path && !lstrcmpiW(self->path, path);
		}
		if (!path || !*path)
			return fail(adErrInvalidArgument);
		/* The first time the file must not be there; after that it is written anew. */
		if (FAILED(status = open_file(path, TRUE, again, &stream)))
			return status;
	}
	status = save_recordset(self, stream);
	IStream_Release(stream);
	if (SUCCEEDED(status) && path && path != self->path && V_VT(where) != VT_DISPATCH && V_VT(where) != VT_UNKNOWN)
		set_text(&self->path, path);
	return status;
}

static HRESULT WINAPI recordset_OldSave(_ADORecordset *face, BSTR path, PersistFormatEnum format)
{
	VARIANT into;
	V_VT(&into) = path ? VT_BSTR : VT_EMPTY;
	V_BSTR(&into) = path;
	return recordset_Save(face, into, format);
}

static HRESULT WINAPI recordset_get_ActiveCommand(_ADORecordset *face, IDispatch **out)
{
	object *const command = ((recordset *)face)->command;
	if (!out)
		return E_POINTER;
	if (command)
		object_add(command);
	*out = (IDispatch *)command;
	return S_OK;
}

static HRESULT WINAPI recordset_put_StayInSync(_ADORecordset *face, VARIANT_BOOL stay)
{
	((recordset *)face)->stay = stay != VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI recordset_get_StayInSync(_ADORecordset *face, VARIANT_BOOL *out) { return give_truth(((recordset *)face)->stay, out); }

static HRESULT WINAPI recordset_get_DataMember(_ADORecordset *face, BSTR *out) { return give_text(((recordset *)face)->member, out); }

static HRESULT WINAPI recordset_put_DataMember(_ADORecordset *face, BSTR member) { return set_text(&((recordset *)face)->member, member); }

static HRESULT WINAPI recordset_CompareBookmarks(_ADORecordset *face, VARIANT one, VARIANT other, CompareEnum *out)
{
	recordset *const self = (recordset *)face;
	HRESULT status = need_open(self);
	int first, second;
	if (!out)
		return E_POINTER;
	if (FAILED(status))
		return status;
	if (FAILED(find_bookmark(self, &one, &first)) || FAILED(find_bookmark(self, &other, &second))) {
		SetErrorInfo(0, NULL);
		*out = adCompareNotComparable;
	} else {
		*out = first < second ? adCompareLessThan : first > second ? adCompareGreaterThan : adCompareEqual;
	}
	return S_OK;
}

static HRESULT WINAPI recordset_Clone(_ADORecordset *face, LockTypeEnum lock, _ADORecordset **out)
{
	recordset *const self = (recordset *)face;
	recordset *made;
	HRESULT status = need_open(self);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status))
		return status;
	if (is_forward_only(self))
		return fail(adErrFeatureNotAvailable);
	if (FAILED(status = recordset_new(self->active, &made)))
		return status;
	made->cursor = self->cursor;
	made->lock = lock == adLockReadOnly ? adLockReadOnly : self->lock;
	made->location = self->location;
	/* The rows are the same ones, so a change in one shows in the other. */
	made->fabricated = self->fabricated;
	made->source = copy_text(self->source);
	if ((made->command = self->command))
		object_add(made->command);
	table_add(self->data);
	if (FAILED(status = recordset_hold(made, self->data))) {
		object_drop(made);
		return status;
	}
	*out = (_ADORecordset *)made;
	return S_OK;
}

static HRESULT WINAPI recordset_OldClone(_ADORecordset *face, _ADORecordset **out) { return recordset_Clone(face, adLockUnspecified, out); }

/* An index is of a provider that opens tables without a command, and there is none. */
static HRESULT WINAPI recordset_Seek(_ADORecordset *face, VARIANT values, SeekEnum option) { return fail(adErrFeatureNotAvailable); }

static HRESULT WINAPI recordset_put_Index(_ADORecordset *face, BSTR index) { return index && *index ? fail(adErrFeatureNotAvailable) : S_OK; }

static HRESULT WINAPI recordset_get_Index(_ADORecordset *face, BSTR *out) { return give_text(NULL, out); }

static _RecordsetVtbl recordset_methods = {OBJECT_METHODS, recordset_get_Properties, recordset_get_AbsolutePosition, recordset_put_AbsolutePosition,
	recordset_putref_ActiveConnection, recordset_put_ActiveConnection, recordset_get_ActiveConnection, recordset_get_BOF, recordset_get_Bookmark,
	recordset_put_Bookmark, recordset_get_CacheSize, recordset_put_CacheSize, recordset_get_CursorType, recordset_put_CursorType, recordset_get_EOF,
	recordset_get_Fields, recordset_get_LockType, recordset_put_LockType, recordset_get_MaxRecords, recordset_put_MaxRecords,
	recordset_get_RecordCount, recordset_putref_Source, recordset_put_Source, recordset_get_Source, recordset_AddNew, recordset_CancelUpdate,
	recordset_Close, recordset_Delete, recordset_GetRows, recordset_Move, recordset_MoveNext, recordset_MovePrevious, recordset_MoveFirst,
	recordset_MoveLast, recordset_Open, recordset_Requery, recordset_OldResync, recordset_Update, recordset_get_AbsolutePage,
	recordset_put_AbsolutePage, recordset_get_EditMode, recordset_get_Filter, recordset_put_Filter, recordset_get_PageCount, recordset_get_PageSize,
	recordset_put_PageSize, recordset_get_Sort, recordset_put_Sort, recordset_get_Status, recordset_get_State, recordset_OldClone,
	recordset_UpdateBatch, recordset_CancelBatch, recordset_get_CursorLocation, recordset_put_CursorLocation, recordset_NextRecordset,
	recordset_Supports, recordset_get_Collect, recordset_put_Collect, recordset_get_MarshalOptions, recordset_put_MarshalOptions, recordset_Find,
	recordset_Cancel, recordset_get_DataSource, recordset_putref_DataSource, recordset_OldSave, recordset_get_ActiveCommand,
	recordset_put_StayInSync, recordset_get_StayInSync, recordset_GetString, recordset_get_DataMember, recordset_put_DataMember,
	recordset_CompareBookmarks, recordset_Clone, recordset_Resync, recordset_Seek, recordset_put_Index, recordset_get_Index, recordset_Save};

OTHER_DISPATCH(recordset, construction, ADORecordsetConstruction)

static HRESULT WINAPI construction_get_Rowset(ADORecordsetConstruction *face, IUnknown **out)
{
	const recordset *const self = CONTAINING_RECORD(face, recordset, construction);
	if (!out)
		return E_POINTER;
	if ((*out = self->data ? self->data->rows : NULL))
		IUnknown_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI construction_put_Rowset(ADORecordsetConstruction *face, IUnknown *rows)
{
	recordset *const self = CONTAINING_RECORD(face, recordset, construction);
	recordset_reset(self);
	return rows ? recordset_take(self, rows, NULL) : S_OK;
}

static HRESULT WINAPI construction_get_Chapter(ADORecordsetConstruction *face, ADO_LONGPTR *out) { return give_size(0, out); }

static HRESULT WINAPI construction_put_Chapter(ADORecordsetConstruction *face, ADO_LONGPTR chapter) { return chapter ? fail(adErrFeatureNotAvailable) : S_OK; }

static HRESULT WINAPI construction_get_RowPosition(ADORecordsetConstruction *face, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return S_OK;
}

static HRESULT WINAPI construction_put_RowPosition(ADORecordsetConstruction *face, IUnknown *position)
{
	return position ? fail(adErrFeatureNotAvailable) : S_OK;
}

static ADORecordsetConstructionVtbl construction_methods = {DISPATCH_METHODS(construction), construction_get_Rowset,
	construction_put_Rowset, construction_get_Chapter, construction_put_Chapter, construction_get_RowPosition, construction_put_RowPosition};

OTHER_FACE(recordset, points, IConnectionPointContainer)

static HRESULT WINAPI points_EnumConnectionPoints(IConnectionPointContainer *face, IEnumConnectionPoints **out)
{
	return sinks_points(&CONTAINING_RECORD(face, recordset, points)->listeners, face, RECORDSET_EVENTS, out);
}

static HRESULT WINAPI points_FindConnectionPoint(IConnectionPointContainer *face, REFIID riid, IConnectionPoint **out)
{
	return sinks_point(&CONTAINING_RECORD(face, recordset, points)->listeners, face, RECORDSET_EVENTS, riid, out);
}

static IConnectionPointContainerVtbl points_methods = {points_QueryInterface, points_AddRef, points_Release, points_EnumConnectionPoints,
	points_FindConnectionPoint};

static void recordset_end(object *base)
{
	recordset *const self = (recordset *)base;
	recordset_reset(self);
	sinks_end(&self->listeners);
	if (self->command)
		object_drop(self->command);
	if (self->active)
		object_drop(self->active);
	release_memory(self->source);
	release_memory(self->path);
	release_memory(self->member);
	release_memory(self);
}

static HRESULT recordset_more(object *base, REFIID riid, void **out)
{
	recordset *const self = (recordset *)base;
	*out = IsEqualGUID(riid, &IID_ADORecordsetConstruction) ? (void *)&self->construction : IsEqualGUID(riid, &IID_IConnectionPointContainer) ? (void *)&self->points : NULL;
	return S_OK;
}

static const kind recordset_kind = {"Recordset", {&IID__Recordset, &IID_Recordset21, &IID_Recordset20, &IID_Recordset15, &IID__ADO}, recordset_end,
	recordset_more, 0};

HRESULT recordset_new(connection *on, recordset **out)
{
	recordset *const self = allocate(sizeof *self);
	if (!(*out = self))
		return E_OUTOFMEMORY;
	object_start(&self->base, &recordset_methods, &recordset_kind, NULL);
	self->construction.lpVtbl = &construction_methods;
	self->points.lpVtbl = &points_methods;
	fields_start(&self->fields, &self->base);
	properties_start(&self->properties, &self->base);
	self->cursor = adOpenForwardOnly;
	self->lock = adLockReadOnly;
	self->location = on ? on->location : adUseServer;
	self->page = 10;
	self->cache = 1;
	self->options = -1;
	self->stay = TRUE;
	if ((self->active = on))
		object_add(on);
	return S_OK;
}

HRESULT recordset_create(IUnknown *outer, REFIID riid, void **out)
{
	recordset *self;
	HRESULT status = recordset_new(NULL, &self);
	if (FAILED(status))
		return status;
	status = object_query(self, riid, out);
	object_drop(self);
	return status;
}

BOOL is_recordset(IUnknown *what, recordset **out)
{
	object *known;
	*out = NULL;
	if (!what || FAILED(IUnknown_QueryInterface(what, &IID__Recordset, (void **)&known)))
		return FALSE;
	if ((void *)known->face.lpVtbl == (void *)&recordset_methods)
		*out = (recordset *)known;
	else
		IDispatch_Release(&known->face);
	return *out != NULL;
}

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: commands. */
#include "provider.h"

typedef struct {
	ICommandText text;
	ICommandProperties properties;
	ICommandPrepare preparer;
	ICommandWithParameters parameters;
	IAccessor accessors;
	IColumnsInfo columns_info;
	IConvertType converts;
	ISupportErrorInfo support;
	LONG references;
	session *owner;
	WCHAR *words;
	bag values;
	accessor_list bindings;
	declaration_list declared;
	/* The statement that was prepared, and the one that runs, for a thread that cancels it. */
	statement *prepared, *running;
	CRITICAL_SECTION lock;
} command;

static HRESULT command_query(command *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ICommand) || IsEqualGUID(riid, &IID_ICommandText) ? (void *)&self->text :
		IsEqualGUID(riid, &IID_ICommandProperties) ? (void *)&self->properties : IsEqualGUID(riid, &IID_ICommandPrepare) ? (void *)&self->preparer :
		IsEqualGUID(riid, &IID_ICommandWithParameters) ? (void *)&self->parameters : IsEqualGUID(riid, &IID_IAccessor) ? (void *)&self->accessors :
		IsEqualGUID(riid, &IID_IColumnsInfo) ? (void *)&self->columns_info : IsEqualGUID(riid, &IID_IConvertType) ? (void *)&self->converts :
		IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG command_add(command *self) { return InterlockedIncrement(&self->references); }

static ULONG command_drop(command *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	statement_drop(self->prepared);
	clear_declarations(&self->declared);
	accessor_clear(&self->bindings);
	bag_end(&self->values);
	release_memory(self->words);
	session_drop(self->owner);
	DeleteCriticalSection(&self->lock);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

FACE(command, text, ICommandText)
FACE(command, properties, ICommandProperties)
FACE(command, preparer, ICommandPrepare)
FACE(command, parameters, ICommandWithParameters)
FACE(command, accessors, IAccessor)
FACE(command, columns_info, IColumnsInfo)
FACE(command, converts, IConvertType)
FACE(command, support, ISupportErrorInfo)

static HRESULT WINAPI text_Cancel(ICommandText *face)
{
	command *const self = CONTAINING_RECORD(face, command, text);
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->running && !SQL_SUCCEEDED(SQLCancel(self->running->handle)))
		status = DB_E_CANTCANCEL;
	LeaveCriticalSection(&self->lock);
	return status;
}

static void set_running(command *self, statement *which)
{
	EnterCriticalSection(&self->lock);
	self->running = which;
	LeaveCriticalSection(&self->lock);
}

/* What the properties ask of the statement; one a driver does not have stays as it is. */
static void set_attributes(const command *self, const statement *into)
{
	const LONG seconds = bag_number(&self->values, &DBPROPSET_ROWSET, DBPROP_COMMANDTIMEOUT, 0);
	const LONG most = bag_number(&self->values, &DBPROPSET_ROWSET, DBPROP_MAXROWS, 0);
	SQLSetStmtAttrW(into->handle, SQL_ATTR_QUERY_TIMEOUT, (SQLPOINTER)(LONG_PTR)seconds, 0);
	if (most)
		SQLSetStmtAttrW(into->handle, SQL_ATTR_MAX_ROWS, (SQLPOINTER)(LONG_PTR)most, 0);
}

/* The prepared statement when no result of it is in use any more, or a new one. */
static HRESULT statement_to_run(command *self, statement **out)
{
	HRESULT status;
	if (self->prepared && self->prepared->references == 1) {
		SQLFreeStmt(self->prepared->handle, SQL_CLOSE);
		self->prepared->finished = FALSE;
		statement_add(*out = self->prepared);
		return S_OK;
	}
	if (SUCCEEDED(status = create_statement(self->owner, out)))
		set_attributes(self, *out);
	return status;
}

static HRESULT WINAPI text_Execute(ICommandText *face, IUnknown *outer, REFIID riid, DBPARAMS *parameters, DBROWCOUNT *affected, IUnknown **out)
{
	command *const self = CONTAINING_RECORD(face, command, text);
	const BOOL rows_wanted = out && !IsEqualGUID(riid, &IID_NULL);
	const DB_UPARAMS sets = parameters && parameters->pData && parameters->cParamSets ? parameters->cParamSets : 1;
	const accessor *given = NULL;
	DBROWCOUNT total = 0;
	DBLENGTH row_size = 0;
	statement *from;
	HRESULT status;
	DB_UPARAMS set;
	if (out)
		*out = NULL;
	if (affected)
		*affected = DB_COUNTUNAVAILABLE;
	if (outer)
		return DB_E_NOAGGREGATION;
	if (!self->words)
		return DB_E_NOCOMMAND;
	if (parameters && parameters->pData) {
		DBCOUNTITEM index;
		if (!(given = accessor_find(&self->bindings, parameters->hAccessor)))
			return DB_E_BADACCESSORHANDLE;
		if (!(given->flags & DBACCESSOR_PARAMETERDATA))
			return DB_E_BADACCESSORTYPE;
		/* Sets of parameters follow one another, each as long as its accessor reaches. */
		for (index = 0; index < given->count; ++index) {
			const DBBINDING *const each = given->bindings + index;
			row_size = max(row_size, each->dwPart & DBPART_VALUE ? each->obValue + (each->wType & DBTYPE_BYREF ? sizeof(void *) : each->cbMaxLen) : 0);
			row_size = max(row_size, each->dwPart & DBPART_LENGTH ? each->obLength + sizeof(DBLENGTH) : 0);
			row_size = max(row_size, each->dwPart & DBPART_STATUS ? each->obStatus + sizeof(DBSTATUS) : 0);
		}
		row_size = (row_size + 7) & ~(DBLENGTH)7;
		if (sets > 1 && rows_wanted && !IsEqualGUID(riid, &IID_IMultipleResults))
			return DB_E_MULTIPLESTORAGE;
	}
	if (FAILED(status = statement_to_run(self, &from)))
		return status;
	for (set = 0; set < sets && SUCCEEDED(status); ++set) {
		SQLRETURN result;
		SQLLEN count = -1;
		if (set) {
			while (statement_more(from))
				;
			SQLFreeStmt(from->handle, SQL_CLOSE);
			from->finished = FALSE;
		}
		if (FAILED(status = bind_parameters(from, &self->declared, given, given ? (BYTE *)parameters->pData + set * row_size : NULL)))
			break;
		set_running(self, from);
		result = statement_run(from, from == self->prepared ? NULL : self->words);
		set_running(self, NULL);
		/* A command that changes no row answers so. */
		if (result == SQL_NO_DATA) {
			count = 0;
		} else if (!SQL_SUCCEEDED(result)) {
			status = fail(SQL_HANDLE_STMT, from->handle, &IID_ICommand);
			break;
		} else {
			SQLRowCount(from->handle, &count);
		}
		total = count < 0 || total < 0 ? DB_COUNTUNAVAILABLE : total + count;
		statement_outputs(from);
	}
	if (SUCCEEDED(status) && affected)
		*affected = total;
	if (SUCCEEDED(status) && rows_wanted)
		status = IsEqualGUID(riid, &IID_IMultipleResults) ? create_results(self->owner, (IUnknown *)&self->text, from, &self->values, riid, out) :
			statement_rowset(self->owner, (IUnknown *)&self->text, from, &self->values, riid, out);
	if (FAILED(status))
		from->caller_data = NULL;
	statement_drop(from);
	return status;
}

static HRESULT WINAPI text_GetDBSession(ICommandText *face, REFIID riid, IUnknown **out)
{
	return session_query(CONTAINING_RECORD(face, command, text)->owner, riid, (void **)out);
}

static HRESULT WINAPI text_GetCommandText(ICommandText *face, GUID *dialect, LPOLESTR *out)
{
	const command *const self = CONTAINING_RECORD(face, command, text);
	const BOOL other = dialect && !IsEqualGUID(dialect, &DBGUID_DEFAULT) && !IsEqualGUID(dialect, &DBGUID_SQL);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!self->words)
		return DB_E_NOCOMMAND;
	if (!(*out = CoTaskMemAlloc((lstrlenW(self->words) + 1) * sizeof(WCHAR))))
		return E_OUTOFMEMORY;
	lstrcpyW(*out, self->words);
	if (dialect)
		*dialect = DBGUID_DEFAULT;
	return other ? DB_S_DIALECTIGNORED : S_OK;
}

static HRESULT WINAPI preparer_Unprepare(ICommandPrepare *face)
{
	command *const self = CONTAINING_RECORD(face, command, preparer);
	statement_drop(self->prepared);
	self->prepared = NULL;
	return S_OK;
}

static HRESULT WINAPI text_SetCommandText(ICommandText *face, REFGUID dialect, LPCOLESTR text)
{
	command *const self = CONTAINING_RECORD(face, command, text);
	if (!IsEqualGUID(dialect, &DBGUID_DEFAULT) && !IsEqualGUID(dialect, &DBGUID_SQL))
		return DB_E_DIALECTNOTSUPPORTED;
	preparer_Unprepare(&self->preparer);
	release_memory(self->words);
	self->words = text && *text ? copy_text(text) : NULL;
	return text && *text && !self->words ? E_OUTOFMEMORY : S_OK;
}

static ICommandTextVtbl text_methods = {text_QueryInterface, text_AddRef, text_Release, text_Cancel, text_Execute, text_GetDBSession, text_GetCommandText,
	text_SetCommandText};

static HRESULT WINAPI properties_GetProperties(ICommandProperties *face, const ULONG count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out)
{
	return bag_get(&CONTAINING_RECORD(face, command, properties)->values, count, sets, out_count, out, NULL, NULL);
}

static HRESULT WINAPI properties_SetProperties(ICommandProperties *face, ULONG count, DBPROPSET *sets)
{
	return bag_set(&CONTAINING_RECORD(face, command, properties)->values, count, sets);
}

static ICommandPropertiesVtbl properties_methods = {properties_QueryInterface, properties_AddRef, properties_Release, properties_GetProperties,
	properties_SetProperties};

static HRESULT WINAPI preparer_Prepare(ICommandPrepare *face, ULONG expected)
{
	command *const self = CONTAINING_RECORD(face, command, preparer);
	statement *made;
	HRESULT status;
	if (!self->words)
		return DB_E_NOCOMMAND;
	if (self->prepared)
		return S_OK;
	if (FAILED(status = create_statement(self->owner, &made)))
		return status;
	set_attributes(self, made);
	if (SQL_SUCCEEDED(SQLPrepareW(made->handle, self->words, SQL_NTS))) {
		self->prepared = made;
		return S_OK;
	}
	status = fail(SQL_HANDLE_STMT, made->handle, &IID_ICommandPrepare);
	statement_drop(made);
	return status;
}

static ICommandPrepareVtbl preparer_methods = {preparer_QueryInterface, preparer_AddRef, preparer_Release, preparer_Prepare, preparer_Unprepare};

static HRESULT WINAPI parameters_GetParameterInfo(ICommandWithParameters *face, DB_UPARAMS *count, DBPARAMINFO **out, OLECHAR **names)
{
	command *const self = CONTAINING_RECORD(face, command, parameters);
	HRESULT status;
	if (!count || !out)
		return E_INVALIDARG;
	*count = 0;
	*out = NULL;
	if (names)
		*names = NULL;
	if (self->prepared && FAILED(status = derive_parameters(&self->declared, self->prepared)))
		return status;
	if (!self->declared.count && !self->prepared)
		return self->words ? DB_E_NOTPREPARED : DB_E_NOCOMMAND;
	return describe_parameters(&self->declared, count, out, names);
}

static HRESULT WINAPI parameters_MapParameterNames(ICommandWithParameters *face, DB_UPARAMS count, const OLECHAR *names[], DB_LPARAMS ordinals[])
{
	const command *const self = CONTAINING_RECORD(face, command, parameters);
	DB_UPARAMS each, good = 0;
	int index;
	if (count && (!names || !ordinals))
		return E_INVALIDARG;
	for (each = 0; each < count; ++each) {
		ordinals[each] = 0;
		for (index = 0; index < self->declared.count && !ordinals[each]; ++index)
			if (self->declared.items[index].name && names[each] && !lstrcmpiW(self->declared.items[index].name, names[each]))
				ordinals[each] = index + 1;
		good += ordinals[each] != 0;
	}
	return good == count ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}

static HRESULT WINAPI parameters_SetParameterInfo(ICommandWithParameters *face, DB_UPARAMS count, const DB_UPARAMS *ordinals, const DBPARAMBINDINFO *infos)
{
	return declare_parameters(&CONTAINING_RECORD(face, command, parameters)->declared, count, ordinals, infos);
}

static ICommandWithParametersVtbl parameters_methods = {parameters_QueryInterface, parameters_AddRef, parameters_Release, parameters_GetParameterInfo,
	parameters_MapParameterNames, parameters_SetParameterInfo};

static HRESULT WINAPI accessors_AddRefAccessor(IAccessor *face, HACCESSOR handle, DBREFCOUNT *count)
{
	return accessor_add(&CONTAINING_RECORD(face, command, accessors)->bindings, handle, count);
}

static HRESULT WINAPI accessors_CreateAccessor(IAccessor *face, DBACCESSORFLAGS flags, DBCOUNTITEM count, const DBBINDING *bindings, DBLENGTH size,
	HACCESSOR *out, DBBINDSTATUS *states)
{
	return accessor_make(&CONTAINING_RECORD(face, command, accessors)->bindings, flags, count, bindings, out, states);
}

static HRESULT WINAPI accessors_GetBindings(IAccessor *face, HACCESSOR handle, DBACCESSORFLAGS *flags, DBCOUNTITEM *count, DBBINDING **out)
{
	return accessor_bindings(&CONTAINING_RECORD(face, command, accessors)->bindings, handle, flags, count, out);
}

static HRESULT WINAPI accessors_ReleaseAccessor(IAccessor *face, HACCESSOR handle, DBREFCOUNT *count)
{
	return accessor_release(&CONTAINING_RECORD(face, command, accessors)->bindings, handle, count);
}

static IAccessorVtbl accessors_methods = {accessors_QueryInterface, accessors_AddRef, accessors_Release, accessors_AddRefAccessor, accessors_CreateAccessor,
	accessors_GetBindings, accessors_ReleaseAccessor};

/* The columns a prepared command will have. */
static HRESULT columns_of(const command *self, column **columns, int *count)
{
	*columns = NULL;
	*count = 0;
	return !self->words ? DB_E_NOCOMMAND : !self->prepared ? DB_E_NOTPREPARED : read_columns(self->prepared, columns, count);
}

static HRESULT WINAPI columns_info_GetColumnInfo(IColumnsInfo *face, DBORDINAL *count, DBCOLUMNINFO **out, OLECHAR **texts)
{
	column *columns;
	int amount;
	HRESULT status = columns_of(CONTAINING_RECORD(face, command, columns_info), &columns, &amount);
	if (SUCCEEDED(status))
		status = column_info(columns, amount, count, out, texts);
	free_columns(columns, amount);
	return status;
}

static HRESULT WINAPI columns_info_MapColumnIDs(IColumnsInfo *face, DBORDINAL count, const DBID *ids, DBORDINAL *out)
{
	column *columns;
	int amount;
	HRESULT status = columns_of(CONTAINING_RECORD(face, command, columns_info), &columns, &amount);
	if (SUCCEEDED(status))
		status = map_columns(columns, amount, count, ids, out);
	free_columns(columns, amount);
	return status;
}

static IColumnsInfoVtbl columns_info_methods = {columns_info_QueryInterface, columns_info_AddRef, columns_info_Release, columns_info_GetColumnInfo,
	columns_info_MapColumnIDs};

static HRESULT WINAPI converts_CanConvert(IConvertType *face, DBTYPE from, DBTYPE to, DBCONVERTFLAGS flags) { return can_convert(from, to); }

static IConvertTypeVtbl converts_methods = {converts_QueryInterface, converts_AddRef, converts_Release, converts_CanConvert};

static HRESULT WINAPI support_Interface(ISupportErrorInfo *face, REFIID riid) { return S_OK; }

static ISupportErrorInfoVtbl support_methods = {support_QueryInterface, support_AddRef, support_Release, support_Interface};

HRESULT create_command(session *owner, REFIID riid, IUnknown **out)
{
	command *const self = allocate(sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	self->text.lpVtbl = &text_methods;
	self->properties.lpVtbl = &properties_methods;
	self->preparer.lpVtbl = &preparer_methods;
	self->parameters.lpVtbl = &parameters_methods;
	self->accessors.lpVtbl = &accessors_methods;
	self->columns_info.lpVtbl = &columns_info_methods;
	self->converts.lpVtbl = &converts_methods;
	self->support.lpVtbl = &support_methods;
	self->references = 1;
	self->owner = owner;
	session_add(owner);
	InitializeCriticalSection(&self->lock);
	InterlockedIncrement(&objects);
	status = bag_start(&self->values, rowset_properties, rowset_property_count);
	if (SUCCEEDED(status))
		status = command_query(self, riid, (void **)out);
	command_drop(self);
	return status;
}

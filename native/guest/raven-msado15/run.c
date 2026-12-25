/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: commands of OLE DB with their arguments, and the results they give one after the other. */
#include "ado.h"

/* The arguments of a command lie in one block, a slot for each. */
typedef struct {
	VARIANT value;
	DBSTATUS status;
	DBLENGTH length;
} slot;

struct execution {
	LONG references;
	IMultipleResults *results;
	IUnknown *command;
	slot *slots;
	argument *arguments;
	int count;
};

void execution_add(execution *self) { InterlockedIncrement(&self->references); }

/* What comes out of a procedure is there after its last result. */
static void hand_out(execution *self)
{
	int index;
	for (index = 0; index < self->count; ++index) {
		argument *const each = self->arguments + index;
		if (each->direction == adParamInput || each->direction == adParamUnknown || !each->out)
			continue;
		VariantClear(each->out);
		if (self->slots[index].status == DBSTATUS_S_OK || self->slots[index].status == DBSTATUS_S_TRUNCATED)
			VariantCopy(each->out, &self->slots[index].value);
		else
			V_VT(each->out) = VT_NULL;
	}
}

void execution_drop(execution *self)
{
	int index;
	if (!self || InterlockedDecrement(&self->references))
		return;
	if (self->results)
		IMultipleResults_Release(self->results);
	if (self->command)
		IUnknown_Release(self->command);
	hand_out(self);
	for (index = 0; index < self->count; ++index) {
		VariantClear(&self->slots[index].value);
		if (self->arguments[index].keeper)
			object_drop(self->arguments[index].keeper);
	}
	release_memory(self->slots);
	release_memory(self->arguments);
	release_memory(self);
}

/* Types ADO tells apart by how long their values may be are one type of OLE DB. */
DBTYPE bound_type(DataTypeEnum type)
{
	switch ((int)type) {
	case adVarChar: case adLongVarChar:
		return DBTYPE_STR;
	case adVarWChar: case adLongVarWChar: case adBSTR:
		return DBTYPE_WSTR;
	case adVarBinary: case adLongVarBinary:
		return DBTYPE_BYTES;
	}
	return (DBTYPE)type;
}

static const WCHAR *type_name(DataTypeEnum type, BOOL is_long)
{
	switch ((int)type) {
	case adTinyInt: return L"DBTYPE_I1";
	case adSmallInt: return L"DBTYPE_I2";
	case adInteger: return L"DBTYPE_I4";
	case adBigInt: return L"DBTYPE_I8";
	case adUnsignedTinyInt: return L"DBTYPE_UI1";
	case adUnsignedSmallInt: return L"DBTYPE_UI2";
	case adUnsignedInt: return L"DBTYPE_UI4";
	case adUnsignedBigInt: return L"DBTYPE_UI8";
	case adSingle: return L"DBTYPE_R4";
	case adDouble: return L"DBTYPE_R8";
	case adCurrency: return L"DBTYPE_CY";
	case adDecimal: return L"DBTYPE_DECIMAL";
	case adNumeric: case adVarNumeric: return L"DBTYPE_NUMERIC";
	case adBoolean: return L"DBTYPE_BOOL";
	case adError: return L"DBTYPE_ERROR";
	case adGUID: return L"DBTYPE_GUID";
	case adDate: return L"DBTYPE_DATE";
	case adDBDate: return L"DBTYPE_DBDATE";
	case adDBTime: return L"DBTYPE_DBTIME";
	case adDBTimeStamp: return L"DBTYPE_DBTIMESTAMP";
	case adFileTime: return L"DBTYPE_FILETIME";
	case adBSTR: case adVarWChar: return is_long ? L"DBTYPE_WLONGVARCHAR" : L"DBTYPE_WVARCHAR";
	case adWChar: return L"DBTYPE_WCHAR";
	case adLongVarWChar: return L"DBTYPE_WLONGVARCHAR";
	case adChar: return L"DBTYPE_CHAR";
	case adVarChar: return is_long ? L"DBTYPE_LONGVARCHAR" : L"DBTYPE_VARCHAR";
	case adLongVarChar: return L"DBTYPE_LONGVARCHAR";
	case adBinary: return L"DBTYPE_BINARY";
	case adVarBinary: return is_long ? L"DBTYPE_LONGVARBINARY" : L"DBTYPE_VARBINARY";
	case adLongVarBinary: return L"DBTYPE_LONGVARBINARY";
	}
	return L"DBTYPE_VARIANT";
}

/* Tells the command the types of the arguments and binds them all as variants. */
static HRESULT bind_arguments(ICommandText *command, execution *self, HACCESSOR *accessor, IAccessor **accessors)
{
	ICommandWithParameters *describer;
	DBPARAMBINDINFO *const infos = allocate(self->count * sizeof *infos);
	DB_UPARAMS *const ordinals = allocate(self->count * sizeof *ordinals);
	DBBINDING *const bindings = allocate(self->count * sizeof *bindings);
	HRESULT status = infos && ordinals && bindings ? S_OK : E_OUTOFMEMORY;
	int index;
	for (index = 0; SUCCEEDED(status) && index < self->count; ++index) {
		const argument *const each = self->arguments + index;
		const BOOL in = each->direction == adParamInput || each->direction == adParamInputOutput || each->direction == adParamUnknown;
		const BOOL back = each->direction == adParamOutput || each->direction == adParamInputOutput || each->direction == adParamReturnValue;
		ordinals[index] = index + 1;
		infos[index].pwszDataSourceType = (WCHAR *)type_name(each->type, each->is_long);
		infos[index].pwszName = (WCHAR *)each->name;
		infos[index].ulParamSize = each->size > 0 ? (DBLENGTH)each->size : ~(DBLENGTH)0;
		infos[index].dwFlags = (in ? DBPARAMFLAGS_ISINPUT : 0) | (back ? DBPARAMFLAGS_ISOUTPUT : 0) | DBPARAMFLAGS_ISNULLABLE | (each->is_long ? DBPARAMFLAGS_ISLONG : 0);
		infos[index].bPrecision = each->precision;
		infos[index].bScale = each->scale;
		bindings[index].iOrdinal = index + 1;
		bindings[index].obValue = index * sizeof(slot) + offsetof(slot, value);
		bindings[index].obStatus = index * sizeof(slot) + offsetof(slot, status);
		bindings[index].obLength = index * sizeof(slot) + offsetof(slot, length);
		bindings[index].dwPart = DBPART_VALUE | DBPART_STATUS | DBPART_LENGTH;
		bindings[index].eParamIO = (in ? DBPARAMIO_INPUT : 0) | (back ? DBPARAMIO_OUTPUT : 0);
		bindings[index].cbMaxLen = sizeof(VARIANT);
		bindings[index].wType = DBTYPE_VARIANT;
		if (in && each->value && V_VT(each->value) != VT_NULL && V_VT(each->value) != VT_EMPTY) {
			status = V_VT(each->value) & VT_BYREF ? VariantCopyInd(&self->slots[index].value, (VARIANT *)each->value) :
				VariantCopy(&self->slots[index].value, (VARIANT *)each->value);
			self->slots[index].status = DBSTATUS_S_OK;
		} else {
			self->slots[index].status = !in || (each->value && V_VT(each->value) == VT_NULL) ? DBSTATUS_S_ISNULL : DBSTATUS_S_DEFAULT;
		}
		self->slots[index].length = sizeof(VARIANT);
	}
	if (SUCCEEDED(status) && SUCCEEDED(ICommandText_QueryInterface(command, &IID_ICommandWithParameters, (void **)&describer))) {
		status = ICommandWithParameters_SetParameterInfo(describer, self->count, ordinals, infos);
		ICommandWithParameters_Release(describer);
	}
	if (SUCCEEDED(status) && SUCCEEDED(status = ICommandText_QueryInterface(command, &IID_IAccessor, (void **)accessors)))
		status = IAccessor_CreateAccessor(*accessors, DBACCESSOR_PARAMETERDATA, self->count, bindings, self->count * sizeof(slot), accessor, NULL);
	release_memory(infos);
	release_memory(ordinals);
	release_memory(bindings);
	return status;
}

static void set_command_property(DBPROP *into, DBPROPID id, VARTYPE type, LONG number)
{
	ZeroMemory(into, sizeof *into);
	into->dwPropertyID = id;
	into->dwOptions = DBPROPOPTIONS_OPTIONAL;
	V_VT(&into->vValue) = type;
	if (type == VT_BOOL)
		V_BOOL(&into->vValue) = number ? VARIANT_TRUE : VARIANT_FALSE;
	else
		V_I4(&into->vValue) = number;
}

static HRESULT make_command(connection *on, const request *what, ICommandText **out)
{
	ICommandProperties *properties;
	IDBCreateCommand *maker;
	HRESULT status;
	if (what->command && *what->command) {
		*out = *what->command;
		ICommandText_AddRef(*out);
		return S_OK;
	}
	if (FAILED(status = IUnknown_QueryInterface(on->session, &IID_IDBCreateCommand, (void **)&maker)))
		return fail(adErrFeatureNotAvailable);
	status = IDBCreateCommand_CreateCommand(maker, NULL, &IID_ICommandText, (IUnknown **)out);
	IDBCreateCommand_Release(maker);
	if (FAILED(status))
		return status;
	if (SUCCEEDED(ICommandText_QueryInterface(*out, &IID_ICommandProperties, (void **)&properties))) {
		DBPROP props[2];
		DBPROPSET set = {props, 1, DBPROPSET_ROWSET};
		set_command_property(props, DBPROP_COMMANDTIMEOUT, VT_I4, what->timeout);
		if (what->most)
			set_command_property(props + set.cProperties++, DBPROP_MAXROWS, VT_I4, what->most);
		ICommandProperties_SetProperties(properties, 1, &set);
		ICommandProperties_Release(properties);
	}
	if (what->properties)
		properties_apply(what->properties, (IUnknown *)*out);
	status = ICommandText_SetCommandText(*out, &DBGUID_DEFAULT, what->text);
	if (SUCCEEDED(status) && what->prepared) {
		ICommandPrepare *preparer;
		if (SUCCEEDED(ICommandText_QueryInterface(*out, &IID_ICommandPrepare, (void **)&preparer))) {
			status = ICommandPrepare_Prepare(preparer, 0);
			ICommandPrepare_Release(preparer);
		}
	}
	if (FAILED(status)) {
		ICommandText_Release(*out);
		return status;
	}
	if (what->command) {
		*what->command = *out;
		ICommandText_AddRef(*out);
	}
	return S_OK;
}

HRESULT run_request(connection *on, const request *what, LONG *affected, IUnknown **rows, execution **out)
{
	execution *const self = allocate(sizeof *self);
	IAccessor *accessors = NULL;
	HACCESSOR accessor = 0;
	DBROWCOUNT count = DB_COUNTUNAVAILABLE;
	ICommandText *command = NULL;
	DBPARAMS parameters = {0};
	HRESULT status;
	int index;
	*affected = -1;
	*rows = NULL;
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->references = 1;
	SetErrorInfo(0, NULL);
	status = make_command(on, what, &command);
	if (SUCCEEDED(status) && what->count) {
		self->slots = allocate(what->count * sizeof *self->slots);
		self->arguments = allocate(what->count * sizeof *self->arguments);
		if (self->slots && self->arguments) {
			CopyMemory(self->arguments, what->arguments, what->count * sizeof *self->arguments);
			self->count = what->count;
			for (index = 0; index < self->count; ++index)
				if (self->arguments[index].keeper)
					object_add(self->arguments[index].keeper);
			status = bind_arguments(command, self, &accessor, &accessors);
			parameters.pData = self->slots;
			parameters.cParamSets = 1;
			parameters.hAccessor = accessor;
		} else {
			status = E_OUTOFMEMORY;
		}
	}
	if (SUCCEEDED(status)) {
		DBPARAMS *const given = what->count ? &parameters : NULL;
		if (what->no_rows) {
			status = ICommandText_Execute(command, NULL, &IID_NULL, given, &count, NULL);
		} else {
			status = ICommandText_Execute(command, NULL, &IID_IMultipleResults, given, &count, (IUnknown **)&self->results);
			if (status == E_NOINTERFACE || status == DB_E_MULTIPLESTORAGE)
				status = ICommandText_Execute(command, NULL, &IID_IRowset, given, &count, rows);
		}
	}
	if (accessors) {
		if (accessor)
			IAccessor_ReleaseAccessor(accessors, accessor, NULL);
		IAccessor_Release(accessors);
	}
	self->command = (IUnknown *)command;
	if (FAILED(status)) {
		for (index = 0; index < self->count; ++index)
			self->arguments[index].out = NULL;
		execution_drop(self);
		return provider_failed(on, status);
	}
	*affected = count == DB_COUNTUNAVAILABLE ? -1 : (LONG)count;
	if (self->results && FAILED(status = execution_next(self, affected, rows))) {
		execution_drop(self);
		return provider_failed(on, status);
	}
	*out = self;
	return S_OK;
}

HRESULT execution_next(execution *self, LONG *affected, IUnknown **rows)
{
	DBROWCOUNT count = DB_COUNTUNAVAILABLE;
	HRESULT status;
	*rows = NULL;
	*affected = -1;
	if (!self || !self->results)
		return DB_S_NORESULT;
	status = IMultipleResults_GetResult(self->results, NULL, DBRESULTFLAG_DEFAULT, &IID_IRowset, &count, rows);
	*affected = count == DB_COUNTUNAVAILABLE ? -1 : (LONG)count;
	return status;
}

static BOOL starts_with_verb(const WCHAR *text)
{
	static const WCHAR *const verbs[] = {
		L"SELECT", L"INSERT", L"UPDATE", L"DELETE", L"EXEC", L"EXECUTE", L"CREATE", L"DROP", L"ALTER", L"WITH", L"SHAPE", L"TRANSFORM", L"PARAMETERS",
		L"BEGIN", L"DECLARE", L"SET", L"USE", L"GRANT", L"REVOKE", L"TRUNCATE", L"MERGE", L"CALL", L"SHOW", L"PRAGMA", L"REPLACE", L"VALUES", L"COMMIT", L"ROLLBACK",
	};
	int index, length;
	while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n' || *text == '(')
		++text;
	if (*text == '{' || *text == '-' || *text == '/' || *text == '?')
		return TRUE;
	for (length = 0; IsCharAlphaW(text[length]); ++length)
		;
	for (index = 0; index < (int)ARRAYSIZE(verbs); ++index)
		if (length == lstrlenW(verbs[index]) &&
			CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, text, length, verbs[index], length) == CSTR_EQUAL)
			return TRUE;
	return FALSE;
}

WCHAR *statement_text(const WCHAR *text, LONG options, BOOL table_first, BOOL returns, int count)
{
	static const WCHAR all[] = L"SELECT * FROM ";
	const LONG type = options == -1 ? adCmdUnknown : options & (adCmdText | adCmdTable | adCmdStoredProc | adCmdUnknown | adCmdFile | adCmdTableDirect);
	const int length = lstrlenW(text);
	WCHAR *made, *at;
	int index;
	if (type == adCmdText || ((!type || type == adCmdUnknown) && starts_with_verb(text)))
		return copy_text(text);
	if (!(made = allocate((length + 32 + count * 3) * sizeof(WCHAR))))
		return NULL;
	if (type == adCmdTable || type == adCmdTableDirect || (type != adCmdStoredProc && table_first)) {
		lstrcatW(lstrcpyW(made, all), text);
		return made;
	}
	lstrcatW(lstrcpyW(made, returns ? L"{ ? = call " : L"{ call "), text);
	at = made + lstrlenW(made);
	for (index = returns; index < count; ++index) {
		lstrcpyW(at, index == returns ? L" (?" : L", ?");
		at += lstrlenW(at);
	}
	lstrcpyW(at, count > returns ? L") }" : L" }");
	return made;
}

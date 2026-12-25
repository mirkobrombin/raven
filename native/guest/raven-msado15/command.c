/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Command and its Parameters. */
#include "ado.h"

typedef struct {
	object base;
	WCHAR *name;
	DataTypeEnum type;
	ParameterDirectionEnum direction;
	ADO_LONGPTR size;
	LONG attributes;
	BYTE precision, scale;
	BOOL adding;
	VARIANT value;
	collection properties;
} parameter;

typedef struct {
	object base;
	ADOCommandConstruction construction;
	collection parameters, properties;
	connection *active;
	WCHAR *text, *name, *dialect;
	LONG timeout;
	CommandTypeEnum type;
	BOOL prepared, by_name;
	/* The command of the provider a prepared one keeps, and with how many arguments it was prepared. */
	ICommandText *ready;
	int ready_count;
	/* The provider was asked for the parameters of the procedure. */
	BOOL asked;
} command;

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

static HRESULT give_object(void *from, void **out)
{
	if (!out)
		return E_POINTER;
	if ((*out = from))
		object_add(from);
	return S_OK;
}

/* the parameter */

static void parameter_end(object *base)
{
	parameter *const self = (parameter *)base;
	collection_clear(&self->properties);
	VariantClear(&self->value);
	release_memory(self->name);
	release_memory(self);
}

static const WCHAR *parameter_called(const object *base) { return ((const parameter *)base)->name; }

static const kind parameter_kind = {"Parameter", {&IID__Parameter, &IID__ADO}, parameter_end, NULL, -1, parameter_called};

static HRESULT WINAPI parameter_get_Properties(_ADOParameter *face, ADOProperties **out)
{
	return give_object(&((parameter *)face)->properties, (void **)out);
}

static HRESULT WINAPI parameter_get_Name(_ADOParameter *face, BSTR *out) { return give_text(((parameter *)face)->name, out); }

static HRESULT WINAPI parameter_put_Name(_ADOParameter *face, BSTR name) { return set_text(&((parameter *)face)->name, name); }

static HRESULT WINAPI parameter_get_Value(_ADOParameter *face, VARIANT *out)
{
	if (!out)
		return E_POINTER;
	VariantInit(out);
	return VariantCopy(out, &((parameter *)face)->value);
}

static HRESULT WINAPI parameter_put_Value(_ADOParameter *face, VARIANT value)
{
	parameter *const self = (parameter *)face;
	column as = {0};
	VARIANT fitted;
	HRESULT status;
	as.type = self->type;
	self->adding = FALSE;
	if (self->type == adEmpty || V_VT(&value) == VT_EMPTY) {
		VariantInit(&fitted);
		status = VariantCopyInd(&fitted, &value);
	} else {
		status = fit_value(&as, &value, &fitted);
	}
	if (FAILED(status))
		return status;
	VariantClear(&self->value);
	self->value = fitted;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Type(_ADOParameter *face, DataTypeEnum *out) { return give_number(((parameter *)face)->type, (LONG *)out); }

static HRESULT WINAPI parameter_put_Type(_ADOParameter *face, DataTypeEnum type)
{
	((parameter *)face)->type = type;
	return S_OK;
}

static HRESULT WINAPI parameter_put_Direction(_ADOParameter *face, ParameterDirectionEnum direction)
{
	if (direction < adParamUnknown || direction > adParamReturnValue)
		return fail(adErrInvalidArgument);
	((parameter *)face)->direction = direction;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Direction(_ADOParameter *face, ParameterDirectionEnum *out)
{
	return give_number(((parameter *)face)->direction, (LONG *)out);
}

static HRESULT WINAPI parameter_put_Precision(_ADOParameter *face, BYTE precision)
{
	((parameter *)face)->precision = precision;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Precision(_ADOParameter *face, BYTE *out)
{
	if (!out)
		return E_POINTER;
	*out = ((parameter *)face)->precision;
	return S_OK;
}

static HRESULT WINAPI parameter_put_NumericScale(_ADOParameter *face, BYTE scale)
{
	((parameter *)face)->scale = scale;
	return S_OK;
}

static HRESULT WINAPI parameter_get_NumericScale(_ADOParameter *face, BYTE *out)
{
	if (!out)
		return E_POINTER;
	*out = ((parameter *)face)->scale;
	return S_OK;
}

static HRESULT WINAPI parameter_put_Size(_ADOParameter *face, ADO_LONGPTR size)
{
	((parameter *)face)->size = size;
	return S_OK;
}

static HRESULT WINAPI parameter_get_Size(_ADOParameter *face, ADO_LONGPTR *out)
{
	if (!out)
		return E_POINTER;
	*out = ((parameter *)face)->size;
	return S_OK;
}

HRESULT append_piece(VARIANT *into, const VARIANT *piece, BOOL bytes)
{
	VARIANT given, joined;
	HRESULT status;
	VariantInit(&given);
	VariantInit(&joined);
	if (FAILED(status = VariantCopyInd(&given, (VARIANT *)piece)))
		return status;
	if (V_VT(&given) != (bytes ? VT_ARRAY | VT_UI1 : VT_BSTR) && FAILED(VariantChangeType(&given, &given, 0, bytes ? VT_ARRAY | VT_UI1 : VT_BSTR))) {
		VariantClear(&given);
		return fail(adErrDataConversion);
	}
	if (V_VT(into) == VT_NULL || V_VT(into) == VT_EMPTY) {
		VariantClear(into);
		*into = given;
		return S_OK;
	}
	if (bytes) {
		const ULONG before = V_ARRAY(into)->rgsabound[0].cElements, more = V_ARRAY(&given)->rgsabound[0].cElements;
		V_VT(&joined) = VT_ARRAY | VT_UI1;
		if ((V_ARRAY(&joined) = SafeArrayCreateVector(VT_UI1, 0, before + more))) {
			CopyMemory(V_ARRAY(&joined)->pvData, V_ARRAY(into)->pvData, before);
			CopyMemory((BYTE *)V_ARRAY(&joined)->pvData + before, V_ARRAY(&given)->pvData, more);
		}
	} else {
		const UINT before = SysStringLen(V_BSTR(into)), more = SysStringLen(V_BSTR(&given));
		V_VT(&joined) = VT_BSTR;
		if ((V_BSTR(&joined) = SysAllocStringLen(NULL, before + more))) {
			CopyMemory(V_BSTR(&joined), V_BSTR(into), before * sizeof(WCHAR));
			CopyMemory(V_BSTR(&joined) + before, V_BSTR(&given), more * sizeof(WCHAR));
		}
	}
	VariantClear(&given);
	if (!V_BYREF(&joined))
		return E_OUTOFMEMORY;
	VariantClear(into);
	*into = joined;
	return S_OK;
}

static HRESULT WINAPI parameter_AppendChunk(_ADOParameter *face, VARIANT piece)
{
	parameter *const self = (parameter *)face;
	const BOOL bytes = self->type == adLongVarBinary || self->type == adVarBinary || self->type == adBinary;
	if (!self->adding)
		VariantClear(&self->value);
	self->adding = TRUE;
	return append_piece(&self->value, &piece, bytes);
}

static HRESULT WINAPI parameter_get_Attributes(_ADOParameter *face, LONG *out) { return give_number(((parameter *)face)->attributes, out); }

static HRESULT WINAPI parameter_put_Attributes(_ADOParameter *face, LONG attributes)
{
	((parameter *)face)->attributes = attributes;
	return S_OK;
}

static _ParameterVtbl parameter_methods = {OBJECT_METHODS, parameter_get_Properties, parameter_get_Name, parameter_put_Name, parameter_get_Value,
	parameter_put_Value, parameter_get_Type, parameter_put_Type, parameter_put_Direction, parameter_get_Direction, parameter_put_Precision,
	parameter_get_Precision, parameter_put_NumericScale, parameter_get_NumericScale, parameter_put_Size, parameter_get_Size, parameter_AppendChunk,
	parameter_get_Attributes, parameter_put_Attributes};

static parameter *parameter_new(const WCHAR *name, DataTypeEnum type, ParameterDirectionEnum direction, ADO_LONGPTR size)
{
	parameter *const self = allocate(sizeof *self);
	if (!self)
		return NULL;
	object_start(&self->base, &parameter_methods, &parameter_kind, NULL);
	properties_start(&self->properties, &self->base);
	self->type = type;
	self->direction = direction;
	self->size = size;
	self->attributes = adParamSigned;
	if (set_text(&self->name, name) == S_OK)
		return self;
	object_drop(self);
	return NULL;
}

HRESULT parameter_create(IUnknown *outer, REFIID riid, void **out)
{
	parameter *const self = parameter_new(NULL, adEmpty, adParamInput, 0);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	status = object_query(self, riid, out);
	object_drop(self);
	return status;
}

/* the parameters */

static void forget_ready(command *self)
{
	if (self->ready)
		ICommandText_Release(self->ready);
	self->ready = NULL;
}

/* Asks the provider which parameters the command has. */
static HRESULT ask_parameters(command *self)
{
	const BOOL called = self->type == adCmdStoredProc;
	ICommandWithParameters *describer = NULL;
	IDBCreateCommand *maker = NULL;
	ICommandPrepare *preparer;
	ICommandText *asked = NULL;
	DBPARAMINFO *infos = NULL;
	OLECHAR *names = NULL;
	DB_UPARAMS count = 0, index;
	WCHAR *words;
	HRESULT status;
	if (!self->active || !connection_is_open(self->active))
		return fail(adErrInvalidConnection);
	if (!(words = statement_text(self->text ? self->text : L"", self->type, FALSE, FALSE, 0)))
		return E_OUTOFMEMORY;
	if (SUCCEEDED(status = IUnknown_QueryInterface(self->active->session, &IID_IDBCreateCommand, (void **)&maker))) {
		status = IDBCreateCommand_CreateCommand(maker, NULL, &IID_ICommandText, (IUnknown **)&asked);
		IDBCreateCommand_Release(maker);
	}
	if (SUCCEEDED(status) && SUCCEEDED(status = ICommandText_SetCommandText(asked, &DBGUID_DEFAULT, words)) &&
		SUCCEEDED(ICommandText_QueryInterface(asked, &IID_ICommandPrepare, (void **)&preparer))) {
		status = ICommandPrepare_Prepare(preparer, 1);
		ICommandPrepare_Release(preparer);
	}
	if (SUCCEEDED(status) && SUCCEEDED(status = ICommandText_QueryInterface(asked, &IID_ICommandWithParameters, (void **)&describer))) {
		status = ICommandWithParameters_GetParameterInfo(describer, &count, &infos, &names);
		ICommandWithParameters_Release(describer);
	}
	if (asked)
		ICommandText_Release(asked);
	release_memory(words);
	if (FAILED(status))
		return provider_failed(self->active, status);
	collection_clear(&self->parameters);
	for (index = 0; index < count; ++index) {
		const DBPARAMINFO *const info = infos + index;
		const BOOL in = (info->dwFlags & DBPARAMFLAGS_ISINPUT) != 0, back = (info->dwFlags & DBPARAMFLAGS_ISOUTPUT) != 0;
		WCHAR numbered[24];
		parameter *made;
		wsprintfW(numbered, L"Param%u", (unsigned)index + 1);
		made = parameter_new(info->pwszName ? info->pwszName : numbered, (DataTypeEnum)info->wType,
			back ? in ? adParamInputOutput : called && !index && info->pwszName && !lstrcmpiW(info->pwszName, L"RETURN_VALUE") ? adParamReturnValue : adParamOutput :
				adParamInput, (ADO_LONGPTR)info->ulParamSize);
		if (!made || FAILED(collection_add(&self->parameters, &made->base))) {
			if (made)
				object_drop(made);
			status = E_OUTOFMEMORY;
			break;
		}
		if (info->wType == DBTYPE_STR)
			made->type = adVarChar;
		else if (info->wType == DBTYPE_WSTR)
			made->type = adVarWChar;
		else if (info->wType == DBTYPE_BYTES)
			made->type = adVarBinary;
		made->precision = info->bPrecision;
		made->scale = info->bScale;
	}
	CoTaskMemFree(infos);
	CoTaskMemFree(names);
	return status;
}

/* The parameters of a procedure that nobody described are those the provider knows. */
static command *with_parameters(void *face)
{
	command *const self = CONTAINING_RECORD(face, command, parameters);
	if (!self->parameters.count && !self->asked && self->type == adCmdStoredProc && self->active && connection_is_open(self->active)) {
		self->asked = TRUE;
		if (FAILED(ask_parameters(self)))
			SetErrorInfo(0, NULL);
	}
	return self;
}

static const kind parameters_kind = {"Parameters", {&IID_Parameters, &IID__ADODynaCollection, &IID__ADOCollection}, NULL, NULL, 1};

static HRESULT WINAPI parameters_get_Count(ADOParameters *face, long *out)
{
	with_parameters(face);
	return collection_get_Count(face, out);
}

static HRESULT WINAPI parameters_NewEnum(ADOParameters *face, IUnknown **out)
{
	with_parameters(face);
	return collection_NewEnum(face, out);
}

static HRESULT WINAPI parameters_Refresh(ADOParameters *face)
{
	command *const self = CONTAINING_RECORD(face, command, parameters);
	forget_ready(self);
	return ask_parameters(self);
}

static HRESULT WINAPI parameters_Append(ADOParameters *face, IDispatch *what)
{
	command *const self = CONTAINING_RECORD(face, command, parameters);
	parameter *known;
	int index;
	if (!what || FAILED(IDispatch_QueryInterface(what, &IID__Parameter, (void **)&known)))
		return fail(adErrInvalidArgument);
	if ((void *)known->base.face.lpVtbl != (void *)&parameter_methods) {
		IDispatch_Release(&known->base.face);
		return fail(adErrInvalidArgument);
	}
	for (index = 0; index < self->parameters.count; ++index)
		if (self->parameters.items[index] == &known->base) {
			object_drop(known);
			return fail(adErrObjectInCollection);
		}
	forget_ready(self);
	if (FAILED(collection_add(&self->parameters, &known->base))) {
		object_drop(known);
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

static HRESULT WINAPI parameters_Delete(ADOParameters *face, VARIANT index)
{
	command *const self = with_parameters(face);
	const int place = collection_find(&self->parameters, &index);
	if (place < 0)
		return fail(adErrItemNotFound);
	forget_ready(self);
	collection_remove(&self->parameters, place);
	return S_OK;
}

static HRESULT WINAPI parameters_get_Item(ADOParameters *face, VARIANT index, _ADOParameter **out)
{
	return collection_item(&with_parameters(face)->parameters, &index, (void **)out);
}

static ParametersVtbl parameters_methods = {OBJECT_METHODS, parameters_get_Count, parameters_NewEnum, parameters_Refresh, parameters_Append,
	parameters_Delete, parameters_get_Item};

/* the command */

static void command_end(object *base)
{
	command *const self = (command *)base;
	forget_ready(self);
	collection_clear(&self->parameters);
	collection_clear(&self->properties);
	if (self->active)
		object_drop(self->active);
	release_memory(self->text);
	release_memory(self->name);
	release_memory(self->dialect);
	release_memory(self);
}

static HRESULT command_more(object *base, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ADOCommandConstruction))
		*out = &((command *)base)->construction;
	return S_OK;
}

static const kind command_kind = {"Command", {&IID__Command, &IID_Command25, &IID_Command15, &IID__ADO}, command_end, command_more, 0};

static HRESULT WINAPI command_get_Properties(_ADOCommand *face, ADOProperties **out)
{
	command *const self = (command *)face;
	if (!self->properties.count && self->active && connection_is_open(self->active)) {
		const DBPROPIDSET sets[] = {{NULL, 0, DBPROPSET_ROWSETALL}};
		IDBProperties *describer;
		if (SUCCEEDED(IDBInitialize_QueryInterface(self->active->source, &IID_IDBProperties, (void **)&describer))) {
			properties_fill(&self->properties, describer, NULL, sets, ARRAYSIZE(sets));
			IDBProperties_Release(describer);
		}
	}
	return give_object(&self->properties, (void **)out);
}

static HRESULT WINAPI command_get_ActiveConnection(_ADOCommand *face, _ADOConnection **out)
{
	return give_object(((command *)face)->active, (void **)out);
}

static HRESULT use_connection(command *self, const VARIANT *from)
{
	connection *known = NULL;
	HRESULT status = S_OK;
	if (V_VT(from) != VT_EMPTY && V_VT(from) != VT_NULL && FAILED(status = connection_of(from, &known)))
		return status;
	if (known != self->active) {
		forget_ready(self);
		collection_clear(&self->properties);
		self->asked = FALSE;
	}
	if (self->active)
		object_drop(self->active);
	self->active = known;
	return S_OK;
}

static HRESULT WINAPI command_putref_ActiveConnection(_ADOCommand *face, _ADOConnection *what)
{
	VARIANT from;
	V_VT(&from) = VT_DISPATCH;
	V_DISPATCH(&from) = (IDispatch *)what;
	return use_connection((command *)face, &from);
}

static HRESULT WINAPI command_put_ActiveConnection(_ADOCommand *face, VARIANT what) { return use_connection((command *)face, &what); }

static HRESULT WINAPI command_get_CommandText(_ADOCommand *face, BSTR *out) { return give_text(((command *)face)->text, out); }

static HRESULT WINAPI command_put_CommandText(_ADOCommand *face, BSTR text)
{
	command *const self = (command *)face;
	forget_ready(self);
	self->asked = FALSE;
	return set_text(&self->text, text);
}

static HRESULT WINAPI command_get_CommandTimeout(_ADOCommand *face, LONG *out) { return give_number(((command *)face)->timeout, out); }

static HRESULT WINAPI command_put_CommandTimeout(_ADOCommand *face, LONG seconds)
{
	command *const self = (command *)face;
	if (seconds < 0)
		return fail(adErrInvalidArgument);
	if (seconds != self->timeout)
		forget_ready(self);
	self->timeout = seconds;
	return S_OK;
}

static HRESULT WINAPI command_get_Prepared(_ADOCommand *face, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = ((command *)face)->prepared ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI command_put_Prepared(_ADOCommand *face, VARIANT_BOOL prepared)
{
	command *const self = (command *)face;
	forget_ready(self);
	self->prepared = prepared != VARIANT_FALSE;
	return S_OK;
}

static DataTypeEnum type_of_value(const VARIANT *value)
{
	switch (V_VT(value)) {
	case VT_BSTR: case VT_EMPTY: case VT_NULL:
		return adVarWChar;
	case VT_DATE:
		return adDBTimeStamp;
	case VT_ARRAY | VT_UI1:
		return adVarBinary;
	case VT_INT:
		return adInteger;
	case VT_UINT:
		return adUnsignedInt;
	}
	return (DataTypeEnum)V_VT(value);
}

/* Fills the arguments; values given with the execution win over those of the parameters. */
static HRESULT collect_arguments(command *self, SAFEARRAY *given, argument **out, int *count, VARIANT **loose)
{
	const int amount = given && SafeArrayGetDim(given) == 1 && given->cbElements == sizeof(VARIANT) ? (int)given->rgsabound[0].cElements : 0;
	const VARIANT *const values = amount ? given->pvData : NULL;
	const int total = max(self->parameters.count, amount);
	int index, taken = 0;
	*count = total;
	*out = NULL;
	*loose = NULL;
	if (!total)
		return S_OK;
	if (!(*out = allocate(total * sizeof **out)) || !(*loose = allocate(total * sizeof **loose)))
		return E_OUTOFMEMORY;
	for (index = 0; index < total; ++index) {
		argument *const into = *out + index;
		parameter *const from = index < self->parameters.count ? (parameter *)self->parameters.items[index] : NULL;
		const BOOL in = !from || from->direction != adParamOutput;
		into->direction = adParamInput;
		if (from) {
			if (from->type == adEmpty && V_VT(&from->value) == VT_EMPTY)
				return fail(adErrInvalidParamInfo);
			into->name = from->name && *from->name ? from->name : NULL;
			into->type = from->type ? from->type : type_of_value(&from->value);
			into->direction = from->direction;
			into->size = from->size;
			into->precision = from->precision;
			into->scale = from->scale;
			into->is_long = (from->attributes & adParamLong) != 0;
			into->value = &from->value;
			into->out = &from->value;
			into->keeper = &from->base;
		}
		if (in && !(from && from->direction == adParamReturnValue) && taken < amount) {
			const VARIANT *const value = values + taken++;
			if (is_missing(value))
				continue;
			VariantCopyInd(*loose + index, (VARIANT *)value);
			into->value = *loose + index;
			if (!from)
				into->type = type_of_value(into->value);
		}
		if (!into->value)
			return fail(adErrInvalidParamInfo);
		/* What has no limit is as long as its value. */
		if (into->size <= 0 && V_VT(into->value) == VT_BSTR)
			into->size = max(SysStringLen(V_BSTR(into->value)), 1);
		else if (into->size <= 0 && V_VT(into->value) == (VT_ARRAY | VT_UI1))
			into->size = max(V_ARRAY(into->value)->rgsabound[0].cElements, 1);
	}
	return S_OK;
}

static HRESULT run(command *self, SAFEARRAY *given, LONG options, LONG most, BOOL no_rows, LONG *affected, IUnknown **rows, execution **from)
{
	const LONG type = options == -1 || !(options & (adCmdText | adCmdTable | adCmdStoredProc | adCmdUnknown | adCmdFile | adCmdTableDirect)) ? self->type : options;
	request what = {0};
	VARIANT *loose = NULL;
	WCHAR *words = NULL;
	BOOL returns, back = FALSE;
	HRESULT status;
	int index;
	*rows = NULL;
	*from = NULL;
	*affected = -1;
	if (!self->active)
		return fail(adErrInvalidConnection);
	if (!connection_is_open(self->active))
		return fail(adErrObjectClosed);
	if (!self->text || !*self->text)
		return provider_failed(self->active, fail(DB_E_NOCOMMAND));
	if (SUCCEEDED(status = collect_arguments(self, given, &what.arguments, &what.count, &loose))) {
		returns = what.count && what.arguments[0].direction == adParamReturnValue;
		if (!(words = statement_text(self->text, type, FALSE, returns, what.count)))
			status = E_OUTOFMEMORY;
	}
	for (index = 0; index < what.count && what.arguments; ++index)
		back |= what.arguments[index].direction != adParamInput && what.arguments[index].direction != adParamUnknown;
	if (SUCCEEDED(status)) {
		what.text = words;
		what.timeout = self->timeout;
		what.most = most;
		what.prepared = self->prepared;
		what.properties = &self->properties;
		what.no_rows = no_rows && !back;
		if (self->ready && self->ready_count != what.count)
			forget_ready(self);
		self->ready_count = what.count;
		if (self->prepared)
			what.command = &self->ready;
		collection_clear(&self->active->errors);
		status = run_request(self->active, &what, affected, rows, from);
		if (status == DB_E_OBJECTOPEN && self->ready) {
			/* Rows of the last time are still open on the command that is kept. */
			forget_ready(self);
			status = run_request(self->active, &what, affected, rows, from);
		}
	}
	/* What a procedure gives back is there once all its results were passed. */
	while (SUCCEEDED(status) && back && !*rows) {
		LONG count;
		if (execution_next(*from, &count, rows) != S_OK) {
			execution_drop(*from);
			*from = NULL;
			break;
		}
	}
	free_values(loose, what.count);
	release_memory(what.arguments);
	release_memory(words);
	return status;
}

HRESULT command_run(object *base, LONG options, LONG most, BOOL no_rows, LONG *affected, IUnknown **rows, execution **from)
{
	return run((command *)base, NULL, options, most, no_rows, affected, rows, from);
}

static HRESULT WINAPI command_Execute(_ADOCommand *face, VARIANT *affected, VARIANT *parameters, long options, _ADORecordset **out)
{
	command *const self = (command *)face;
	SAFEARRAY *given = NULL, *own = NULL;
	recordset *made = NULL;
	execution *from = NULL;
	IUnknown *rows = NULL;
	HRESULT status = S_OK;
	LONG count = -1;
	if (out)
		*out = NULL;
	if (parameters && !is_missing(parameters)) {
		const VARIANT *values = parameters;
		while (V_VT(values) == (VT_BYREF | VT_VARIANT))
			values = V_VARIANTREF(values);
		if (V_VT(values) & VT_ARRAY) {
			given = V_VT(values) & VT_BYREF ? *V_ARRAYREF(values) : V_ARRAY(values);
		} else if ((given = own = SafeArrayCreateVector(VT_VARIANT, 0, 1))) {
			/* One value that is no list is the only one of the list. */
			status = VariantCopyInd(own->pvData, (VARIANT *)values);
		}
	}
	if (SUCCEEDED(status) && self->active) {
		BSTR text = text_of(self->text);
		if (!will_execute(self->active, &text, &options, &self->base))
			status = fail(adErrOperationCancelled);
		else if (text && self->text && lstrcmpW(text, self->text))
			status = command_put_CommandText(face, text);
		SysFreeString(text);
	}
	if (SUCCEEDED(status))
		status = run(self, given, options, 0, !out || (options != -1 && options & adExecuteNoRecords), &count, &rows, &from);
	if (own)
		SafeArrayDestroy(own);
	if (SUCCEEDED(status) && affected) {
		VariantClear(affected);
		V_VT(affected) = VT_I4;
		V_I4(affected) = count;
	}
	if (SUCCEEDED(status) && out && SUCCEEDED(status = recordset_new(self->active, &made))) {
		object_add(made->command = &self->base);
		made->lock = adLockReadOnly;
		if (SUCCEEDED(status = recordset_take(made, rows, from))) {
			*out = (_ADORecordset *)made;
		} else {
			object_drop(made);
			made = NULL;
		}
	}
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	connection_event(self->active, 5, count, status, &self->base, made);
	return status;
}

static HRESULT WINAPI command_CreateParameter(_ADOCommand *face, BSTR name, DataTypeEnum type, ParameterDirectionEnum direction, ADO_LONGPTR size, VARIANT value,
	_ADOParameter **out)
{
	parameter *made;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(made = parameter_new(name, type, direction, size)))
		return E_OUTOFMEMORY;
	if (!is_missing(&value) && FAILED(status = parameter_put_Value((_ADOParameter *)made, value))) {
		object_drop(made);
		return status;
	}
	*out = (_ADOParameter *)made;
	return S_OK;
}

static HRESULT WINAPI command_get_Parameters(_ADOCommand *face, ADOParameters **out) { return give_object(&((command *)face)->parameters, (void **)out); }

static HRESULT WINAPI command_put_CommandType(_ADOCommand *face, CommandTypeEnum type)
{
	command *const self = (command *)face;
	forget_ready(self);
	self->asked = FALSE;
	self->type = type;
	return S_OK;
}

static HRESULT WINAPI command_get_CommandType(_ADOCommand *face, CommandTypeEnum *out) { return give_number(((command *)face)->type, (LONG *)out); }

static HRESULT WINAPI command_get_Name(_ADOCommand *face, BSTR *out) { return give_text(((command *)face)->name, out); }

static HRESULT WINAPI command_put_Name(_ADOCommand *face, BSTR name) { return set_text(&((command *)face)->name, name); }

static HRESULT WINAPI command_get_State(_ADOCommand *face, LONG *out) { return give_number(adStateClosed, out); }

static HRESULT WINAPI command_Cancel(_ADOCommand *face) { return S_OK; }

static HRESULT WINAPI command_putref_CommandStream(_ADOCommand *face, IUnknown *stream) { return fail(adErrFeatureNotAvailable); }

static HRESULT WINAPI command_get_CommandStream(_ADOCommand *face, VARIANT *out)
{
	if (!out)
		return E_POINTER;
	V_VT(out) = VT_EMPTY;
	return S_OK;
}

static HRESULT WINAPI command_put_Dialect(_ADOCommand *face, BSTR dialect) { return set_text(&((command *)face)->dialect, dialect); }

static HRESULT WINAPI command_get_Dialect(_ADOCommand *face, BSTR *out)
{
	const command *const self = (command *)face;
	return give_text(self->dialect ? self->dialect : L"{C8B521FB-5CF3-11CE-ADE5-00AA0044773D}", out);
}

static HRESULT WINAPI command_put_NamedParameters(_ADOCommand *face, VARIANT_BOOL by_name)
{
	((command *)face)->by_name = by_name != VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI command_get_NamedParameters(_ADOCommand *face, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = ((command *)face)->by_name ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static _CommandVtbl command_methods = {OBJECT_METHODS, command_get_Properties, command_get_ActiveConnection, command_putref_ActiveConnection,
	command_put_ActiveConnection, command_get_CommandText, command_put_CommandText, command_get_CommandTimeout, command_put_CommandTimeout,
	command_get_Prepared, command_put_Prepared, command_Execute, command_CreateParameter, command_get_Parameters, command_put_CommandType,
	command_get_CommandType, command_get_Name, command_put_Name, command_get_State, command_Cancel, command_putref_CommandStream,
	command_get_CommandStream, command_put_Dialect, command_get_Dialect, command_put_NamedParameters, command_get_NamedParameters};

OTHER_FACE(command, construction, ADOCommandConstruction)

static HRESULT WINAPI construction_get_OLEDBCommand(ADOCommandConstruction *face, IUnknown **out)
{
	command *const self = CONTAINING_RECORD(face, command, construction);
	if (!out)
		return E_POINTER;
	if ((*out = (IUnknown *)self->ready))
		IUnknown_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI construction_put_OLEDBCommand(ADOCommandConstruction *face, IUnknown *what)
{
	command *const self = CONTAINING_RECORD(face, command, construction);
	ICommandText *known;
	OLECHAR *text = NULL;
	HRESULT status;
	if (!what || FAILED(IUnknown_QueryInterface(what, &IID_ICommandText, (void **)&known)))
		return fail(adErrInvalidArgument);
	status = ICommandText_GetCommandText(known, NULL, &text);
	ICommandText_Release(known);
	if (SUCCEEDED(status))
		status = command_put_CommandText((_ADOCommand *)self, text);
	CoTaskMemFree(text);
	return status;
}

static ADOCommandConstructionVtbl construction_methods = {construction_QueryInterface, construction_AddRef, construction_Release,
	construction_get_OLEDBCommand, construction_put_OLEDBCommand};

HRESULT command_create(IUnknown *outer, REFIID riid, void **out)
{
	command *const self = allocate(sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	object_start(&self->base, &command_methods, &command_kind, NULL);
	self->construction.lpVtbl = &construction_methods;
	object_start(&self->parameters.base, &parameters_methods, &parameters_kind, &self->base);
	properties_start(&self->properties, &self->base);
	self->timeout = 30;
	self->type = adCmdUnknown;
	status = object_query(self, riid, out);
	object_drop(self);
	return status;
}

connection *command_connection(const object *base) { return ((const command *)base)->active; }

const WCHAR *command_words(const object *base) { return ((const command *)base)->text; }

BOOL is_command(IUnknown *what, object **out)
{
	object *known;
	*out = NULL;
	if (!what || FAILED(IUnknown_QueryInterface(what, &IID__Command, (void **)&known)))
		return FALSE;
	if ((void *)known->face.lpVtbl == (void *)&command_methods)
		*out = known;
	else
		IDispatch_Release(&known->face);
	return *out != NULL;
}

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the properties of data sources, sessions and rowsets by which OLE DB sets them up. */
#include "provider.h"

#define READ DBPROPFLAGS_READ
#define BOTH (DBPROPFLAGS_READ | DBPROPFLAGS_WRITE)
#define INIT(id, type, name, number) {&DBPROPSET_DBINIT, id, type, DBPROPFLAGS_DBINIT | BOTH, name, number, NULL}
#define INFO(id, type, name, number, text) {&DBPROPSET_DATASOURCEINFO, id, type, DBPROPFLAGS_DATASOURCEINFO | READ, name, number, text}
#define ROWS(id, type, name, number) {&DBPROPSET_ROWSET, id, type, DBPROPFLAGS_ROWSET | BOTH, name, number, NULL}
/* The number of a property that is empty until it is set. */
#define UNSET 0x7fffffff

const property source_properties[] = {
	INIT(DBPROP_INIT_DATASOURCE, VT_BSTR, L"Data Source", UNSET), INIT(DBPROP_AUTH_USERID, VT_BSTR, L"User ID", UNSET),
	INIT(DBPROP_AUTH_PASSWORD, VT_BSTR, L"Password", UNSET), INIT(DBPROP_INIT_PROVIDERSTRING, VT_BSTR, L"Extended Properties", UNSET),
	INIT(DBPROP_AUTH_PERSIST_SENSITIVE_AUTHINFO, VT_BOOL, L"Persist Security Info", UNSET), INIT(DBPROP_INIT_CATALOG, VT_BSTR, L"Initial Catalog", UNSET),
	INIT(DBPROP_INIT_LOCATION, VT_BSTR, L"Location", UNSET), INIT(DBPROP_INIT_MODE, VT_I4, L"Mode", UNSET),
	INIT(DBPROP_INIT_PROMPT, VT_I2, L"Prompt", DBPROMPT_NOPROMPT),
#ifdef _WIN64
	INIT(DBPROP_INIT_HWND, VT_I8, L"Window Handle", UNSET),
#else
	INIT(DBPROP_INIT_HWND, VT_I4, L"Window Handle", UNSET),
#endif
	INIT(DBPROP_INIT_LCID, VT_I4, L"Locale Identifier", UNSET), INIT(DBPROP_INIT_TIMEOUT, VT_I4, L"Connect Timeout", UNSET),
	INIT(DBPROP_INIT_GENERALTIMEOUT, VT_I4, L"General Timeout", UNSET), INIT(DBPROP_INIT_OLEDBSERVICES, VT_I4, L"OLE DB Services", UNSET),
	{&DBPROPSET_DATASOURCE, DBPROP_CURRENTCATALOG, VT_BSTR, DBPROPFLAGS_DATASOURCE | BOTH, L"Current Catalog", UNSET, NULL},
	{&DBPROPSET_DATASOURCE, DBPROP_MULTIPLECONNECTIONS, VT_BOOL, DBPROPFLAGS_DATASOURCE | BOTH, L"Multiple Connections", 0, NULL},
	INFO(DBPROP_ACTIVESESSIONS, VT_I4, L"Active Sessions", 0, NULL), INFO(DBPROP_ASYNCTXNABORT, VT_BOOL, L"Asynchable Abort", 0, NULL),
	INFO(DBPROP_ASYNCTXNCOMMIT, VT_BOOL, L"Asynchable Commit", 0, NULL), INFO(DBPROP_BYREFACCESSORS, VT_BOOL, L"Pass By Ref Accessors", 0, NULL),
	INFO(DBPROP_CATALOGLOCATION, VT_I4, L"Catalog Location", 1, NULL), INFO(DBPROP_CATALOGTERM, VT_BSTR, L"Catalog Term", 0, NULL),
	INFO(DBPROP_CATALOGUSAGE, VT_I4, L"Catalog Usage", 0, NULL), INFO(DBPROP_COLUMNDEFINITION, VT_I4, L"Column Definition", 1, NULL),
	INFO(DBPROP_CONCATNULLBEHAVIOR, VT_I4, L"NULL Concatenation Behavior", 1, NULL),
	INFO(DBPROP_CONNECTIONSTATUS, VT_I4, L"Connection Status", 1, NULL), INFO(DBPROP_DATASOURCENAME, VT_BSTR, L"Data Source Name", 0, NULL),
	INFO(DBPROP_DATASOURCEREADONLY, VT_BOOL, L"Read-Only Data Source", 0, NULL), INFO(DBPROP_DBMSNAME, VT_BSTR, L"DBMS Name", 0, NULL),
	INFO(DBPROP_DBMSVER, VT_BSTR, L"DBMS Version", 0, NULL), INFO(DBPROP_DSOTHREADMODEL, VT_I4, L"Data Source Object Threading Model", 1, NULL),
	INFO(DBPROP_GROUPBY, VT_I4, L"GROUP BY Support", 4, NULL), INFO(DBPROP_HETEROGENEOUSTABLES, VT_I4, L"Heterogeneous Table Support", 0, NULL),
	INFO(DBPROP_IDENTIFIERCASE, VT_I4, L"Identifier Case Sensitivity", 8, NULL), INFO(DBPROP_MAXROWSIZE, VT_I4, L"Maximum Row Size", 0, NULL),
	INFO(DBPROP_MAXTABLESINSELECT, VT_I4, L"Maximum Tables in SELECT", 0, NULL), INFO(DBPROP_MULTIPLEPARAMSETS, VT_BOOL, L"Multiple Parameter Sets", 0, NULL),
	INFO(DBPROP_MULTIPLERESULTS, VT_I4, L"Multiple Results", DBPROPVAL_MR_SUPPORTED, NULL),
	INFO(DBPROP_MULTIPLESTORAGEOBJECTS, VT_BOOL, L"Multiple Storage Objects", 0, NULL), INFO(DBPROP_MULTITABLEUPDATE, VT_BOOL, L"Multi-Table Update", 0, NULL),
	INFO(DBPROP_NULLCOLLATION, VT_I4, L"NULL Collation Order", DBPROPVAL_NC_LOW, NULL), INFO(DBPROP_OLEOBJECT, VT_I4, L"OLE Object Support", 1, NULL),
	INFO(DBPROP_ORDERBYCOLUMNSINSELECT, VT_BOOL, L"ORDER BY Columns in Select List", 0, NULL),
	INFO(DBPROP_OUTPUTPARAMETERAVAILABILITY, VT_I4, L"Output Parameter Availability", DBPROPVAL_OA_ATROWRELEASE, NULL),
	INFO(DBPROP_PERSISTENTIDTYPE, VT_I4, L"Persistent ID Type", 4, NULL), INFO(DBPROP_PREPAREABORTBEHAVIOR, VT_I4, L"Prepare Abort Behavior", 2, NULL),
	INFO(DBPROP_PREPARECOMMITBEHAVIOR, VT_I4, L"Prepare Commit Behavior", 2, NULL), INFO(DBPROP_PROCEDURETERM, VT_BSTR, L"Procedure Term", 0, NULL),
	INFO(DBPROP_PROVIDERFRIENDLYNAME, VT_BSTR, L"Provider Friendly Name", 0, L"Microsoft OLE DB Provider for ODBC Drivers"),
	INFO(DBPROP_PROVIDERNAME, VT_BSTR, L"Provider Name", 0, L"MSDASQL.DLL"), INFO(DBPROP_PROVIDEROLEDBVER, VT_BSTR, L"OLE DB Version", 0, L"02.00"),
	INFO(DBPROP_PROVIDERVER, VT_BSTR, L"Provider Version", 0, L"10.00.0000"),
	INFO(DBPROP_QUOTEDIDENTIFIERCASE, VT_I4, L"Quoted Identifier Sensitivity", 8, NULL),
	INFO(DBPROP_ROWSETCONVERSIONSONCOMMAND, VT_BOOL, L"Rowset Conversions on Command", -1, NULL), INFO(DBPROP_SCHEMATERM, VT_BSTR, L"Schema Term", 0, NULL),
	INFO(DBPROP_SCHEMAUSAGE, VT_I4, L"Schema Usage", 0, NULL), INFO(DBPROP_SERVERNAME, VT_BSTR, L"Server Name", 0, NULL),
	INFO(DBPROP_SQLSUPPORT, VT_I4, L"SQL Support", DBPROPVAL_SQL_ODBC_MINIMUM, NULL), INFO(DBPROP_STRUCTUREDSTORAGE, VT_I4, L"Structured Storage", 0, NULL),
	INFO(DBPROP_SUBQUERIES, VT_I4, L"Subquery Support", 0, NULL), INFO(DBPROP_SUPPORTEDTXNDDL, VT_I4, L"Transaction DDL", 0, NULL),
	INFO(DBPROP_SUPPORTEDTXNISOLEVELS, VT_I4, L"Isolation Levels", 0, NULL),
	INFO(DBPROP_SUPPORTEDTXNISORETAIN, VT_I4, L"Isolation Retention", DBPROPVAL_TR_ABORT_DC | 1, NULL), INFO(DBPROP_TABLETERM, VT_BSTR, L"Table Term", 0, NULL),
	INFO(DBPROP_USERNAME, VT_BSTR, L"User Name", 0, NULL),
};
const int source_property_count = ARRAYSIZE(source_properties);

const property session_properties[] = {
	{&DBPROPSET_SESSION, DBPROP_SESS_AUTOCOMMITISOLEVELS, VT_I4, DBPROPFLAGS_SESSION | BOTH, L"Autocommit Isolation Levels", DBPROPVAL_TI_READCOMMITTED, NULL},
};
const int session_property_count = ARRAYSIZE(session_properties);

const property rowset_properties[] = {
	ROWS(DBPROP_IAccessor, VT_BOOL, L"IAccessor", -1), ROWS(DBPROP_IColumnsInfo, VT_BOOL, L"IColumnsInfo", -1),
	ROWS(DBPROP_IColumnsRowset, VT_BOOL, L"IColumnsRowset", 0), ROWS(DBPROP_IConvertType, VT_BOOL, L"IConvertType", -1),
	ROWS(DBPROP_IRowset, VT_BOOL, L"IRowset", -1), ROWS(DBPROP_IRowsetInfo, VT_BOOL, L"IRowsetInfo", -1),
	ROWS(DBPROP_IMultipleResults, VT_BOOL, L"IMultipleResults", 0), ROWS(DBPROP_ISupportErrorInfo, VT_BOOL, L"ISupportErrorInfo", 0),
	ROWS(DBPROP_ABORTPRESERVE, VT_BOOL, L"Preserve on Abort", 0), ROWS(DBPROP_ACCESSORDER, VT_I4, L"Access Order", 2),
	ROWS(DBPROP_BOOKMARKS, VT_BOOL, L"Use Bookmarks", 0), ROWS(DBPROP_CANFETCHBACKWARDS, VT_BOOL, L"Fetch Backwards", 0),
	ROWS(DBPROP_CANHOLDROWS, VT_BOOL, L"Hold Rows", -1), ROWS(DBPROP_CANSCROLLBACKWARDS, VT_BOOL, L"Scroll Backwards", 0),
	ROWS(DBPROP_CLIENTCURSOR, VT_BOOL, L"Client Cursor", 0), ROWS(DBPROP_COMMANDTIMEOUT, VT_I4, L"Command Time Out", 0),
	ROWS(DBPROP_COMMITPRESERVE, VT_BOOL, L"Preserve on Commit", -1), ROWS(DBPROP_IMMOBILEROWS, VT_BOOL, L"Immobile Rows", -1),
	ROWS(DBPROP_LITERALBOOKMARKS, VT_BOOL, L"Literal Bookmarks", 0), ROWS(DBPROP_LITERALIDENTITY, VT_BOOL, L"Literal Row Identity", -1),
	ROWS(DBPROP_MAXOPENROWS, VT_I4, L"Maximum Open Rows", 0), ROWS(DBPROP_MAXROWS, VT_I4, L"Maximum Rows", 0),
	ROWS(DBPROP_OTHERINSERT, VT_BOOL, L"Others' Inserts Visible", 0), ROWS(DBPROP_OTHERUPDATEDELETE, VT_BOOL, L"Others' Changes Visible", 0),
	ROWS(DBPROP_OWNINSERT, VT_BOOL, L"Own Inserts Visible", 0), ROWS(DBPROP_OWNUPDATEDELETE, VT_BOOL, L"Own Changes Visible", 0),
	ROWS(DBPROP_QUICKRESTART, VT_BOOL, L"Quick Restart", 0), ROWS(DBPROP_REMOVEDELETED, VT_BOOL, L"Remove Deleted Rows", 0),
	ROWS(DBPROP_ROWTHREADMODEL, VT_I4, L"Row Threading Model", DBPROPVAL_RT_FREETHREAD), ROWS(DBPROP_SERVERCURSOR, VT_BOOL, L"Server Cursor", 0),
	ROWS(DBPROP_STRONGIDENTITY, VT_BOOL, L"Strong Row Identity", 0), ROWS(DBPROP_UPDATABILITY, VT_I4, L"Updatability", 0),
};
const int rowset_property_count = ARRAYSIZE(rowset_properties);

static void set_default(const property *from, VARIANT *out)
{
	VariantInit(out);
	if (from->number == UNSET || (from->type == VT_BSTR && !from->text))
		return;
	V_VT(out) = from->type;
	if (from->type == VT_BSTR)
		V_BSTR(out) = SysAllocString(from->text);
	else if (from->type == VT_BOOL)
		V_BOOL(out) = from->number ? VARIANT_TRUE : VARIANT_FALSE;
	else if (from->type == VT_I2)
		V_I2(out) = (SHORT)from->number;
	else
		V_I4(out) = from->number;
}

HRESULT bag_start(bag *self, const property *known, int count)
{
	int index;
	self->known = known;
	self->count = count;
	if (!(self->values = allocate(count * sizeof(VARIANT))))
		return E_OUTOFMEMORY;
	for (index = 0; index < count; ++index)
		set_default(known + index, self->values + index);
	return S_OK;
}

void bag_end(bag *self)
{
	int index;
	for (index = 0; self->values && index < self->count; ++index)
		VariantClear(self->values + index);
	release_memory(self->values);
	self->values = NULL;
}

VARIANT *bag_find(const bag *self, const GUID *set, DBPROPID id)
{
	int index;
	for (index = 0; index < self->count; ++index)
		if (self->known[index].id == id && IsEqualGUID(self->known[index].set, set))
			return self->values + index;
	return NULL;
}

LONG bag_number(const bag *self, const GUID *set, DBPROPID id, LONG otherwise)
{
	const VARIANT *const value = bag_find(self, set, id);
	return !value ? otherwise : V_VT(value) == VT_I4 ? V_I4(value) : V_VT(value) == VT_I2 || V_VT(value) == VT_BOOL ? V_I2(value) : otherwise;
}

const WCHAR *bag_text(const bag *self, const GUID *set, DBPROPID id)
{
	const VARIANT *const value = bag_find(self, set, id);
	return value && V_VT(value) == VT_BSTR && V_BSTR(value) && *V_BSTR(value) ? V_BSTR(value) : NULL;
}

/* The group whose every member one of these stands for. */
static const GUID *whole_group(const GUID *set)
{
	static const struct {
		const GUID *whole, *group;
	} groups[] = {
		{&DBPROPSET_DBINITALL, &DBPROPSET_DBINIT}, {&DBPROPSET_DATASOURCEALL, &DBPROPSET_DATASOURCE}, {&DBPROPSET_ROWSETALL, &DBPROPSET_ROWSET},
		{&DBPROPSET_DATASOURCEINFOALL, &DBPROPSET_DATASOURCEINFO}, {&DBPROPSET_SESSIONALL, &DBPROPSET_SESSION},
	};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(groups); ++index)
		if (IsEqualGUID(set, groups[index].whole))
			return groups[index].group;
	return NULL;
}

/* Without sets all of them are meant, one after the other as the table has them. */
static ULONG list_sets(const bag *self, ULONG count, const DBPROPIDSET *sets, DBPROPIDSET *out)
{
	ULONG made = 0, index;
	int each;
	for (index = 0; index < count; ++index) {
		const GUID *const group = whole_group(&sets[index].guidPropertySet);
		out[made] = sets[index];
		if (group) {
			out[made].guidPropertySet = *group;
			out[made].cPropertyIDs = 0;
		}
		++made;
	}
	for (each = 0; !count && each < self->count; ++each)
		if (!made || !IsEqualGUID(&out[made - 1].guidPropertySet, self->known[each].set))
			out[made++] = (DBPROPIDSET){NULL, 0, *self->known[each].set};
	return made;
}

/* How many properties a set asks for: those it names, or all of its group. */
static ULONG count_wanted(const bag *self, const DBPROPIDSET *set)
{
	ULONG count = 0;
	int index;
	if (set->cPropertyIDs)
		return set->cPropertyIDs;
	for (index = 0; index < self->count; ++index)
		count += IsEqualGUID(self->known[index].set, &set->guidPropertySet) != 0;
	return count;
}

/* The index of the property a set asks for in a place, or -1. */
static int find_wanted(const bag *self, const DBPROPIDSET *set, ULONG place)
{
	int index;
	for (index = 0; index < self->count; ++index)
		if (IsEqualGUID(self->known[index].set, &set->guidPropertySet) &&
			(set->cPropertyIDs ? self->known[index].id == set->rgPropertyIDs[place] : !place--))
			return index;
	return -1;
}

HRESULT bag_get(const bag *self, ULONG set_count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out, property_reader reader, void *owner)
{
	const ULONG most = max(set_count, 4);
	ULONG set, place, good = 0, bad = 0, count;
	DBPROPIDSET *wanted;
	if (!out_count || !out || (set_count && !sets))
		return E_INVALIDARG;
	*out_count = 0;
	*out = NULL;
	if (!(wanted = allocate(most * sizeof *wanted)))
		return E_OUTOFMEMORY;
	count = list_sets(self, set_count, sets, wanted);
	if (!(*out = CoTaskMemAlloc(max(count, 1) * sizeof **out))) {
		release_memory(wanted);
		return E_OUTOFMEMORY;
	}
	for (set = 0; set < count; ++set) {
		const ULONG amount = count_wanted(self, wanted + set);
		DBPROPSET *const made = *out + set;
		made->guidPropertySet = wanted[set].guidPropertySet;
		made->rgProperties = CoTaskMemAlloc(max(amount, 1) * sizeof(DBPROP));
		made->cProperties = made->rgProperties ? amount : 0;
		for (place = 0; place < made->cProperties; ++place) {
			DBPROP *const property = made->rgProperties + place;
			const int index = find_wanted(self, wanted + set, place);
			ZeroMemory(property, sizeof *property);
			VariantInit(&property->vValue);
			property->dwPropertyID = index < 0 ? wanted[set].rgPropertyIDs[place] : self->known[index].id;
			if (index < 0) {
				property->dwStatus = DBPROPSTATUS_NOTSUPPORTED;
				++bad;
				continue;
			}
			if (!reader || !reader(owner, self->known + index, &property->vValue))
				VariantCopy(&property->vValue, self->values + index);
			++good;
		}
	}
	*out_count = count;
	release_memory(wanted);
	return !bad ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}

HRESULT bag_info(const bag *self, ULONG set_count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPINFOSET **out, OLECHAR **texts)
{
	const ULONG most = max(set_count, 4);
	ULONG set, place, count, good = 0, bad = 0;
	DBPROPIDSET *wanted;
	WCHAR *text = NULL;
	size_t letters = 1;
	int index;
	if (!out_count || !out || (set_count && !sets))
		return E_INVALIDARG;
	*out_count = 0;
	*out = NULL;
	if (texts)
		*texts = NULL;
	if (!(wanted = allocate(most * sizeof *wanted)))
		return E_OUTOFMEMORY;
	count = list_sets(self, set_count, sets, wanted);
	for (index = 0; index < self->count; ++index)
		letters += lstrlenW(self->known[index].name) + 1;
	if (texts && !(text = *texts = CoTaskMemAlloc(letters * sizeof(WCHAR)))) {
		release_memory(wanted);
		return E_OUTOFMEMORY;
	}
	if (!(*out = CoTaskMemAlloc(max(count, 1) * sizeof **out))) {
		release_memory(wanted);
		if (texts)
			CoTaskMemFree(*texts);
		return E_OUTOFMEMORY;
	}
	for (set = 0; set < count; ++set) {
		const ULONG amount = count_wanted(self, wanted + set);
		DBPROPINFOSET *const made = *out + set;
		made->guidPropertySet = wanted[set].guidPropertySet;
		made->rgPropertyInfos = CoTaskMemAlloc(max(amount, 1) * sizeof(DBPROPINFO));
		made->cPropertyInfos = made->rgPropertyInfos ? amount : 0;
		for (place = 0; place < made->cPropertyInfos; ++place) {
			DBPROPINFO *const info = made->rgPropertyInfos + place;
			index = find_wanted(self, wanted + set, place);
			ZeroMemory(info, sizeof *info);
			VariantInit(&info->vValues);
			info->dwPropertyID = index < 0 ? wanted[set].rgPropertyIDs[place] : self->known[index].id;
			if (index < 0) {
				++bad;
				continue;
			}
			info->dwFlags = self->known[index].flags;
			info->vtType = self->known[index].type;
			if (text && text + lstrlenW(self->known[index].name) < *texts + letters) {
				info->pwszDescription = text;
				lstrcpyW(text, self->known[index].name);
				text += lstrlenW(text) + 1;
			}
			++good;
		}
	}
	*out_count = count;
	release_memory(wanted);
	return !bad ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}

HRESULT bag_set(bag *self, ULONG count, DBPROPSET *sets)
{
	ULONG set, place, good = 0, bad = 0;
	int index;
	if (count && !sets)
		return E_INVALIDARG;
	for (set = 0; set < count; ++set)
		for (place = 0; place < sets[set].cProperties; ++place) {
			DBPROP *const property = sets[set].rgProperties + place;
			property->dwStatus = DBPROPSTATUS_NOTSUPPORTED;
			for (index = 0; index < self->count; ++index) {
				VARIANT made;
				if (self->known[index].id != property->dwPropertyID || !IsEqualGUID(self->known[index].set, &sets[set].guidPropertySet))
					continue;
				VariantInit(&made);
				if (!(self->known[index].flags & DBPROPFLAGS_WRITE)) {
					property->dwStatus = DBPROPSTATUS_NOTSETTABLE;
				} else if (V_VT(&property->vValue) == VT_EMPTY) {
					VariantClear(self->values + index);
					set_default(self->known + index, self->values + index);
					property->dwStatus = DBPROPSTATUS_OK;
				} else if (SUCCEEDED(VariantChangeType(&made, &property->vValue, 0, self->known[index].type))) {
					VariantClear(self->values + index);
					self->values[index] = made;
					property->dwStatus = DBPROPSTATUS_OK;
				} else {
					property->dwStatus = DBPROPSTATUS_BADVALUE;
				}
				break;
			}
			/* What is only asked for if it is cheap may stay undone. */
			if (property->dwStatus == DBPROPSTATUS_OK || property->dwOptions == DBPROPOPTIONS_OPTIONAL)
				++good;
			if (property->dwStatus != DBPROPSTATUS_OK)
				++bad;
		}
	return !bad ? S_OK : good ? DB_S_ERRORSOCCURRED : DB_E_ERRORSOCCURRED;
}

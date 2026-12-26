/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The Windows Update agent as setups and scripts ask it: its classes, the names of its members, a search that finds nothing, and its lists. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <initguid.h>
#include <wuapi.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "update_agent_answers.inc"
#endif

/* The interfaces newer than the tool chain's header, by the place of a method in their table. */
DEFINE_GUID(session3_id, 0x918efd1e, 0xb5d8, 0x4c90, 0x85, 0x40, 0xae, 0xb9, 0xbd, 0xc5, 0x6f, 0x9d);
DEFINE_GUID(session2_id, 0x91caf7b0, 0xeb23, 0x49ed, 0x99, 0x37, 0xc5, 0x2d, 0x81, 0x7f, 0x46, 0xf7);
DEFINE_GUID(searcher2_id, 0x4cbdcb2d, 0x1589, 0x4beb, 0xbd, 0x1c, 0x3e, 0x58, 0x2f, 0xf0, 0xad, 0xd0);
DEFINE_GUID(searcher3_id, 0x04c6895d, 0xeaf2, 0x4034, 0x97, 0xf3, 0x31, 0x1d, 0xe9, 0xbe, 0x41, 0x3a);
DEFINE_GUID(installer2_id, 0x3442d4fe, 0x224d, 0x4cee, 0x98, 0xcf, 0x30, 0xe0, 0xc4, 0xd2, 0x29, 0xe6);
DEFINE_GUID(installer4_id, 0xef8208ea, 0x2304, 0x492d, 0x91, 0x09, 0x23, 0x81, 0x3b, 0x09, 0x58, 0xe1);
DEFINE_GUID(automatic2_id, 0x4a2f5c31, 0xcfd9, 0x410e, 0xb7, 0xfb, 0x29, 0xa6, 0x53, 0x97, 0x3a, 0x0f);
DEFINE_GUID(settings3_id, 0xb587f5c3, 0xf57e, 0x485f, 0xbb, 0xf5, 0x0d, 0x18, 0x1c, 0x5c, 0xd0, 0xdc);
DEFINE_GUID(services2_id, 0x0bb8531d, 0x7e8d, 0x424f, 0x98, 0x6c, 0xa0, 0xb8, 0xf6, 0x0a, 0x3e, 0x7b);
DEFINE_GUID(collection_class, 0x13639463, 0x00db, 0x4646, 0x80, 0x3d, 0x52, 0x80, 0x26, 0x14, 0x0d, 0x88);
DEFINE_GUID(strings_class, 0x72c97d74, 0x7c3b, 0x40ae, 0xb7, 0x7d, 0xab, 0xdb, 0x22, 0xeb, 0xa6, 0xfb);
DEFINE_GUID(proxy_class, 0x650503cf, 0x9108, 0x4ddc, 0xa2, 0xce, 0x6c, 0x23, 0x41, 0xe1, 0xc5, 0x82);
DEFINE_GUID(services_class, 0xf8d253d9, 0x89a4, 0x4daa, 0x87, 0xb6, 0x11, 0x68, 0x36, 0x9f, 0x0b, 0x21);
#define SLOT(object, place, ...) ((HRESULT (WINAPI *)(__VA_ARGS__))(*(void ***)(object))[place])

static const GUID no_id;

static void text(const char *what, HRESULT result, BSTR value)
{
	note("%s", what);
	note(" %08lx", result);
	note(" [%ls", value ? value : L"(none)");
	note("] %d", value ? (int)SysStringLen(value) : -1);
	note("\n");
	SysFreeString(value);
}

static void names(const char *what, IDispatch *object, const WCHAR *const *all, int count)
{
	UINT infos = 9;
	const HRESULT counted = IDispatch_GetTypeInfoCount(object, &infos);
	note("%s infos %08lx\n", what, counted);
	for (int i = 0; i < count; ++i) {
		LPOLESTR name = (LPOLESTR)all[i]; DISPID id = -7;
		const HRESULT result = IDispatch_GetIDsOfNames(object, &no_id, &name, 1, 0x409, &id);
		note("%s %ls %08lx %08lx\n", what, name, result, id);
	}
}

static void face(const char *what, IUnknown *object, const IID *wanted)
{
	IUnknown *found = NULL;
	const HRESULT result = IUnknown_QueryInterface(object, wanted, (void **)&found);
	note("%s %08lx\n", what, result);
	if (found) IUnknown_Release(found);
}

static void classes(void)
{
	static const struct { const char *name; const CLSID *class; const WCHAR *program; } all[] = {
		{"AutomaticUpdates", &CLSID_AutomaticUpdates, L"Microsoft.Update.AutoUpdate"}, {"UpdateInstaller", &CLSID_UpdateInstaller, L"Microsoft.Update.Installer"},
		{"UpdateSession", &CLSID_UpdateSession, L"Microsoft.Update.Session"}, {"SystemInformation", &CLSID_SystemInformation, L"Microsoft.Update.SystemInfo"},
		{"AgentInfo", &CLSID_WindowsUpdateAgentInfo, L"Microsoft.Update.AgentInfo"}, {"", NULL, L"Microsoft.Update.Searcher"}, {"", NULL, L"Microsoft.Update.Downloader"},
		{"", NULL, L"Microsoft.Update.UpdateColl"}, {"", NULL, L"Microsoft.Update.StringColl"}, {"", NULL, L"Microsoft.Update.WebProxy"}, {"", NULL, L"Microsoft.Update.ServiceManager"}};
	for (int i = 0; i < ARRAYSIZE(all); ++i) {
		CLSID found = {0}; WCHAR shown[40]; IUnknown *object = NULL; HRESULT result = CLSIDFromProgID(all[i].program, &found);
		StringFromGUID2(&found, shown, 40);
		note("class %ls", all[i].program);
		note(" %08lx", result);
		note(" %ls", shown);
		note(" %d", all[i].class ? IsEqualGUID(all[i].class, &found) : 2);
		note("\n");
		result = CoCreateInstance(all[i].class ? all[i].class : &found, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&object);
		note("create %08lx %d\n", result, object != NULL);
		if (object) IUnknown_Release(object);
	}
}

static void automatic(void)
{
	static const WCHAR *const all[] = {L"DetectNow", L"Pause", L"Resume", L"ShowSettingsDialog", L"Settings", L"ServiceEnabled", L"EnableService", L"Results"};
	IAutomaticUpdates *updates = NULL; IAutomaticUpdatesSettings *settings = NULL; VARIANT_BOOL flag = 7; long value = 77; HRESULT result;
	if (FAILED(CoCreateInstance(&CLSID_AutomaticUpdates, NULL, CLSCTX_INPROC_SERVER, &IID_IAutomaticUpdates, (void **)&updates))) return;
	names("automatic", (IDispatch *)updates, all, ARRAYSIZE(all));
	result = IAutomaticUpdates_get_ServiceEnabled(updates, &flag); note("service %08lx %d\n", result, flag);
	result = IAutomaticUpdates_get_ServiceEnabled(updates, NULL); note("service nowhere %08lx\n", result);
	result = IAutomaticUpdates_get_Settings(updates, &settings); note("settings %08lx %d\n", result, settings != NULL);
	if (settings) {
		AutomaticUpdatesNotificationLevel level = 77; AutomaticUpdatesScheduledInstallationDay day = 77;
		flag = 7; result = IAutomaticUpdatesSettings_get_ReadOnly(settings, &flag); note("read only %08lx %d\n", result, flag);
		result = IAutomaticUpdatesSettings_get_NotificationLevel(settings, &level); note("level %08lx %d\n", result, level >= 0 && level <= 4);
		result = IAutomaticUpdatesSettings_get_ScheduledInstallationDay(settings, &day); note("day %08lx %d\n", result, day);
		result = IAutomaticUpdatesSettings_get_ScheduledInstallationTime(settings, &value); note("time %08lx %ld\n", result, value);
		result = IAutomaticUpdatesSettings_Refresh(settings); note("refresh %08lx\n", result);
		face("settings3", (IUnknown *)settings, &settings3_id);
		IAutomaticUpdatesSettings_Release(settings);
	}
	face("automatic2", (IUnknown *)updates, &automatic2_id);
	IDispatch *results = NULL; void *newer = NULL;
	if (SUCCEEDED(IAutomaticUpdates_QueryInterface(updates, &automatic2_id, &newer))) {
		VARIANT date; VariantInit(&date);
		result = SLOT(newer, 14, void *, IDispatch **)(newer, &results); note("results %08lx %d\n", result, results != NULL);
		if (results) {
			result = SLOT(results, 7, void *, VARIANT *)(results, &date); {
				note("searched %08lx", result);
				note(" %d", V_VT(&date) == VT_EMPTY || V_VT(&date) == VT_DATE);
				note("\n");
			} VariantClear(&date);
			result = SLOT(results, 8, void *, VARIANT *)(results, &date); {
				note("installed %08lx", result);
				note(" %d", V_VT(&date) == VT_EMPTY || V_VT(&date) == VT_DATE);
				note("\n");
			} VariantClear(&date);
			IDispatch_Release(results);
		}
		IUnknown_Release((IUnknown *)newer);
	}
	IAutomaticUpdates_Release(updates);
}

static void agent(void)
{
	static const WCHAR *const all[] = {L"ApiMajorVersion", L"ApiMinorVersion", L"ProductVersionString", L"apimajorversion", L"Nothing", L""};
	IWindowsUpdateAgentInfo *info = NULL; ISystemInformation *system = NULL; HRESULT result; VARIANT out; VARIANT_BOOL flag = 7; BSTR link = (BSTR)1;
	static const WCHAR *const one[] = {L"GetInfo"}, *const two[] = {L"OemHardwareSupportLink", L"RebootRequired"};
	if (SUCCEEDED(CoCreateInstance(&CLSID_WindowsUpdateAgentInfo, NULL, CLSCTX_INPROC_SERVER, &IID_IWindowsUpdateAgentInfo, (void **)&info))) {
		names("agent", (IDispatch *)info, one, 1);
		for (int i = 0; i < ARRAYSIZE(all); ++i) {
			VARIANT asked; V_VT(&asked) = VT_BSTR; V_BSTR(&asked) = SysAllocString(all[i]); VariantInit(&out);
			result = IWindowsUpdateAgentInfo_GetInfo(info, asked, &out);
			note("info %ls", all[i]);
			note(" %08lx", result);
			note(" %d", V_VT(&out));
			note(" %ls", V_VT(&out) == VT_BSTR ? L"text" : L"");
			note("\n");
			if (V_VT(&out) == VT_I4) note("number %ld\n", V_I4(&out));
			VariantClear(&asked); VariantClear(&out);
		}
		VARIANT number; V_VT(&number) = VT_I4; V_I4(&number) = 1; VariantInit(&out);
		result = IWindowsUpdateAgentInfo_GetInfo(info, number, &out); {
			note("info by number %08lx", result);
			note(" %d", V_VT(&out));
			note("\n");
		}
		IWindowsUpdateAgentInfo_Release(info);
	}
	if (SUCCEEDED(CoCreateInstance(&CLSID_SystemInformation, NULL, CLSCTX_INPROC_SERVER, &IID_ISystemInformation, (void **)&system))) {
		names("system", (IDispatch *)system, two, 2);
		result = ISystemInformation_get_RebootRequired(system, &flag); note("reboot %08lx %d\n", result, flag);
		result = ISystemInformation_get_OemHardwareSupportLink(system, &link); text("link", result, link);
		ISystemInformation_Release(system);
	}
}

static void collection(IUpdateCollection *updates)
{
	static const WCHAR *const all[] = {L"Item", L"_NewEnum", L"Count", L"ReadOnly", L"Add", L"Clear", L"Copy", L"Insert", L"RemoveAt"};
	LONG count = 77; VARIANT_BOOL flag = 7; IUpdate *update = (IUpdate *)1; IUnknown *walk = NULL; IUpdateCollection *copy = NULL; HRESULT result;
	names("collection", (IDispatch *)updates, all, ARRAYSIZE(all));
	result = IUpdateCollection_get_Count(updates, &count); note("count %08lx %ld\n", result, count);
	result = IUpdateCollection_get_ReadOnly(updates, &flag); note("read only %08lx %d\n", result, flag);
	result = IUpdateCollection_get_Item(updates, 0, &update); note("item %08lx %d\n", result, update == NULL);
	result = IUpdateCollection_Add(updates, NULL, &count); note("add nothing %08lx\n", result);
	result = IUpdateCollection_RemoveAt(updates, 0); note("remove %08lx\n", result);
	result = IUpdateCollection_Clear(updates); note("clear %08lx\n", result);
	result = IUpdateCollection_Copy(updates, &copy); note("copy %08lx %d\n", result, copy && copy != updates);
	result = IUpdateCollection_get__NewEnum(updates, &walk); note("walk %08lx %d\n", result, walk != NULL);
	if (copy) IUpdateCollection_Release(copy);
	if (walk) IUnknown_Release(walk);
}

/* Which criteria a search takes; the update named in them is none. */
static void criteria_rules(IUpdateSearcher *search)
{
	static const WCHAR *const all[] = {
		L"UpdateID='00000000-0000-0000-0000-000000000000'",
		L"IsInstalled=0 and UpdateID='00000000-0000-0000-0000-000000000000'",
		L"IsInstalled=1 and UpdateID='00000000-0000-0000-0000-000000000000'",
		L"IsInstalled = 0 and UpdateID='00000000-0000-0000-0000-000000000000'",
		L"isinstalled=0 AND UpdateID='00000000-0000-0000-0000-000000000000'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Type='Software'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Type='Driver'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Type='software'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Type='Other'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Type=Software",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Type!='Driver'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=2",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden='0'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden!=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsAssigned=1",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and BrowseOnly=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and AutoSelectOnWebSites=1",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsPresent=1",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and RebootRequired=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and RevisionNumber=100",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and RevisionNumber!=100",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and RevisionNumber=-1",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and DeploymentAction='Installation'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and DeploymentAction='Uninstallation'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and DeploymentAction=*",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and DeploymentAction='Optional'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and DeploymentAction='Nothing'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and CategoryIDs contains '0fa1201d-4330-4fa8-8ae9-b877473b6441'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and CategoryIDs='0fa1201d-4330-4fa8-8ae9-b877473b6441'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and CategoryIDs contains 'bad'",
		L"UpdateID!='00000000-0000-0000-0000-000000000000' and UpdateID='00000000-0000-0000-0000-000000000000'",
		L"UpdateID='bad'",
		L"UpdateID=''",
		L"(UpdateID='00000000-0000-0000-0000-000000000000')",
		L"(UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=0)",
		L"(UpdateID='00000000-0000-0000-0000-000000000000') and IsHidden=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' or UpdateID='00000000-0000-0000-0000-000000000000'",
		L"(UpdateID='00000000-0000-0000-0000-000000000000') or (UpdateID='00000000-0000-0000-0000-000000000000')",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=0 or UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=1",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and (IsHidden=0 or IsHidden=1)",
		L"( UpdateID='00000000-0000-0000-0000-000000000000' ) ",
		L"((UpdateID='00000000-0000-0000-0000-000000000000'))",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and",
		L"and UpdateID='00000000-0000-0000-0000-000000000000'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' UpdateID='00000000-0000-0000-0000-000000000000'",
		L"UpdateID='00000000-0000-0000-0000-000000000000',IsHidden=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and not IsHidden=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and Title='x'",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsPotentiallySuperseded=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsBeta=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsMandatory=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsDownloaded=0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden<1",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden==0",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=00",
		L"UpdateID='00000000-0000-0000-0000-000000000000' and IsHidden=0;",
		L" ",
		L" UpdateID='00000000-0000-0000-0000-000000000000'",
	};
	for (int i = 0; i < ARRAYSIZE(all); ++i) {
		BSTR in = SysAllocString(all[i]); ISearchResult *found = NULL;
		const HRESULT result = lstrlenW(all[i]) > 1 ? IUpdateSearcher_Search(search, in, &found) : S_FALSE;
		note("criteria %ls %08lx\n", all[i], result);
		if (found) ISearchResult_Release(found);
		SysFreeString(in);
	}
}

static void searcher(IUpdateSession *session)
{
	static const WCHAR *const all[] = {L"CanAutomaticallyUpgradeService", L"ClientApplicationID", L"IncludePotentiallySupersededUpdates", L"ServerSelection", L"BeginSearch",
		L"EndSearch", L"EscapeString", L"QueryHistory", L"Search", L"Online", L"GetTotalHistoryCount", L"ServiceID", L"IgnoreDownloadPriority", L"SearchScope"};
	static const WCHAR *const escapes[] = {L"plain", L"it's", L"a\"b", L"a%b\\c", L""};
	IUpdateSearcher *search = NULL; VARIANT_BOOL flag = 7; ServerSelection server = 77; BSTR out = NULL; HRESULT result = IUpdateSession_CreateUpdateSearcher(session, &search);
	note("searcher %08lx\n", result);
	if (!search) return;
	names("searcher", (IDispatch *)search, all, ARRAYSIZE(all));
	result = IUpdateSearcher_get_CanAutomaticallyUpgradeService(search, &flag); note("upgrade %08lx %d\n", result, flag);
	flag = 7; result = IUpdateSearcher_get_IncludePotentiallySupersededUpdates(search, &flag); note("superseded %08lx %d\n", result, flag);
	flag = 7; result = IUpdateSearcher_get_Online(search, &flag); note("online %08lx %d\n", result, flag);
	result = IUpdateSearcher_get_ServerSelection(search, &server); note("server %08lx %d\n", result, server);
	result = IUpdateSearcher_get_ServiceID(search, &out); text("service", result, out); out = NULL;
	result = IUpdateSearcher_get_ClientApplicationID(search, &out); text("client", result, out);
	for (int i = 0; i < ARRAYSIZE(escapes); ++i) {
		BSTR in = SysAllocString(escapes[i]); out = NULL; result = IUpdateSearcher_EscapeString(search, in, &out); text("escape", result, out); SysFreeString(in);
	}
	result = IUpdateSearcher_put_ServerSelection(search, 9); note("bad server %08lx\n", result);
	result = IUpdateSearcher_put_Online(search, VARIANT_FALSE); note("offline %08lx\n", result);
	static const WCHAR *const criteria[] = {L"IsInstalled=2", L"nonsense", L"IsInstalled=0 and", L"UpdateID='00000000-0000-0000-0000-000000000000'"};
	for (int i = 0; i < ARRAYSIZE(criteria); ++i) {
		BSTR in = SysAllocString(criteria[i]); ISearchResult *found = NULL; result = IUpdateSearcher_Search(search, in, &found);
		note("search %ls %08lx %d\n", criteria[i], result, found != NULL);
		if (found) {
			OperationResultCode code = 77; ICategoryCollection *roots = NULL; IUpdateCollection *updates = NULL; IUpdateExceptionCollection *warnings = NULL; LONG count = -1;
			result = ISearchResult_get_ResultCode(found, &code); note("code %08lx %d\n", result, code);
			result = ISearchResult_get_RootCategories(found, &roots); note("roots %08lx %d\n", result, roots != NULL);
			if (roots) { result = ICategoryCollection_get_Count(roots, &count); note("roots count %08lx\n", result); ICategoryCollection_Release(roots); }
			result = ISearchResult_get_Warnings(found, &warnings); note("warnings %08lx %d\n", result, warnings != NULL);
			if (warnings) { count = -1; result = IUpdateExceptionCollection_get_Count(warnings, &count); note("warnings count %08lx %ld\n", result, count); IUpdateExceptionCollection_Release(warnings); }
			result = ISearchResult_get_Updates(found, &updates); note("updates %08lx %d\n", result, updates != NULL);
			if (updates) { collection(updates); IUpdateCollection_Release(updates); }
			ISearchResult_Release(found);
		}
		SysFreeString(in);
	}
	criteria_rules(search);
	face("searcher2", (IUnknown *)search, &searcher2_id);
	void *newer = NULL;
	if (SUCCEEDED(IUpdateSearcher_QueryInterface(search, &searcher3_id, &newer))) {
		int scope = 77;
		flag = 7; result = SLOT(newer, 25, void *, VARIANT_BOOL *)(newer, &flag); note("ignore %08lx %d\n", result, flag);
		result = SLOT(newer, 27, void *, int *)(newer, &scope); note("scope %08lx %d\n", result, scope);
		result = SLOT(newer, 28, void *, int)(newer, 9); note("bad scope %08lx\n", result);
		result = SLOT(newer, 28, void *, int)(newer, 2); scope = 77; SLOT(newer, 27, void *, int *)(newer, &scope); note("user scope %08lx %d\n", result, scope);
		SLOT(newer, 28, void *, int)(newer, 1);
		IUnknown_Release((IUnknown *)newer);
	}
	{
		BSTR in = SysAllocString(L"UpdateID='00000000-0000-0000-0000-000000000000'"); VARIANT state, back; ISearchJob *job = NULL; ISearchResult *found = NULL;
		V_VT(&state) = VT_I4; V_I4(&state) = 42; VariantInit(&back);
		result = IUpdateSearcher_BeginSearch(search, in, NULL, state, &job); note("begin %08lx %d\n", result, job != NULL);
		if (job) {
			static const WCHAR *const members[] = {L"AsyncState", L"IsCompleted", L"CleanUp", L"RequestAbort"};
			names("job", (IDispatch *)job, members, ARRAYSIZE(members));
			result = ISearchJob_get_AsyncState(job, &back); {
				note("state %08lx", result);
				note(" %d", V_VT(&back));
				note(" %ld", V_I4(&back));
				note("\n");
			}
			result = IUpdateSearcher_EndSearch(search, job, &found); note("end %08lx %d\n", result, found != NULL);
			flag = 7; result = ISearchJob_get_IsCompleted(job, &flag); note("completed %08lx %d\n", result, flag);
			if (found) ISearchResult_Release(found);
			found = NULL; result = IUpdateSearcher_EndSearch(search, job, &found); note("end again %08lx %d\n", result, found != NULL);
			if (found) ISearchResult_Release(found);
			result = ISearchJob_RequestAbort(job); note("abort %08lx\n", result);
			result = ISearchJob_CleanUp(job); note("clean %08lx\n", result);
			ISearchJob_Release(job);
		}
		found = NULL; result = IUpdateSearcher_EndSearch(search, NULL, &found); note("end nothing %08lx\n", result);
		result = IUpdateSearcher_Search(search, NULL, &found); note("search nothing %08lx\n", result);
		result = IUpdateSearcher_Search(search, in, NULL); note("search nowhere %08lx\n", result);
		SysFreeString(in);
		in = SysAllocString(L"not an id"); result = IUpdateSearcher_put_ServiceID(search, in); text("bad service", result, in); in = NULL;
		IUpdateSearcher_get_ServiceID(search, &in); text("service", 0, in);
	}
	LONG total = -1; result = IUpdateSearcher_GetTotalHistoryCount(search, &total); note("history %08lx %d\n", result, total >= 0);
	IUpdateHistoryEntryCollection *history = NULL; result = IUpdateSearcher_QueryHistory(search, 0, 0, &history); note("history none %08lx %d\n", result, history != NULL);
	if (history) IUpdateHistoryEntryCollection_Release(history);
	history = NULL; result = IUpdateSearcher_QueryHistory(search, -1, 1, &history); note("history before %08lx %d\n", result, history != NULL);
	if (history) IUpdateHistoryEntryCollection_Release(history);
	IUpdateSearcher_Release(search);
}

static void installing(IUpdateSession *session)
{
	static const WCHAR *const downloads[] = {L"ClientApplicationID", L"IsForced", L"Priority", L"Updates", L"BeginDownload", L"Download", L"EndDownload"};
	static const WCHAR *const installs[] = {L"ClientApplicationID", L"IsForced", L"ParentHwnd", L"ParentWindow", L"Updates", L"BeginInstall", L"BeginUninstall", L"EndInstall", L"EndUninstall",
		L"Install", L"RunWizard", L"IsBusy", L"Uninstall", L"AllowSourcePrompts", L"RebootRequiredBeforeInstallation", L"ForceQuiet"};
	IUpdateDownloader *downloader = NULL; IUpdateInstaller *installer = NULL; IUpdateCollection *updates = NULL; VARIANT_BOOL flag = 7; DownloadPriority priority = 77; HRESULT result;
	result = IUpdateSession_CreateUpdateDownloader(session, &downloader); note("downloader %08lx\n", result);
	if (downloader) {
		IDownloadResult *done = NULL;
		names("downloader", (IDispatch *)downloader, downloads, ARRAYSIZE(downloads));
		result = IUpdateDownloader_get_IsForced(downloader, &flag); note("forced %08lx %d\n", result, flag);
		result = IUpdateDownloader_get_Priority(downloader, &priority); note("priority %08lx %d\n", result, priority);
		result = IUpdateDownloader_put_Priority(downloader, 9); note("bad priority %08lx\n", result);
		result = IUpdateDownloader_get_Updates(downloader, &updates); note("updates %08lx %d\n", result, updates != NULL);
		result = IUpdateDownloader_Download(downloader, &done); note("download %08lx %d\n", result, done != NULL);
		result = IUpdateDownloader_put_Updates(downloader, NULL); note("no updates %08lx\n", result);
		IUpdateCollection *empty = NULL; CoCreateInstance(&collection_class, NULL, CLSCTX_INPROC_SERVER, &IID_IUpdateCollection, (void **)&empty);
		result = IUpdateDownloader_put_Updates(downloader, empty); note("empty updates %08lx\n", result);
		done = NULL; result = IUpdateDownloader_Download(downloader, &done); note("download %08lx %d\n", result, done != NULL);
		if (done) IDownloadResult_Release(done);
		IUpdateCollection *kept = NULL; result = IUpdateDownloader_get_Updates(downloader, &kept); note("kept %08lx %d\n", result, kept == empty);
		if (kept) IUpdateCollection_Release(kept);
		if (empty) IUpdateCollection_Release(empty);
		if (updates) IUpdateCollection_Release(updates);
		IUpdateDownloader_Release(downloader);
	}
	result = IUpdateSession_CreateUpdateInstaller(session, &installer); note("installer %08lx\n", result);
	if (installer) {
		HWND parent = (HWND)7; IInstallationResult *done = NULL; IUnknown *window = NULL;
		names("installer", (IDispatch *)installer, installs, ARRAYSIZE(installs));
		flag = 7; result = IUpdateInstaller_get_IsForced(installer, &flag); note("forced %08lx %d\n", result, flag);
		flag = 7; result = IUpdateInstaller_get_IsBusy(installer, &flag); note("busy %08lx %d\n", result, flag);
		flag = 7; result = IUpdateInstaller_get_AllowSourcePrompts(installer, &flag); note("prompts %08lx %d\n", result, flag);
		flag = 7; result = IUpdateInstaller_get_RebootRequiredBeforeInstallation(installer, &flag); note("reboot before %08lx %d\n", result, flag);
		result = IUpdateInstaller_get_ParentHwnd(installer, &parent); note("parent %08lx %d\n", result, parent == NULL);
		result = IUpdateInstaller_get_ParentWindow(installer, &window); note("window %08lx %d\n", result, window == NULL);
		updates = NULL; result = IUpdateInstaller_get_Updates(installer, &updates); note("updates %08lx %d\n", result, updates != NULL);
		result = IUpdateInstaller_Install(installer, &done); note("install %08lx %d\n", result, done != NULL);
		result = IUpdateInstaller_Uninstall(installer, &done); note("uninstall %08lx %d\n", result, done != NULL);
		IUpdateCollection *empty = NULL; CoCreateInstance(&collection_class, NULL, CLSCTX_INPROC_SERVER, &IID_IUpdateCollection, (void **)&empty);
		result = IUpdateInstaller_put_Updates(installer, empty); note("empty updates %08lx\n", result);
		done = NULL; result = IUpdateInstaller_Install(installer, &done); note("install %08lx %d\n", result, done != NULL);
		if (done) IInstallationResult_Release(done);
		if (empty) IUpdateCollection_Release(empty);
		face("installer2", (IUnknown *)installer, &installer2_id); face("installer4", (IUnknown *)installer, &installer4_id);
		if (updates) IUpdateCollection_Release(updates);
		IUpdateInstaller_Release(installer);
	}
}

static void session(void)
{
	static const WCHAR *const all[] = {L"ClientApplicationID", L"ReadOnly", L"WebProxy", L"CreateUpdateSearcher", L"CreateUpdateDownloader", L"CreateUpdateInstaller", L"UserLocale", L"CreateUpdateServiceManager"};
	IUpdateSession *self = NULL; IWebProxy *proxy = NULL; VARIANT_BOOL flag = 7; BSTR out = NULL; HRESULT result;
	if (FAILED(CoCreateInstance(&CLSID_UpdateSession, NULL, CLSCTX_INPROC_SERVER, &IID_IUpdateSession, (void **)&self))) return;
	names("session", (IDispatch *)self, all, ARRAYSIZE(all));
	result = IUpdateSession_get_ReadOnly(self, &flag); note("read only %08lx %d\n", result, flag);
	result = IUpdateSession_get_ClientApplicationID(self, &out); text("client", result, out);
	BSTR name = SysAllocString(L"Sample program"); result = IUpdateSession_put_ClientApplicationID(self, name); note("named %08lx\n", result); SysFreeString(name);
	out = NULL; result = IUpdateSession_get_ClientApplicationID(self, &out); text("client", result, out);
	result = IUpdateSession_get_WebProxy(self, &proxy); note("proxy %08lx %d\n", result, proxy != NULL);
	if (proxy) {
		static const WCHAR *const members[] = {L"Address", L"BypassList", L"BypassProxyOnLocal", L"ReadOnly", L"UserName", L"SetPassword", L"PromptForCredentials", L"PromptForCredentialsFromHwnd", L"AutoDetect"};
		names("proxy", (IDispatch *)proxy, members, ARRAYSIZE(members));
		out = NULL; result = IWebProxy_get_Address(proxy, &out); text("address", result, out);
		out = NULL; result = IWebProxy_get_UserName(proxy, &out); text("user", result, out);
		flag = 7; result = IWebProxy_get_AutoDetect(proxy, &flag); note("detect %08lx %d\n", result, flag);
		flag = 7; result = IWebProxy_get_BypassProxyOnLocal(proxy, &flag); note("local %08lx %d\n", result, flag);
		flag = 7; result = IWebProxy_get_ReadOnly(proxy, &flag); note("read only %08lx %d\n", result, flag);
		IWebProxy_Release(proxy);
	}
	face("session2", (IUnknown *)self, &session2_id); face("session3", (IUnknown *)self, &session3_id);
	void *newer = NULL;
	if (SUCCEEDED(IUpdateSession_QueryInterface(self, &session3_id, &newer))) {
		LCID locale = 0; IUnknown *manager = NULL;
		result = SLOT(newer, 15, void *, LCID *)(newer, &locale); {
			note("locale %08lx", result);
			note(" %d", locale == GetUserDefaultLCID());
			note("\n");
		}
		result = SLOT(newer, 16, void *, LCID)(newer, 0x410); SLOT(newer, 15, void *, LCID *)(newer, &locale); note("italian %08lx %lx\n", result, locale);
		result = SLOT(newer, 17, void *, IUnknown **)(newer, &manager); note("manager %08lx %d\n", result, manager != NULL);
		if (manager) IUnknown_Release(manager);
		IUnknown_Release((IUnknown *)newer);
	}
	searcher(self);
	installing(self);
	IUpdateSession_Release(self);
}

static void strings(void)
{
	static const WCHAR *const all[] = {L"Item", L"_NewEnum", L"Count", L"ReadOnly", L"Add", L"Clear", L"Copy", L"Insert", L"RemoveAt"};
	IStringCollection *list = NULL, *copy = NULL; LONG at = 77; VARIANT_BOOL flag = 7; BSTR out, word = SysAllocString(L"one"), other = SysAllocString(L"two"); IUnknown *walk = NULL;
	HRESULT result = CoCreateInstance(&strings_class, NULL, CLSCTX_INPROC_SERVER, &IID_IStringCollection, (void **)&list);
	note("strings %08lx\n", result);
	if (!list) return;
	names("strings", (IDispatch *)list, all, ARRAYSIZE(all));
	result = IStringCollection_get_ReadOnly(list, &flag); note("read only %08lx %d\n", result, flag);
	result = IStringCollection_Add(list, word, &at); note("add %08lx %ld\n", result, at);
	result = IStringCollection_Add(list, other, NULL); note("add nowhere %08lx\n", result);
	result = IStringCollection_Add(list, NULL, &at); note("add nothing %08lx %ld\n", result, at);
	result = IStringCollection_Insert(list, 0, other); note("insert %08lx\n", result);
	result = IStringCollection_Insert(list, 9, other); note("insert far %08lx\n", result);
	result = IStringCollection_Insert(list, -1, other); note("insert before %08lx\n", result);
	result = IStringCollection_put_Item(list, 1, other); note("put %08lx\n", result);
	result = IStringCollection_put_Item(list, 9, other); note("put far %08lx\n", result);
	result = IStringCollection_get_Count(list, &at); note("count %08lx %ld\n", result, at);
	for (LONG i = -1; i < 5; ++i) { out = NULL; result = IStringCollection_get_Item(list, i, &out); text("item", result, out); }
	result = IStringCollection_Copy(list, &copy); note("copy %08lx\n", result);
	result = IStringCollection_RemoveAt(list, 9); note("remove far %08lx\n", result);
	result = IStringCollection_RemoveAt(list, 0); note("remove %08lx\n", result);
	result = IStringCollection_Clear(list); IStringCollection_get_Count(list, &at); note("clear %08lx %ld\n", result, at);
	if (copy) {
		flag = 7; IStringCollection_get_ReadOnly(copy, &flag); IStringCollection_get_Count(copy, &at); note("copy has %ld %d\n", at, flag);
		result = IStringCollection_get__NewEnum(copy, &walk); note("walk %08lx\n", result);
		if (walk) {
			IEnumVARIANT *items = NULL; VARIANT value; ULONG got = 0; VariantInit(&value);
			result = IUnknown_QueryInterface(walk, &IID_IEnumVARIANT, (void **)&items); note("items %08lx\n", result);
			while (items && IEnumVARIANT_Next(items, 1, &value, &got) == S_OK) { {
				note("value %d", V_VT(&value));
				note(" %ls", V_VT(&value) == VT_BSTR && V_BSTR(&value) ? V_BSTR(&value) : L"");
				note("\n");
			} VariantClear(&value); }
			if (items) IEnumVARIANT_Release(items);
			IUnknown_Release(walk);
		}
		IStringCollection_Release(copy);
	}
	IStringCollection_Release(list); SysFreeString(word); SysFreeString(other);
}

static void lists(void)
{
	IUpdateCollection *updates = NULL; IWebProxy *proxy = NULL; IUnknown *manager = NULL; HRESULT result; LONG at = 77;
	result = CoCreateInstance(&collection_class, NULL, CLSCTX_INPROC_SERVER, &IID_IUpdateCollection, (void **)&updates);
	note("updates %08lx\n", result);
	if (updates) {
		result = IUpdateCollection_Insert(updates, 0, NULL); note("insert nothing %08lx\n", result);
		result = IUpdateCollection_get_Item(updates, 0, NULL); note("item nowhere %08lx\n", result);
		result = IUpdateCollection_get_Count(updates, NULL); note("count nowhere %08lx\n", result);
		collection(updates); IUpdateCollection_Release(updates);
	}
	result = CoCreateInstance(&proxy_class, NULL, CLSCTX_INPROC_SERVER, &IID_IWebProxy, (void **)&proxy); note("proxy %08lx\n", result);
	if (proxy) {
		BSTR address = SysAllocString(L"http://proxy.example:8080"), out = NULL; IStringCollection *bypass = NULL; VARIANT_BOOL flag = 7;
		result = IWebProxy_put_Address(proxy, address); IWebProxy_get_Address(proxy, &out); text("address", result, out);
		IWebProxy_get_AutoDetect(proxy, &flag); note("detect after %d\n", flag);
		result = IWebProxy_put_AutoDetect(proxy, VARIANT_FALSE); IWebProxy_get_AutoDetect(proxy, &flag); note("undetect %08lx %d\n", result, flag);
		result = IWebProxy_put_BypassProxyOnLocal(proxy, VARIANT_TRUE); IWebProxy_get_BypassProxyOnLocal(proxy, &flag); note("local %08lx %d\n", result, flag);
		result = IWebProxy_put_UserName(proxy, address); out = NULL; IWebProxy_get_UserName(proxy, &out); text("user", result, out);
		result = IWebProxy_SetPassword(proxy, address); note("password %08lx\n", result);
		result = IWebProxy_get_BypassList(proxy, &bypass); note("bypass %08lx %d\n", result, bypass != NULL);
		if (bypass) IStringCollection_Release(bypass);
		bypass = NULL; CoCreateInstance(&strings_class, NULL, CLSCTX_INPROC_SERVER, &IID_IStringCollection, (void **)&bypass);
		IStringCollection_Add(bypass, address, &at);
		result = IWebProxy_put_BypassList(proxy, bypass); note("bypass set %08lx\n", result); IStringCollection_Release(bypass);
		bypass = NULL; result = IWebProxy_get_BypassList(proxy, &bypass); at = 77; flag = 7;
		if (bypass) { IStringCollection_get_Count(bypass, &at); IStringCollection_get_ReadOnly(bypass, &flag); IStringCollection_Release(bypass); }
		note("bypass now %08lx %ld %d\n", result, at, flag);
		result = IWebProxy_put_BypassList(proxy, NULL); note("bypass none %08lx\n", result);
		SysFreeString(address); IWebProxy_Release(proxy);
	}
	result = CoCreateInstance(&services_class, NULL, CLSCTX_INPROC_SERVER, &services2_id, (void **)&manager); note("services %08lx\n", result);
	if (manager) {
		static const WCHAR *const all[] = {L"Services", L"AddService", L"RegisterServiceWithAU", L"RemoveService", L"UnregisterServiceWithAU", L"AddScanPackageService", L"SetOption",
			L"ClientApplicationID", L"QueryServiceRegistration", L"AddService2"};
		static const WCHAR *const ids[] = {L"9482f4b4-e343-43b6-b170-9a65bc822c77", L"00000000-0000-0000-0000-000000000001", L"bad"};
		IDispatch *list = NULL;
		names("services", (IDispatch *)manager, all, ARRAYSIZE(all));
		result = SLOT(manager, 7, void *, IDispatch **)(manager, &list); note("list %08lx\n", result);
		if (list) {
			result = SLOT(list, 9, void *, LONG *)(list, &at); note("some %08lx %d\n", result, at > 0);
			for (LONG i = 0; i < at; ++i) {
				IDispatch *service = NULL; BSTR id = NULL; VARIANT_BOOL flags[6] = {7, 7, 7, 7, 7, 7}; BSTR texts[4] = {0}; HRESULT results[10]; DATE dates[2] = {0}; VARIANT certificate; IUnknown *urls = NULL;
				VariantInit(&certificate); SLOT(list, 7, void *, LONG, IDispatch **)(list, i, &service);
				if (!service) continue;
				SLOT(service, 15, void *, BSTR *)(service, &id);
				if (id && !lstrcmpiW(id, ids[0])) {
					results[0] = SLOT(service, 7, void *, BSTR *)(service, &texts[0]); results[1] = SLOT(service, 8, void *, VARIANT *)(service, &certificate);
					results[2] = SLOT(service, 9, void *, DATE *)(service, &dates[0]); results[3] = SLOT(service, 10, void *, VARIANT_BOOL *)(service, &flags[0]);
					results[4] = SLOT(service, 11, void *, VARIANT_BOOL *)(service, &flags[1]); results[5] = SLOT(service, 12, void *, DATE *)(service, &dates[1]);
					results[6] = SLOT(service, 13, void *, VARIANT_BOOL *)(service, &flags[2]); results[7] = SLOT(service, 14, void *, IUnknown **)(service, &urls);
					results[8] = SLOT(service, 16, void *, VARIANT_BOOL *)(service, &flags[3]); results[9] = SLOT(service, 17, void *, VARIANT_BOOL *)(service, &flags[4]);
					note("service %ls", id);
					note(" %ls", texts[0]);
					note(" certificate %d", V_VT(&certificate));
					note(" expires %d", (int)dates[0]);
					note(" issued %d", (int)dates[1]);
					note(" urls %d", urls != NULL);
					note("\n");
					note("managed %d registered %d windows %d package %d can %d\n", flags[0], flags[1], flags[2], flags[3], flags[4]);
					for (int r = 0; r < 10; ++r) note("%08lx ", results[r]);
					result = SLOT(service, 18, void *, BSTR *)(service, &texts[1]); text("url", result, texts[1]);
					result = SLOT(service, 19, void *, BSTR *)(service, &texts[2]); text("prefix", result, texts[2]);
					SysFreeString(texts[0]); VariantClear(&certificate); if (urls) IUnknown_Release(urls);
				}
				SysFreeString(id); IDispatch_Release(service);
			}
			IDispatch_Release(list);
		}
		for (int i = 0; i < ARRAYSIZE(ids); ++i) {
			BSTR id = SysAllocString(ids[i]), said = NULL; IDispatch *registration = NULL; int state = 77; VARIANT_BOOL flag = 7;
			result = SLOT(manager, 16, void *, BSTR, IDispatch **)(manager, id, &registration); note("registration %ls %08lx %d\n", ids[i], result, registration != NULL);
			if (registration) {
				result = SLOT(registration, 7, void *, int *)(registration, &state); note("state %08lx %d\n", result, state);
				result = SLOT(registration, 8, void *, BSTR *)(registration, &said); text("id", result, said);
				result = SLOT(registration, 9, void *, VARIANT_BOOL *)(registration, &flag); note("pending %08lx %d\n", result, flag);
				IUnknown *service = NULL; result = SLOT(registration, 10, void *, IUnknown **)(registration, &service); note("its service %08lx %d\n", result, service != NULL);
				if (service) IUnknown_Release(service);
				IDispatch_Release(registration);
			}
			SysFreeString(id);
		}
		IUnknown_Release(manager);
	}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	classes(); automatic(); agent(); session(); strings(); lists();
	CoUninitialize();
	measured_end();
}

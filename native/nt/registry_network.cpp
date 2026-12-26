// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "registry.h"

namespace raven {

// What the firewall's library registers: the classes setups and scripts let their programs through with.
void NativeRegistry::register_network_classes(const value_store &store)
{
	if (holds(u"HKEY_CLASSES_ROOT\\HNetCfg.FwPolicy2\\CLSID"))
		return;
	seeding = true;
	static constexpr std::pair<const char16_t *, const char16_t *> classes[] = {{u"HNetCfg.FwPolicy2", u"{E2B3C97F-6AE1-41AC-817A-F6F92166D7DD}"},
		{u"HNetCfg.FwRule", u"{2C5BC43E-3369-4C33-AB0C-BE9469677AF4}"}, {u"HNetCfg.FwMgr", u"{304CE942-6E39-40D8-943A-B913C40C9CD4}"},
		{u"HNetCfg.FwAuthorizedApplication", u"{EC9846B3-2762-4A6B-A214-6ACB603462D2}"}, {u"HNetCfg.FwOpenPort", u"{0CA545C6-37AD-4A6C-BF92-9F7610067EF5}"},
		{u"HNetCfg.FwProduct", u"{9D745ED8-C514-4D1D-BF42-751FED2D5AC7}"}, {u"HNetCfg.FwProducts", u"{CC19079B-8272-4D73-BB70-CDB533527B61}"}};
	for (const auto &[name, clsid] : classes) {
		for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
			const auto path = view + u"CLSID\\" + clsid;
			describe(store, path, {{u"", name}});
			describe(store, path + u"\\InprocServer32", {{u"", view.empty() ? u"C:\\Windows\\System32\\hnetcfg.dll" : u"C:\\Windows\\SysWOW64\\hnetcfg.dll"},
				{u"ThreadingModel", u"Both"}});
			describe(store, path + u"\\ProgID", {{u"", name}});
		}
		describe(store, std::u16string(name) + u"\\CLSID", {{u"", clsid}});
	}
	seeding = false;
	save();
}

// Classes of a library under names with and without a version, for programs of either width.
void NativeRegistry::register_versioned_classes(const value_store &store, const char16_t *library, const char16_t *model,
	std::span<const std::pair<const char16_t *, const char16_t *>> classes)
{
	if (holds(u"HKEY_CLASSES_ROOT\\" + std::u16string(classes.back().first) + u"\\CLSID"))
		return;
	seeding = true;
	for (const auto &[name, clsid] : classes) {
		for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
			const auto path = view + u"CLSID\\" + clsid;
			describe(store, path, {{u"", name}});
			describe(store, path + u"\\InprocServer32", {{u"", (view.empty() ? u"C:\\Windows\\System32\\" : u"C:\\Windows\\SysWOW64\\") + std::u16string(library)},
				{u"ThreadingModel", model}});
			describe(store, path + u"\\ProgID", {{u"", std::u16string(name) + u".1"}});
			describe(store, path + u"\\VersionIndependentProgID", {{u"", name}});
		}
		for (const std::u16string version : {u"", u".1"})
			describe(store, name + version + u"\\CLSID", {{u"", clsid}});
	}
	seeding = false;
	save();
}

// What the scripting side of the management instrumentation registers, and the name winmgmts its monikers begin with.
void NativeRegistry::register_management_classes(const value_store &store)
{
	static constexpr std::pair<const char16_t *, const char16_t *> classes[] = {{u"WbemScripting.SWbemLocator", u"{76A64158-CB41-11D1-8B02-00600806D9B6}"},
		{u"WbemScripting.SWbemNamedValueSet", u"{9AED384E-CE8B-11D1-8B05-00600806D9B6}"}, {u"WbemScripting.SWbemObjectPath", u"{5791BC26-CE9C-11D1-97BF-0000F81E849C}"},
		{u"WbemScripting.SWbemLastError", u"{C2FEEEAC-CFCD-11D1-8B05-00600806D9B6}"}, {u"WbemScripting.SWbemSink", u"{75718C9A-F029-11D1-A1AC-00C04FB6C223}"},
		{u"WbemScripting.SWbemDateTime", u"{47DFBE54-CF76-11D3-B38F-00105A1F473A}"}, {u"WbemScripting.SWbemRefresher", u"{D269BF5C-D9C1-11D3-B38F-00105A1F473A}"},
		{u"WINMGMTS", u"{172BDDF8-CEEA-11D1-8B05-00600806D9B6}"}};
	register_versioned_classes(store, u"wbemdisp.dll", u"Apartment", classes);
}

// What the update agent registers.
void NativeRegistry::register_update_classes(const value_store &store)
{
	static constexpr std::pair<const char16_t *, const char16_t *> classes[] = {{u"Microsoft.Update.AutoUpdate", u"{BFE18E9C-6D87-4450-B37C-E02F0B373803}"},
		{u"Microsoft.Update.Installer", u"{D2E0FE7F-D23E-48E1-93C0-6FA8CC346474}"}, {u"Microsoft.Update.Session", u"{4CB43D7F-7EEE-4906-8698-60DA1C38F2FE}"},
		{u"Microsoft.Update.SystemInfo", u"{C01B9BA0-BEA7-41BA-B604-D0A36F469133}"}, {u"Microsoft.Update.AgentInfo", u"{C2E88C2F-6F5B-4AAA-894B-55C847AD3A2D}"},
		{u"Microsoft.Update.Searcher", u"{B699E5E8-67FF-4177-88B0-3684A3388BFB}"}, {u"Microsoft.Update.Downloader", u"{5BAF654A-5A07-4264-A255-9FF54C7151E7}"},
		{u"Microsoft.Update.UpdateColl", u"{13639463-00DB-4646-803D-528026140D88}"}, {u"Microsoft.Update.StringColl", u"{72C97D74-7C3B-40AE-B77D-ABDB22EBA6FB}"},
		{u"Microsoft.Update.WebProxy", u"{650503CF-9108-4DDC-A2CE-6C2341E1C582}"}, {u"Microsoft.Update.ServiceManager", u"{F8D253D9-89A4-4DAA-87B6-1168369F0B21}"}};
	register_versioned_classes(store, u"wuapi.dll", u"Both", classes);
}

}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "registry.h"

namespace raven {

// What the libraries of data access register: the objects of ADO, the services of OLE DB and the provider over ODBC.
void NativeRegistry::register_data_access(const value_store &store)
{
	const std::u16string clsids = u"CLSID\\", drivers = u"Microsoft OLE DB Provider for ODBC Drivers", version = u"10.0.19041.1";
	const std::u16string provider = u"{C8B522CB-5CF3-11CE-ADE5-00AA0044773D}", library = u"{2A75196C-D9EB-4129-B803-931327F72D5C}";
	const std::u16string last = u"TypeLib\\" + library + u"\\2.8\\0\\win32";
	if (holds(u"HKEY_CLASSES_ROOT\\" + last))
		return;
	seeding = true;
	const auto write = [&](const std::u16string &path, const text_values &values) { describe(store, path, values); };
	// The class, the library, the name programs create it by and the version at the end of that name.
	static constexpr struct {
		const char16_t *clsid, *library, *title, *name, *version;
	} classes[] = {
		{u"{00000514-0000-0010-8000-00AA006D2EA4}", u"msado15.dll", u"ADODB.Connection", u"ADODB.Connection", u".6.0"},
		{u"{00000507-0000-0010-8000-00AA006D2EA4}", u"msado15.dll", u"ADODB.Command", u"ADODB.Command", u".6.0"},
		{u"{00000535-0000-0010-8000-00AA006D2EA4}", u"msado15.dll", u"ADODB.Recordset", u"ADODB.Recordset", u".6.0"},
		{u"{0000050B-0000-0010-8000-00AA006D2EA4}", u"msado15.dll", u"ADODB.Parameter", u"ADODB.Parameter", u".6.0"},
		{u"{00000560-0000-0010-8000-00AA006D2EA4}", u"msado15.dll", u"ADODB.Record", u"ADODB.Record", u".6.0"},
		{u"{00000566-0000-0010-8000-00AA006D2EA4}", u"msado15.dll", u"ADODB.Stream", u"ADODB.Stream", u".6.0"},
		{u"{2206CDB0-19C1-11D1-89E0-00C04FD7A829}", u"oledb32.dll", u"MSDAINITIALIZE Class", u"MSDAINITIALIZE", u".1"},
		{u"{2206CDB2-19C1-11D1-89E0-00C04FD7A829}", u"oledb32.dll", u"Data Links", u"DataLinks", u""},
		{u"{C8B522D1-5CF3-11CE-ADE5-00AA0044773D}", u"oledb32.dll", u"OLE DB Conversion Library", u"MSDADC", u".1"},
		{u"{C8B522CF-5CF3-11CE-ADE5-00AA0044773D}", u"oledb32.dll", u"Extended Error Service", u"MSDAER", u".1"},
		{u"{C8B522CB-5CF3-11CE-ADE5-00AA0044773D}", u"msdasql.dll", u"MSDASQL", u"MSDASQL", u".1"},
		{u"{C8B522CC-5CF3-11CE-ADE5-00AA0044773D}", u"msdasql.dll", u"MSDASQL Error Lookup", u"MSDASQLErrorLookup", u".1"},
	};
	for (const auto &[clsid, file, title, name, numbered] : classes) {
		const std::u16string full = std::u16string(name) + numbered;
		for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
			const auto path = view + clsids + clsid;
			write(path, {{u"", title}});
			write(path + u"\\InprocServer32", {{u"", (view.empty() ? u"C:\\Windows\\System32\\" : u"C:\\Windows\\SysWOW64\\") + std::u16string(file)},
				{u"ThreadingModel", u"Both"}});
			write(path + u"\\ProgID", {{u"", full}});
			write(path + u"\\VersionIndependentProgID", {{u"", name}});
		}
		write(std::u16string(name) + u"\\CLSID", {{u"", clsid}});
		if (full != name) {
			write(std::u16string(name) + u"\\CurVer", {{u"", full}});
			write(full + u"\\CLSID", {{u"", clsid}});
		}
		// Programs of the time ask for the version they were made with.
		if (full.starts_with(u"ADODB."))
			write(std::u16string(name) + u".2.8\\CLSID", {{u"", clsid}});
	}
	for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
		// By this key a provider is one in the lists of the dialogs, and by the other the texts of its errors are found.
		write(view + clsids + provider + u"\\OLE DB Provider", {{u"", drivers}});
		write(view + clsids + provider + u"\\ExtendedErrors\\{C8B522CC-5CF3-11CE-ADE5-00AA0044773D}", {{u"", u"MSDASQL Error Lookup"}});
		// Installers look here for whether data access is there and how old it is.
		write(u"SOFTWARE\\" + view + u"Microsoft\\DataAccess", {{u"FullInstallVer", version}, {u"Version", version}});
	}
	write(u"TypeLib\\" + library + u"\\2.8", {{u"", u"Microsoft ActiveX Data Objects 2.8 Library"}});
	write(u"TypeLib\\" + library + u"\\2.8\\0\\win64", {{u"", u"C:\\Windows\\System32\\msado15.dll"}});
	write(last, {{u"", u"C:\\Windows\\SysWOW64\\msado15.dll"}});
	seeding = false;
	save();
}

}

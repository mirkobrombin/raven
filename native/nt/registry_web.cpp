// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "registry.h"

namespace raven {

// What the libraries of web pages and help files register: their classes and the protocols that serve the pages.
void NativeRegistry::register_web_classes(const value_store &store)
{
	if (holds(u"HKEY_CLASSES_ROOT\\PROTOCOLS\\Handler\\ms-its"))
		return;
	seeding = true;
	// The class, the library, the title, and the name programs create it by, if there is one.
	static constexpr struct {
		const char16_t *clsid, *library, *title, *name;
	} classes[] = {
		{u"{5D02926A-212E-11D0-9DF9-00A0C922E6EC}", u"itss.dll", u"Microsoft InfoTech IStorage System", u"MSITFS1.0"},
		{u"{9D148290-B9C8-11D0-A4CC-0000F80149F6}", u"itss.dll", u"Microsoft InfoTech IStorage for Win32 Files", u"MSITStore"},
		{u"{9D148291-B9C8-11D0-A4CC-0000F80149F6}", u"itss.dll", u"Microsoft InfoTech Protocol for IE 4.0", u"MSITStore1.0"},
		{u"{25336920-03F9-11CF-8FD0-00AA00686F13}", u"mshtml.dll", u"HTML Document", u"htmlfile"},
		{u"{3050F5C8-98B5-11CF-BB82-00AA00BDCE0B}", u"mshtml.dll", u"HTML Application", u"htafile"},
		{u"{3050F3D9-98B5-11CF-BB82-00AA00BDCE0B}", u"mshtml.dll", u"MHTML Document", u"mhtmlfile"},
		{u"{3050F3BC-98B5-11CF-BB82-00AA00BDCE0B}", u"mshtml.dll", u"Microsoft HTML Resource Pluggable Protocol", nullptr},
		{u"{3050F406-98B5-11CF-BB82-00AA00BDCE0B}", u"mshtml.dll", u"Microsoft HTML About Pluggable Protocol", nullptr},
		{u"{ADB880A6-D8FF-11CF-9377-00AA003B7A11}", u"hhctrl.ocx", u"HHCtrl Object", u"Internet.HHCtrl.1"},
		{u"{52A2AAAE-085D-4187-97EA-8C30DB990436}", u"hhctrl.ocx", u"HHCtrl Object", u"Internet.HHCtrl"},
	};
	for (const auto &[clsid, file, title, name] : classes) {
		for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
			const auto path = view + u"CLSID\\" + clsid;
			describe(store, path, {{u"", title}});
			describe(store, path + u"\\InprocServer32", {{u"", (view.empty() ? u"C:\\Windows\\System32\\" : u"C:\\Windows\\SysWOW64\\") + std::u16string(file)},
				{u"ThreadingModel", file == std::u16string_view(u"itss.dll") ? u"Both" : u"Apartment"}});
			if (name)
				describe(store, path + u"\\ProgID", {{u"", name}});
		}
		if (name)
			describe(store, std::u16string(name) + u"\\CLSID", {{u"", clsid}});
	}
	// The names of the browser control, whose class is among the runtime's own.
	for (const std::u16string name : {u"Shell.Explorer", u"Shell.Explorer.2"}) {
		describe(store, name, {{u"", u"Microsoft Web Browser"}});
		describe(store, name + u"\\CLSID", {{u"", u"{8856F961-340A-11D0-A96B-00C04FD705A2}"}});
	}
	describe(store, u"PROTOCOLS\\Handler\\res", {{u"", u"res: Asynchronous Pluggable Protocol Handler"},
		{u"CLSID", u"{3050F3BC-98B5-11CF-BB82-00AA00BDCE0B}"}});
	describe(store, u"PROTOCOLS\\Handler\\about", {{u"", u"about: Asynchronous Pluggable Protocol Handler"},
		{u"CLSID", u"{3050F406-98B5-11CF-BB82-00AA00BDCE0B}"}});
	// The kinds of files, with what opens them, and what names the class for a page a server sends.
	static constexpr struct {
		const char16_t *extension, *kind, *type, *title, *command;
	} files[] = {
		{u".htm", u"htmlfile", u"text/html", u"HTML Document", nullptr},
		{u".html", u"htmlfile", u"text/html", u"HTML Document", nullptr},
		{u".hta", u"htafile", u"application/hta", u"HTML Application", u"C:\\Windows\\System32\\mshta.exe \"%1\" %*"},
		{u".chm", u"chm.file", nullptr, u"Compiled HTML Help file", u"\"C:\\Windows\\hh.exe\" %1"},
	};
	for (const auto &[extension, kind, type, title, command] : files) {
		describe(store, extension, {{u"", kind}});
		if (type)
			describe(store, extension, {{u"Content Type", type}});
		describe(store, kind, {{u"", title}});
		if (command)
			describe(store, std::u16string(kind) + u"\\shell\\open\\command", {{u"", command}});
	}
	describe(store, u"MIME\\Database\\Content Type\\text/html", {{u"CLSID", u"{25336920-03F9-11CF-8FD0-00AA00686F13}"}, {u"Extension", u".htm"}});
	for (const char16_t *scheme : {u"its", u"ms-its"})
		describe(store, std::u16string(u"PROTOCOLS\\Handler\\") + scheme, {{u"", u"its: Asynchronous Pluggable Protocol Handler"},
			{u"CLSID", u"{9D148291-B9C8-11D0-A4CC-0000F80149F6}"}});
	seeding = false;
	save();
}

}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "registry.h"

namespace raven {

// The classes of the shell, of COM itself, of web addresses and of the older XAudio2. Those the runtime makes on its own are found without the registry, but
// programs also look a class up there to know whether the system has it.
void NativeRegistry::register_shell_classes(const value_store &store)
{
	if (holds(u"HKEY_CLASSES_ROOT\\CLSID\\{3AD05575-8857-4850-9277-11B85BDB8E09}\\InprocServer32"))
		return;
	seeding = true;
	static constexpr struct {
		const char16_t *clsid, *library, *title;
	} classes[] = {
		{u"{00000303-0000-0000-C000-000000000046}", u"ole32.dll", u"FileMoniker"},
		{u"{00000304-0000-0000-C000-000000000046}", u"ole32.dll", u"ItemMoniker"},
		{u"{00000305-0000-0000-C000-000000000046}", u"ole32.dll", u"AntiMoniker"},
		{u"{00000306-0000-0000-C000-000000000046}", u"ole32.dll", u"PointerMoniker"},
		{u"{00000309-0000-0000-C000-000000000046}", u"ole32.dll", u"CompositeMoniker"},
		{u"{0000031A-0000-0000-C000-000000000046}", u"ole32.dll", u"ClassMoniker"},
		{u"{00000323-0000-0000-C000-000000000046}", u"ole32.dll", u"StdGlobalInterfaceTable"},
		{u"{0000034B-0000-0000-C000-000000000046}", u"ole32.dll", u"GlobalOptions"},
		{u"{0002E005-0000-0000-C000-000000000046}", u"ole32.dll", u"Component Categories Manager"},
		{u"{DC1C5A9C-E88A-4DDE-A5A1-60F82A20AEF7}", u"comdlg32.dll", u"File Open Dialog"},
		{u"{C0B4E2F3-BA21-4773-8DBA-335EC946EB8B}", u"comdlg32.dll", u"File Save Dialog"},
		{u"{00021400-0000-0000-C000-000000000046}", u"shell32.dll", u"Desktop"},
		{u"{00021401-0000-0000-C000-000000000046}", u"shell32.dll", u"Shortcut"},
		{u"{0010890E-8789-413C-ADBC-48F5B511B3AF}", u"shell32.dll", u"User Notification"},
		{u"{06622D85-6856-4460-8DE1-A81921B41C4B}", u"shell32.dll", u"Open Control Panel"},
		{u"{13709620-C279-11CE-A49E-444553540000}", u"shell32.dll", u"Shell Automation Service"},
		{u"{1968106D-F3B5-44CF-890E-116FCB9ECEF1}", u"shell32.dll", u"Application Association Registration UI"},
		{u"{2D3468C1-36A7-43B6-AC24-D3F02FD9607A}", u"shell32.dll", u"Enumerable Object Collection"},
		{u"{3AD05575-8857-4850-9277-11B85BDB8E09}", u"shell32.dll", u"Copy/Move/Rename/Delete/Link Object"},
		{u"{4657278A-411B-11D2-839A-00C04FD918D0}", u"shell32.dll", u"Shell Drag and Drop helper"},
		{u"{4DF0C730-DF9D-4AE3-9153-AA6B82E9795A}", u"shell32.dll", u"Known Folder Manager"},
		{u"{56FDF344-FD6D-11D0-958A-006097C9A090}", u"shell32.dll", u"Taskbar Communication"},
		{u"{591209C7-767B-42B2-9FBA-44EE4615F2C7}", u"shell32.dll", u"Application Registration"},
		{u"{77F10CF0-3DB5-4966-B520-B7C54FD35ED6}", u"shell32.dll", u"Destination List"},
		{u"{86BEC222-30F2-47E0-9F25-60D11CD75C28}", u"shell32.dll", u"Application Document Lists"},
		{u"{86C14003-4D6B-4EF3-A7B4-0506663B2E68}", u"shell32.dll", u"Application Destinations"},
		{u"{9BA05972-F6A8-11CF-A442-00A0C90A8F39}", u"shell32.dll", u"ShellWindows"},
		{u"{AA509086-5CA9-4C25-8F95-589D3C07B48A}", u"shell32.dll", u"Virtual Desktop Manager"},
		{u"{C2CF3110-460E-4FC1-B9D0-8A1C0C9CC4BD}", u"shell32.dll", u"Desktop Wallpaper"},
		{u"{F8383852-FCD3-11D1-A6B9-006097DF5BD4}", u"shell32.dll", u"Progress Dialog"},
		{u"{79EAC9E0-BAF9-11CE-8C82-00AA004BA90B}", u"urlmon.dll", u"URL Moniker"},
		{u"{79EAC9E2-BAF9-11CE-8C82-00AA004BA90B}", u"urlmon.dll", u"http: Asynchronous Pluggable Protocol Handler"},
		{u"{79EAC9E3-BAF9-11CE-8C82-00AA004BA90B}", u"urlmon.dll", u"ftp: Asynchronous Pluggable Protocol Handler"},
		{u"{79EAC9E5-BAF9-11CE-8C82-00AA004BA90B}", u"urlmon.dll", u"https: Asynchronous Pluggable Protocol Handler"},
		{u"{79EAC9E6-BAF9-11CE-8C82-00AA004BA90B}", u"urlmon.dll", u"mk: Asynchronous Pluggable Protocol Handler"},
		{u"{79EAC9E7-BAF9-11CE-8C82-00AA004BA90B}", u"urlmon.dll", u"file:, local: Asynchronous Pluggable Protocol Handler"},
		{u"{7B8A2D94-0AC9-11D1-896C-00C04FB6BFC4}", u"urlmon.dll", u"Security Manager"},
		{u"{7B8A2D95-0AC9-11D1-896C-00C04FB6BFC4}", u"urlmon.dll", u"URL Zone Manager"},
		{u"{DF2FCE13-25EC-45BB-9D4C-CECD47C2430C}", u"urlmon.dll", u"CUri"},
		{u"{FBF23B40-E3F0-101B-8488-00AA003E56F8}", u"ieframe.dll", u"Internet Shortcut"},
		{u"{A65B8071-3BFE-4213-9A5B-491DA4461CA7}", u"dxdiagn.dll", u"DxDiagProvider"},
		{u"{4516EC43-8F20-11D0-9B6D-0000C0781BC3}", u"d3dxof.dll", u"DirectX File"},
		{u"{529A9E6B-6587-4F23-AB9E-9C7D683E3C50}", u"msctf.dll", u"TF_ThreadMgr"},
		{u"{33C53A50-F456-4884-B049-85FD643ECFED}", u"msctf.dll", u"TF_InputProcessorProfiles"},
		{u"{A4B544A1-438D-4B41-9325-869523E2D6C7}", u"msctf.dll", u"TF_CategoryMgr"},
		{u"{3CE74DE4-53D3-4D74-8B83-431B3828BA53}", u"msctf.dll", u"TF_DisplayAttributeMgr"},
		{u"{EBB08C45-6C4A-4FDC-AE53-4EB8C4C7DB8E}", u"msctf.dll", u"TF_LangBarMgr"},
		{u"{B9931692-A2B3-4FAB-BF33-9EC6F9FB96AC}", u"msctf.dll", u"TF_LangBarItemMgr"},
		{u"{FAC23F48-31F5-45A8-B49B-5225D61401AA}", u"xaudio2_0.dll", u"XAudio2"},
		{u"{FAC23F48-31F5-45A8-B49B-5225D61401DB}", u"xaudio2_0.dll", u"XAudio2Debug"},
		{u"{C0C56F46-29B1-44E9-9939-A32CE86867E2}", u"xaudio2_0.dll", u"AudioVolumeMeter"},
		{u"{6F6EA3A9-2CF5-41CF-91C1-2170B1540063}", u"xaudio2_0.dll", u"AudioReverb"},
		{u"{E21A7345-EB21-468E-BE50-804DB97CF708}", u"xaudio2_1.dll", u"XAudio2"},
		{u"{F7A76C21-53D4-46BB-AC53-8B459CAE46BD}", u"xaudio2_1.dll", u"XAudio2Debug"},
		{u"{C1E3F122-A2EA-442C-854F-20D98F8357A1}", u"xaudio2_1.dll", u"AudioVolumeMeter"},
		{u"{F4769300-B949-4DF9-B333-00D33932E9A6}", u"xaudio2_1.dll", u"AudioReverb"},
		{u"{B802058A-464A-42DB-BC10-B650D6F2586A}", u"xaudio2_2.dll", u"XAudio2"},
		{u"{97DFB7E7-5161-4015-87A9-C79E6A1952CC}", u"xaudio2_2.dll", u"XAudio2Debug"},
		{u"{F5CA7B34-8055-42C0-B836-216129EB7E30}", u"xaudio2_2.dll", u"AudioVolumeMeter"},
		{u"{629CF0DE-3ECC-41E7-9926-F7E43EEBEC51}", u"xaudio2_2.dll", u"AudioReverb"},
		{u"{4C5E637A-16C7-4DE3-9C46-5ED22181962D}", u"xaudio2_3.dll", u"XAudio2"},
		{u"{EF0AA05D-8075-4E5D-BEAD-45BE0C3CCBB3}", u"xaudio2_3.dll", u"XAudio2Debug"},
		{u"{E180344B-AC83-4483-959E-18A5C56A5E19}", u"xaudio2_3.dll", u"AudioVolumeMeter"},
		{u"{9CAB402C-1D37-44B4-886D-FA4F36170A4C}", u"xaudio2_3.dll", u"AudioReverb"},
		{u"{03219E78-5BC3-44D1-B92E-F63D89CC6526}", u"xaudio2_4.dll", u"XAudio2"},
		{u"{4256535C-1EA4-4D4B-8AD5-F9DB762ECA9E}", u"xaudio2_4.dll", u"XAudio2Debug"},
		{u"{C7338B95-52B8-4542-AA79-42EB016C8C1C}", u"xaudio2_4.dll", u"AudioVolumeMeter"},
		{u"{8BB7778B-645B-4475-9A73-1DE3170BD3AF}", u"xaudio2_4.dll", u"AudioReverb"},
		{u"{4C9B6DDE-6809-46E6-A278-9B6A97588670}", u"xaudio2_5.dll", u"XAudio2"},
		{u"{715BDD1A-AA82-436B-B0FA-6ACEA39BD0A1}", u"xaudio2_5.dll", u"XAudio2Debug"},
		{u"{2139E6DA-C341-4774-9AC3-B4E026347F64}", u"xaudio2_5.dll", u"AudioVolumeMeter"},
		{u"{D06DF0D0-8518-441E-822F-5451D5C595B8}", u"xaudio2_5.dll", u"AudioReverb"},
		{u"{3EDA9B49-2085-498B-9BB2-39A6778493DE}", u"xaudio2_6.dll", u"XAudio2"},
		{u"{47199894-7CC2-444D-9873-CED2562CC60E}", u"xaudio2_6.dll", u"XAudio2Debug"},
		{u"{E48C5A3F-93EF-43BB-A092-2C7CEB946F27}", u"xaudio2_6.dll", u"AudioVolumeMeter"},
		{u"{CECEC95A-D894-491A-BEE3-5E106FB59F2D}", u"xaudio2_6.dll", u"AudioReverb"},
		{u"{5A508685-A254-4FBA-9B82-9A24B00306AF}", u"xaudio2_7.dll", u"XAudio2"},
		{u"{DB05EA35-0329-4D4B-A53A-6DEAD03D3852}", u"xaudio2_7.dll", u"XAudio2Debug"},
		{u"{CAC1105F-619B-4D04-831A-44E1CBF12D57}", u"xaudio2_7.dll", u"AudioVolumeMeter"},
		{u"{6A93130E-1D53-41D1-A9CF-E758800BB179}", u"xaudio2_7.dll", u"AudioReverb"},
		{u"{0AA000AA-F404-11D9-BD7A-0010DC4F8F81}", u"xactengine2_0.dll", u"XACT Engine"},
		{u"{1F1B577E-5E5A-4E8A-BA73-C657EA8E8598}", u"xactengine2_1.dll", u"XACT Engine"},
		{u"{C60FAE90-4183-4A3F-B2F7-AC1DC49B0E5C}", u"xactengine2_2.dll", u"XACT Engine"},
		{u"{1138472B-D187-44E9-81F2-AE1B0E7785F1}", u"xactengine2_3.dll", u"XACT Engine"},
		{u"{BC3E0FC6-2E0D-4C45-BC61-D9C328319BD8}", u"xactengine2_4.dll", u"XACT Engine"},
		{u"{54B68BC7-3A45-416B-A8C9-19BF19EC1DF5}", u"xactengine2_5.dll", u"XACT Engine"},
		{u"{3A2495CE-31D0-435B-8CCF-E9F0843FD960}", u"xactengine2_6.dll", u"XACT Engine"},
		{u"{CD0D66EC-8057-43F5-ACBD-66DFB36FD78C}", u"xactengine2_7.dll", u"XACT Engine"},
		{u"{77C56BF4-18A1-42B0-88AF-5072CE814949}", u"xactengine2_8.dll", u"XACT Engine"},
		{u"{343E68E6-8F82-4A8D-A2DA-6E9A944B378C}", u"xactengine2_9.dll", u"XACT Engine"},
		{u"{65D822A4-4799-42C6-9B18-D26CF66DD320}", u"xactengine2_10.dll", u"XACT Engine"},
		{u"{3B80EE2A-B0F5-4780-9E30-90CB39685B03}", u"xactengine3_0.dll", u"XACT Engine"},
		{u"{962F5027-99BE-4692-A468-85802CF8DE61}", u"xactengine3_1.dll", u"XACT Engine"},
		{u"{D3332F02-3DD0-4DE9-9AEC-20D85C4111B6}", u"xactengine3_2.dll", u"XACT Engine"},
		{u"{94C1AFFA-66E7-4961-9521-CFDEF3128D4F}", u"xactengine3_3.dll", u"XACT Engine"},
		{u"{0977D092-2D95-4E43-8D42-9DDCC2545ED5}", u"xactengine3_4.dll", u"XACT Engine"},
		{u"{074B110F-7F58-4743-AEA5-12F15B5074ED}", u"xactengine3_5.dll", u"XACT Engine"},
		{u"{248D8A3B-6256-44D3-A018-2AC96C459F47}", u"xactengine3_6.dll", u"XACT Engine"},
		{u"{BCC782BC-6492-4C22-8C35-F5D72FE73C6E}", u"xactengine3_7.dll", u"XACT Engine"},
	};
	for (const auto &[clsid, library, title] : classes)
		for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
			const auto path = view + u"CLSID\\" + clsid;
			describe(store, path, {{u"", title}});
			describe(store, path + u"\\InprocServer32", {{u"", (view.empty() ? u"C:\\Windows\\System32\\" : u"C:\\Windows\\SysWOW64\\") + std::u16string(library)},
				{u"ThreadingModel", u"Both"}});
		}
	// What scripts create by name: the shell and an HTTP client.
	for (const char16_t *name : {u"Shell.Application", u"Shell.Application.1"}) {
		describe(store, name, {{u"", u"Shell Automation Service"}});
		describe(store, std::u16string(name) + u"\\CLSID", {{u"", u"{13709620-C279-11CE-A49E-444553540000}"}});
	}
	// The files of Internet shortcuts, which the browser's library opens.
	describe(store, u".url", {{u"", u"InternetShortcut"}});
	describe(store, u"InternetShortcut", {{u"", u"Internet Shortcut"}, {u"IsShortcut", u""}, {u"NeverShowExt", u""}});
	describe(store, u"InternetShortcut\\CLSID", {{u"", u"{FBF23B40-E3F0-101B-8488-00AA003E56F8}"}});
	describe(store, u"InternetShortcut\\shell\\open\\command", {{u"", u"\"C:\\Windows\\System32\\rundll32.exe\" \"C:\\Windows\\System32\\ieframe.dll\",OpenURL %l"}});
	for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
		const auto path = view + u"CLSID\\{2087C2F4-2CEF-4953-A8AB-66779B670495}";
		describe(store, path, {{u"", u"WinHttpRequest Component version 5.1"}});
		describe(store, path + u"\\InprocServer32", {{u"", view.empty() ? u"C:\\Windows\\System32\\winhttpcom.dll" : u"C:\\Windows\\SysWOW64\\winhttpcom.dll"},
			{u"ThreadingModel", u"Apartment"}});
		describe(store, path + u"\\ProgID", {{u"", u"WinHttp.WinHttpRequest.5.1"}});
	}
	describe(store, u"WinHttp.WinHttpRequest.5.1", {{u"", u"WinHttpRequest Component version 5.1"}});
	describe(store, u"WinHttp.WinHttpRequest.5.1\\CLSID", {{u"", u"{2087C2F4-2CEF-4953-A8AB-66779B670495}"}});
	// The font and the picture that controls keep as objects.
	static constexpr struct {
		const char16_t *clsid, *name, *title;
	} ole_objects[] = {{u"{0BE35203-8F91-11CE-9DE3-00AA004BB851}", u"StdFont", u"Standard Font"},
		{u"{0BE35204-8F91-11CE-9DE3-00AA004BB851}", u"StdPicture", u"Standard Picture"}};
	for (const auto &[clsid, name, title] : ole_objects) {
		for (const std::u16string view : {u"", u"Wow6432Node\\"}) {
			const auto path = view + u"CLSID\\" + clsid;
			describe(store, path, {{u"", title}});
			describe(store, path + u"\\InprocServer32", {{u"", view.empty() ? u"C:\\Windows\\System32\\oleaut32.dll" : u"C:\\Windows\\SysWOW64\\oleaut32.dll"},
				{u"ThreadingModel", u"Both"}});
			describe(store, path + u"\\ProgID", {{u"", name}});
		}
		describe(store, name, {{u"", title}});
		describe(store, std::u16string(name) + u"\\CLSID", {{u"", clsid}});
	}
	static constexpr std::pair<const char16_t *, const char16_t *> schemes[] = {{u"http", u"{79EAC9E2-BAF9-11CE-8C82-00AA004BA90B}"},
		{u"ftp", u"{79EAC9E3-BAF9-11CE-8C82-00AA004BA90B}"}, {u"https", u"{79EAC9E5-BAF9-11CE-8C82-00AA004BA90B}"},
		{u"mk", u"{79EAC9E6-BAF9-11CE-8C82-00AA004BA90B}"}, {u"file", u"{79EAC9E7-BAF9-11CE-8C82-00AA004BA90B}"},
		{u"local", u"{79EAC9E7-BAF9-11CE-8C82-00AA004BA90B}"}};
	for (const auto &[scheme, clsid] : schemes)
		describe(store, std::u16string(u"PROTOCOLS\\Handler\\") + scheme, {{u"", std::u16string(scheme) + u": Asynchronous Pluggable Protocol Handler"},
			{u"CLSID", clsid}});
	// The categories every system has, by the languages their names are in.
	static constexpr std::pair<const char16_t *, const char16_t *> categories[] = {{u"{00021490-0000-0000-C000-000000000046}", u"Desktop Bands"},
		{u"{00021492-0000-0000-C000-000000000046}", u"Desk Bands"}, {u"{00021493-0000-0000-C000-000000000046}", u"Internet Explorer Bars"},
		{u"{00021494-0000-0000-C000-000000000046}", u"Communication Bands"}, {u"{40FC6ED4-2438-11CF-A3DB-080036F12502}", u"Controls"},
		{u"{40FC6ED5-2438-11CF-A3DB-080036F12502}", u"Automation Objects"}, {u"{7DD95801-9882-11CF-9FA9-00AA006C42C4}", u"Controls that are safely scriptable"},
		{u"{7DD95802-9882-11CF-9FA9-00AA006C42C4}", u"Controls safely initializable from persistent data"}};
	for (const auto &[category, title] : categories)
		describe(store, std::u16string(u"Component Categories\\") + category, {{u"409", title}});
	seeding = false;
	save();
}

}

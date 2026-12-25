#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace raven {

// Public export names of a Windows system library, empty when Raven knows no such library.
std::span<const std::string_view> system_export_names(std::string_view dll);
// Whether a name of the native API component is one of ntdll.dll itself, and not of a library above it that the component serves too.
bool native_api_name(std::string_view name);
// The name a function answers under: a Zw name of ntdll.dll is the service's Nt name.
std::string service_name(std::string_view library, std::string_view name);
// What kernelbase.dll alone has of the native API component, which the public lists of names do not know.
inline constexpr std::string_view kernelbase_only[]{"VirtualAlloc2", "VirtualAlloc2FromApp", "VerifyPackageFullName",
	"VerifyPackageFamilyName", "VerifyPackageId", "VerifyPackageRelativeApplicationId", "VerifyApplicationUserModelId"};
// Names that Windows also publishes under a fixed ordinal, which programs may import without a name.
std::span<const std::pair<std::string_view, uint16_t>> system_export_ordinals(std::string_view dll);
// The stdcall argument words of a function of a 32-bit system library, from the library's own decorated symbol; UINT32_MAX when it has none
// (a function that is not stdcall, or that the library does not export).
uint32_t system_export_words(std::string_view dll, std::string_view name);
// Every library with a name list, in lower case with its ".dll" suffix.
std::span<const std::string_view> system_library_names();
// Core runtime libraries that a copy in the program's folder never replaces.
inline constexpr std::string_view core_system_libraries[]{"ntdll.dll", "kernel32.dll", "kernelbase.dll", "user32.dll", "gdi32.dll",
	"comctl32.dll", "advapi32.dll", "msvcrt.dll", "ucrtbase.dll", "ole32.dll", "oleaut32.dll", "combase.dll", "rpcrt4.dll",
	"shell32.dll", "shlwapi.dll", "setupapi.dll", "comdlg32.dll"};
// The system libraries that graphics wrappers (DXVK, ReShade) and mod loaders ship beside a program, whose copy there loads instead of the
// runtime's own.
inline constexpr std::string_view program_replaceable_libraries[]{"d3d8.dll", "d3d9.dll", "d3d10core.dll", "d3d11.dll", "dxgi.dll", "ddraw.dll",
	"dinput.dll", "dinput8.dll", "winmm.dll", "dsound.dll", "version.dll", "xinput1_3.dll", "xinput1_4.dll"};
// Whether a copy of the library in the program's folder loads instead of the runtime's: one of program_replaceable_libraries, or, with
// RAVEN_PREFER_LOCAL_DLLS=1, any other system library outside core_system_libraries.
bool program_may_replace(std::string_view dll);
// Whether the runtime answers for the library: one it has functions for, or one of its components. What such a library lacks is the
// runtime's gap and not the program's mistake.
bool runtime_answers(std::string_view dll);
// The system libraries the runtime ships as guest components beside itself (in x86/ for 32-bit programs), which are loaded from there
// whatever copies a program ships or an installer leaves in the system directory.
inline constexpr std::string_view runtime_components[]{"msi.dll", "cabinet.dll", "sxs.dll", "rpcrt4.dll", "msxml3.dll", "libxslt.dll", "atl100.dll",
	"libjpeg.dll", "libtiff.dll", "propsys.dll", "mlang.dll", "windowscodecs.dll", "gdiplus.dll", "urlmon.dll", "riched20.dll", "msftedit.dll", "msvfw32.dll", "advpack.dll", "mspatcha.dll", "vbscript.dll", "scrrun.dll", "wshom.ocx", "jscript.dll",
	"mscoree.dll", "taskschd.dll", "webservices.dll", "hlink.dll", "oleacc.dll", "hid.dll", "ncrypt.dll", "wininet.dll", "icu.dll", "icuuc.dll", "icuin.dll", "raven-accprop.dll", "raven-deployment.dll", "raven-netlist.dll", "raven-bits.dll", "raven-uisettings.dll", "bcp47langs.dll", "bcp47mrm.dll", "ninput.dll", "dcomp.dll", "dcompi.dll", "raven-twinapi.dll", "coremessaging.dll", "coremessagingxp.dll", "microsoft.internal.frameworkudk.dll",
	"microsoft.ui.windowing.core.dll", "xmllite.dll", "d3dcompiler_47.dll", "windows.ui.xaml.dll",
	"winsqlite3.dll", "avrt.dll", "mfplat.dll", "raven-msacm32.dll", "mmdevapi.dll", "resampledmo.dll", "winscard.dll", "winusb.dll", "tbs.dll", "authz.dll", "credui.dll", "cryptui.dll", "dxva2.dll", "mf.dll", "evr.dll", "mfreadwrite.dll", "quartz.dll", "devenum.dll", "qedit.dll", "dmime.dll", "dmusic.dll", "dmloader.dll", "dmband.dll", "dmstyle.dll", "dmcompos.dll", "dswave.dll", "dplayx.dll", "dplay.dll", "dpnet.dll", "dpnaddr.dll", "dpnlobby.dll", "msxml6.dll", "msxml4.dll", "wldap32.dll", "odbc32.dll", "odbccp32.dll", "oledb32.dll", "itss.dll", "hnetcfg.dll", "hhctrl.ocx", "raven-html.dll", "mshtml.dll", "msdasql.dll", "msado15.dll", "mapi32.dll", "tapi32.dll", "bluetoothapis.dll", "bthprops.cpl", "fontsub.dll", "dhcpcsvc6.dll", "msdmo.dll", "rtutils.dll", "snmpapi.dll", "wlanapi.dll", "qwave.dll", "virtdisk.dll", "newdev.dll", "fltlib.dll", "clusapi.dll", "wimgapi.dll", "mprapi.dll", "davclnt.dll", "fwpuclnt.dll", "rasdlg.dll", "amsi.dll", "wldp.dll", "wofutil.dll", "winbrand.dll", "magnification.dll", "cryptnet.dll", "wtsapi32.dll", "powrprof.dll", "cryptsp.dll", "sechost.dll", "netutils.dll", "srvcli.dll", "wkscli.dll", "samcli.dll", "logoncli.dll", "dsrole.dll", "browcli.dll", "schedcli.dll", "mssip32.dll", "softpub.dll", "olepro32.dll", "schannel.dll", "avifil32.dll", "mfplay.dll", "lz32.dll", "dhcpcsvc.dll", "avicap32.dll", "ndfapi.dll", "tdh.dll", "cryptbase.dll", "raven-web.dll", "raven-appx.dll", "raven-wmi.dll", "raven-ieframe.dll", "raven-webengine.dll", "xaudio2_9.dll"};
// The runtime's components that stand in for a library only when the program does not ship its own: the common controls, DirectSound
// and DirectInput.
inline constexpr std::string_view fallback_components[]{"comctl32.dll", "dsound.dll", "dinput8.dll"};

}

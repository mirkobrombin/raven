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
	"VerifyPackageFamilyName", "VerifyPackageId", "VerifyPackageRelativeApplicationId", "VerifyApplicationUserModelId",
	"RegisterAppStateChangeNotification", "UnregisterAppStateChangeNotification"};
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
inline constexpr std::string_view runtime_components[]{"msi.dll", "cabinet.dll", "sxs.dll", "rpcrt4.dll", "msxml3.dll", "libxslt.dll", "atl100.dll", "atl.dll",
	"libjpeg.dll", "libtiff.dll", "propsys.dll", "mlang.dll", "windowscodecs.dll", "gdiplus.dll", "urlmon.dll", "riched20.dll", "msftedit.dll", "msvfw32.dll", "advpack.dll", "mspatcha.dll", "vbscript.dll", "scrrun.dll", "wshom.ocx", "msscript.ocx", "jscript.dll",
	"mscoree.dll", "taskschd.dll", "mstask.dll", "dxcore.dll", "raven-dxinterop.dll", "raven-clinterop.dll", "dsdmo.dll", "webservices.dll", "hlink.dll", "oleacc.dll", "hid.dll", "ncrypt.dll", "wininet.dll", "icu.dll", "icuuc.dll", "icuin.dll", "raven-accprop.dll", "raven-deployment.dll", "raven-netlist.dll", "raven-bits.dll", "raven-uisettings.dll", "bcp47langs.dll", "bcp47mrm.dll", "ninput.dll", "wintab32.dll", "dcomp.dll", "dcompi.dll", "raven-twinapi.dll", "coremessaging.dll", "coremessagingxp.dll", "microsoft.internal.frameworkudk.dll",
	"microsoft.ui.windowing.core.dll", "xmllite.dll", "d3dcompiler_47.dll", "windows.ui.xaml.dll",
	"wing32.dll", "url.dll", "winnls32.dll", "dciman32.dll", "vdmdbg.dll", "nddeapi.dll", "sfc_os.dll", "riched32.dll", "wmi.dll", "icmp.dll",
	"coml2.dll", "srclient.dll", "mapistub.dll", "ieframe.dll", "shdocvw.dll", "esent.dll", "samlib.dll", "regapi.dll", "utildll.dll", "resutils.dll", "feclient.dll", "sas.dll",
	"scarddlg.dll", "svrapi.dll", "query.dll", "traffic.dll",
	"faultrep.dll", "xolehlp.dll", "initpki.dll", "cryptdll.dll", "mscat32.dll", "mssign32.dll", "acledit.dll", "objsel.dll", "aclui.dll", "compstui.dll",
	"serialui.dll", "msident.dll", "cryptdlg.dll", "ntprint.dll", "adsldp.dll", "sti.dll",
	"dxdiagn.dll", "wbemdisp.dll", "d3dxof.dll", "d3d10.dll", "msctf.dll",
	"winsqlite3.dll", "dbghelp.dll", "imagehlp.dll", "dbgcore.dll", "dbgeng.dll", "winhttpcom.dll", "raven-shelldisp.dll", "avrt.dll", "mfplat.dll", "mfh264enc.dll", "rtworkq.dll", "imapi2.dll", "t2embed.dll", "prntvpt.dll", "inetmib1.dll", "mgmtapi.dll", "wsnmp32.dll", "ksuser.dll", "linkinfo.dll", "msasn1.dll", "comcat.dll", "actxprxy.dll", "explorerframe.dll", "browseui.dll", "wuapi.dll", "raven-msacm32.dll", "imaadp32.acm", "msadp32.acm", "msg711.acm", "msgsm32.acm", "l3codeca.acm", "mmdevapi.dll", "resampledmo.dll", "mp3dmod.dll", "winscard.dll", "winusb.dll", "tbs.dll", "authz.dll", "credui.dll", "cryptui.dll", "dxva2.dll", "mf.dll", "evr.dll", "mfreadwrite.dll", "wmvcore.dll", "quartz.dll", "devenum.dll", "qcap.dll", "qedit.dll", "amstream.dll", "ddraw.dll", "msrle32.dll", "msvidc32.dll", "iccvid.dll", "msyuv.dll", "iyuv_32.dll", "tsbyuv.dll", "mciavi32.dll", "mciqtz32.dll", "dmime.dll", "dmusic.dll", "dmloader.dll", "dmband.dll", "dmstyle.dll", "dmcompos.dll", "dswave.dll", "dplayx.dll", "dplay.dll", "dpnet.dll", "dpnaddr.dll", "dpnlobby.dll", "msxml6.dll", "msxml4.dll", "wldap32.dll", "odbc32.dll", "odbccp32.dll", "oledb32.dll", "itss.dll", "hnetcfg.dll", "hhctrl.ocx", "raven-html.dll", "mshtml.dll", "msdasql.dll", "msado15.dll", "mapi32.dll", "tapi32.dll", "bluetoothapis.dll", "bthprops.cpl", "fontsub.dll", "dhcpcsvc6.dll", "msdmo.dll", "rtutils.dll", "snmpapi.dll", "wlanapi.dll", "qwave.dll", "virtdisk.dll", "newdev.dll", "fltlib.dll", "clusapi.dll", "wimgapi.dll", "mprapi.dll", "davclnt.dll", "fwpuclnt.dll", "rasdlg.dll", "amsi.dll", "wldp.dll", "wofutil.dll", "winbrand.dll", "magnification.dll", "cryptnet.dll", "wtsapi32.dll", "powrprof.dll", "cryptsp.dll", "sechost.dll", "netutils.dll", "srvcli.dll", "wkscli.dll", "samcli.dll", "logoncli.dll", "dsrole.dll", "browcli.dll", "schedcli.dll", "mssip32.dll", "softpub.dll", "olepro32.dll", "schannel.dll", "avifil32.dll", "mfplay.dll", "mfmediaengine.dll", "lz32.dll", "dhcpcsvc.dll", "avicap32.dll", "ndfapi.dll", "tdh.dll", "cryptbase.dll", "raven-web.dll", "raven-appx.dll", "raven-wmi.dll", "raven-ieframe.dll", "raven-webengine.dll", "xaudio2_9.dll"};
// Whether the runtime brings its own library of this name to every program: one of runtime_components, or the C runtime.
bool runtime_brings(std::string_view dll);
// The runtime's components that stand in for a library only when the program does not ship its own: the common controls, DirectSound,
// DirectInput, the playing cards, the manager of scanners, and the C++ libraries of Visual C++ 6.
inline constexpr std::string_view fallback_components[]{"comctl32.dll", "dsound.dll", "dinput8.dll", "dinput.dll", "ctl3d32.dll", "cards.dll", "twain_32.dll", "twaindsm.dll",
	"msvcp60.dll", "msvcirt.dll"};
// The DirectX libraries and C runtimes of one version, which programs ship or have the redistributable install: the runtime's answer when nobody did.
inline constexpr std::string_view versioned_components[]{
	"xaudio2_0.dll", "xaudio2_1.dll", "xaudio2_2.dll", "xaudio2_3.dll", "xaudio2_4.dll", "xaudio2_5.dll", "xaudio2_6.dll", "xaudio2_7.dll",
	"xactengine2_0.dll", "xactengine2_1.dll", "xactengine2_2.dll", "xactengine2_3.dll", "xactengine2_4.dll", "xactengine2_5.dll", "xactengine2_6.dll", "xactengine2_7.dll", "xactengine2_8.dll", "xactengine2_9.dll",
	"xactengine2_10.dll", "xactengine3_0.dll", "xactengine3_1.dll", "xactengine3_2.dll", "xactengine3_3.dll", "xactengine3_4.dll", "xactengine3_5.dll", "xactengine3_6.dll", "xactengine3_7.dll",
	"xaudio2_8.dll", "x3daudio1_0.dll", "x3daudio1_1.dll", "x3daudio1_2.dll", "x3daudio1_3.dll", "x3daudio1_4.dll", "x3daudio1_5.dll",
	"x3daudio1_6.dll", "x3daudio1_7.dll", "xapofx1_1.dll", "xapofx1_2.dll", "xapofx1_3.dll", "xapofx1_4.dll", "xapofx1_5.dll", "atl80.dll", "atl90.dll", "atl110.dll", "d3dcompiler_33.dll",
	"d3dcompiler_34.dll", "d3dcompiler_35.dll", "d3dcompiler_36.dll", "d3dcompiler_37.dll", "d3dcompiler_38.dll", "d3dcompiler_39.dll",
	"d3dcompiler_40.dll", "d3dcompiler_41.dll", "d3dcompiler_42.dll", "d3dcompiler_43.dll", "d3dcompiler_46.dll",
	"d3dx9_24.dll", "d3dx9_25.dll", "d3dx9_26.dll", "d3dx9_27.dll", "d3dx9_28.dll", "d3dx9_29.dll", "d3dx9_30.dll", "d3dx9_31.dll", "d3dx9_32.dll",
	"d3dx9_33.dll", "d3dx9_34.dll", "d3dx9_35.dll", "d3dx9_36.dll", "d3dx9_37.dll", "d3dx9_38.dll", "d3dx9_39.dll", "d3dx9_40.dll", "d3dx9_41.dll",
	"d3dx9_42.dll", "d3dx9_43.dll",
	"d3dx10_33.dll", "d3dx10_34.dll", "d3dx10_35.dll", "d3dx10_36.dll", "d3dx10_37.dll", "d3dx10_38.dll", "d3dx10_39.dll", "d3dx10_40.dll",
	"d3dx10_41.dll", "d3dx10_42.dll", "d3dx10_43.dll", "d3dx11_42.dll", "d3dx11_43.dll",
	// The runtime and C++ libraries of Visual C++.
	"msvcr70.dll", "msvcr71.dll", "msvcr80.dll", "msvcr90.dll", "msvcr100.dll", "msvcr110.dll", "msvcr120.dll", "msvcr120_app.dll", "msvcrtd.dll",
	"vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "msvcp140_atomic_wait.dll",
	"msvcp140_codecvt_ids.dll", "msvcp120.dll", "msvcp110.dll", "msvcp100.dll", "msvcp90.dll", "msvcp80.dll", "concrt140.dll",
	"vcomp.dll", "vcomp90.dll", "vcomp100.dll", "vcomp110.dll", "vcomp120.dll", "vcomp140.dll"};

}

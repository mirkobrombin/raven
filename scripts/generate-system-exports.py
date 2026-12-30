#!/usr/bin/env python3
"""Generate native/nt/system_exports.inc: the public export names of Windows system libraries.

Names come from the import libraries shipped with mingw-w64 (public-domain/ZPL headers and
definition files), so Raven never copies a Windows binary or another runtime's source.

usage: generate-system-exports.py OUTPUT.inc [ARGUMENTS.inc]

With a second path it also writes the stdcall argument words of every function, read from the decorated symbol names (_Name@bytes) of the
32-bit import libraries.
"""

from pathlib import Path
import re
import subprocess
import sys

LIBRARIES = """advapi32 bcrypt comctl32 comdlg32 crypt32 dwmapi gdi32 imm32 kernel32 ole32 oleaut32 psapi
sensapi setupapi shell32 shlwapi user32 uxtheme version winmm wintrust ws2_32 wsock32
bcryptprimitives cfgmgr32 dnsapi iphlpapi ntdll ktmw32 msimg32 mswsock netapi32 opengl32 glu32 pdh runtimeobject winspool ravenhost secur32 shcore userenv wevtapi winhttp
atlthunk usp10 sfc dsound combase wer uiautomationcore loadperf mpr shfolder oledlg normaliz slc sppc rstrtmgr wintypes
security sspicli ntdsapi activeds httpapi msacm32 mscms rasapi32 xinput1_1 xinput1_2 xinput1_3 xinput1_4 xinput9_1_0 xinputuap win32u opencl""".split()
# Real exports whose names begin with an underscore, which the generic filter drops.
# The interlocked functions are compiler intrinsics in the import libraries, yet kernel32 exports them and programs import them by name.
# The address waits live in kernelbase on Windows and in no kernel32 import library; Raven publishes them from kernel32 as its 32-bit side does.
INTERLOCKED = {"InterlockedIncrement": 1, "InterlockedDecrement": 1, "InterlockedExchange": 2, "InterlockedExchangeAdd": 2,
               "InterlockedCompareExchange": 3, "InterlockedCompareExchange64": 5}
EXTRA = {"runtimeobject": ["RoActivateInstance", "RoGetActivationFactory", "RoInitialize", "RoUninitialize", "RoOriginateError", "RoOriginateErrorW",
                           "RoGetAgileReference", "RoRegisterActivationFactories", "RoRevokeActivationFactories", "RoGetApartmentIdentifier"], "ws2_32": ["__WSAFDIsSet", "AcceptEx", "ConnectEx", "DisconnectEx", "GetAcceptExSockaddrs", "TransmitFile", "TransmitPackets", "WSARecvMsg"], "wsock32": ["__WSAFDIsSet"], "comctl32": ["_TrackMouseEvent"], "kernel32": ["QueryUnbiasedInterruptTimePrecise", "QueryInterruptTimePrecise", "_hread", "_hwrite", "_lclose", "_lcreat", "_llseek", "_lopen", "_lread", "_lwrite", "FlsGetValue2", "__C_specific_handler", "_local_unwind", "WaitOnAddress", "WakeByAddressSingle", "WakeByAddressAll", *INTERLOCKED]}
# The file functions of fileapifromapp.h, which kernel32 publishes for apps of the Windows Runtime; no import library has them.
FROM_APP = {"CopyFileFromAppW": 3, "CreateDirectoryFromAppW": 2, "CreateFile2FromAppW": 5, "CreateFileFromAppW": 7, "DeleteFileFromAppW": 1,
            "FindFirstFileExFromAppW": 6, "GetFileAttributesExFromAppW": 3, "MoveFileFromAppW": 2, "RemoveDirectoryFromAppW": 1,
            "ReplaceFileFromAppW": 6, "SetFileAttributesFromAppW": 2}
# The memory functions of apps of the Windows Runtime and the gaming device query, which kernel32 serves here; no import library has them.
APP_MEMORY = {"VirtualAllocFromApp": 4, "VirtualProtectFromApp": 4, "GetGamingDeviceModelInformation": 1}
# What kernelbase publishes and no import library has: whether developer mode is on, ending the process when memory runs out, the
# PathCch functions, whether two handles stand for one object, whether an API set is served, and the package queries of apps.
KERNELBASE = {"IsDeveloperModeEnabled": 1, "TerminateProcessOnMemoryExhaustion": 1, "PathCchAddExtension": 3, "PathCchFindExtension": 3,
              "PathAllocCombine": 4, "PathCchAddBackslash": 2, "PathCchAddBackslashEx": 4, "PathCchRemoveBackslash": 2, "PathCchRemoveBackslashEx": 4,
              "PathCchRemoveExtension": 2, "PathCchRenameExtension": 3, "PathCchAppend": 3, "PathCchCombine": 4, "PathCchRemoveFileSpec": 2,
              "CompareObjectHandles": 2, "IsApiSetImplemented": 1, "GetEffectivePackageStatusForUserSid": 3, "GetSystemMetadataPathForPackage": 3}
EXTRA_WORDS = {"kernel32": {**INTERLOCKED, **FROM_APP, **APP_MEMORY, **KERNELBASE, "FlsGetValue2": 1, "WaitOnAddress": 4, "WakeByAddressSingle": 1, "WakeByAddressAll": 1, "QueryUnbiasedInterruptTimePrecise": 1, "QueryInterruptTimePrecise": 1}, "ws2_32": {"__WSAFDIsSet": 2, "AcceptEx": 8, "ConnectEx": 7, "DisconnectEx": 4, "GetAcceptExSockaddrs": 8, "TransmitFile": 7, "TransmitPackets": 6, "WSARecvMsg": 5}, "wsock32": {"__WSAFDIsSet": 2}}
# sfc.dll has no 32-bit import library in mingw-w64: its argument words are listed here, with the catalog functions it publishes by number
# only.
EXTRA["kernel32"] = sorted({*EXTRA["kernel32"], *FROM_APP, *APP_MEMORY, *KERNELBASE})
# The COM entry points of the libraries whose classes the shell component serves.
for library in ("shell32", "comdlg32", "ole32"):
    EXTRA[library] = ["DllGetClassObject"]
EXTRA["shell32"] += ["DllCanUnloadNow", "DllGetVersion"]
# XInput 1.3 and 1.4 publish the state with the guide button by the number 100 alone.
EXTRA["xinput1_3"] = EXTRA["xinput1_4"] = ["XInputGetStateEx"]
EXTRA_WORDS["xinput1_3"] = EXTRA_WORDS["xinput1_4"] = {"XInputGetStateEx": 2}
EXTRA["sfc"] = ["SfpDeleteCatalog", "SfpInstallCatalog"]
# ntdll's C runtime string functions, which no import library defines; they are cdecl, so they have no argument words.
EXTRA["ntdll"] = ["_wcsicmp", "iswspace", "strcpy_s", "wcslen", "wcsncmp"]
EXTRA_WORDS["sfc"] = {"SfpDeleteCatalog": 1, "SfpInstallCatalog": 2, "SRSetRestorePoint": 2, "SRSetRestorePointA": 2, "SRSetRestorePointW": 2, "SfcGetNextProtectedFile": 2, "SfcIsFileProtected": 2,
                      "SfcWLEventLogoff": 1, "SfcWLEventLogon": 1, "SfpVerifyFile": 3}
# uxtheme.dll's dark mode functions have numbers and no names, and Windows does not document them; the names and argument words are
# those public dark mode write-ups give them.
UXTHEME_DARK = {"RefreshImmersiveColorPolicyState": 0, "GetIsImmersiveColorUsingHighContrast": 1, "ShouldAppsUseDarkMode": 0,
                "AllowDarkModeForWindow": 2, "SetPreferredAppMode": 1, "FlushMenuThemes": 0, "IsDarkModeAllowedForWindow": 1,
                "ShouldSystemUseDarkMode": 0, "IsDarkModeAllowedForApp": 0}
# OpenThemeDataForDpi is documented in uxtheme.h since Windows 10 1703 and missing from the mingw-w64 import library.
UXTHEME_DOCUMENTED = {"OpenThemeDataForDpi": 3}
EXTRA["uxtheme"] = sorted({**UXTHEME_DARK, **UXTHEME_DOCUMENTED})
EXTRA_WORDS["uxtheme"] = {**UXTHEME_DARK, **UXTHEME_DOCUMENTED}
# loadperf.dll has no 32-bit import library in mingw-w64 either.
EXTRA_WORDS["loadperf"] = {"LoadPerfCounterTextStringsA": 2, "LoadPerfCounterTextStringsW": 2, "UnloadPerfCounterTextStringsA": 2,
                           "UnloadPerfCounterTextStringsW": 2, "InstallPerfDllA": 3, "InstallPerfDllW": 3, "UpdatePerfNameFilesA": 4,
                           "UpdatePerfNameFilesW": 4, "SetServiceAsTrustedA": 2, "SetServiceAsTrustedW": 2, "BackupPerfRegistryToFileW": 2,
                           "RestorePerfRegistryFromFileW": 2}
# user32's private entries that WinUI's input libraries look up by number, with the words their 32-bit callers push.
USER32_PRIVATE = {"IsShellManagedWindow": 1, "Ordinal2503": 6, "Ordinal2505": 2, "Ordinal2546": 1, "Ordinal2557": 3, "Ordinal2561": 0,
                  "Ordinal2582": 1}
EXTRA["user32"] = sorted(USER32_PRIVATE)
EXTRA_WORDS["user32"] = USER32_PRIVATE
# Libraries whose file does not end in .dll.
FILE_NAMES = {"winspool": "winspool.drv"}
DIRECTORY = Path("/usr/x86_64-w64-mingw32/lib")
DIRECTORY32 = Path("/usr/i686-w64-mingw32/lib")


# Libraries whose names are listed here rather than read from an import library: the host services Raven's own components import, and
# Windows libraries mingw-w64 ships no import library for.
NAMES_ONLY = {"ravenhost": ["RavenFontClose", "RavenFontGlyphs", "RavenFontInfo", "RavenFontMetrics", "RavenFontName", "RavenFontOpen",
                            "RavenFontOutline", "RavenFontRender", "RavenFontScan", "RavenFontTable", "RavenTrace", "RavenCanvasBatch", "RavenCanvasBounds", "RavenCanvasChanged", "RavenCanvasCreate",
                            "RavenCanvasDestroy", "RavenCanvasDraw", "RavenCanvasPixels", "RavenCanvasShow", "RavenCanvasSize", "RavenPathCombine", "RavenPathWiden",
                            "RavenShaderRequest", "RavenShaderResult", "RavenShaderRelease",
                            "RavenGrantPath", "RavenOpenAddress", "RavenInputContext", "RavenInputMethodOpen", "RavenInputPlace", "RavenInputRestart", "RavenComposeMail", "RavenComputeEvent", "RavenComputeLabel", "RavenComputeShare", "RavenSandboxRead", "RavenSandboxWrite", "RavenSandboxLog", "RavenSnapshotList", "RavenSnapshotTake", "RavenSnapshotRestore", "RavenSnapshotDelete", "RavenHostOpen", "RavenHostApps", "RavenAppList", "RavenAppDiscard",
                            "RavenAudioOpen", "RavenAudioSetEvent", "RavenAudioStart", "RavenAudioStop", "RavenAudioReset", "RavenAudioClose", "RavenLinkMap", "RavenLinkWait", "RavenLinkWake", "RavenMetafileClose", "RavenMetafileCreate", "RavenEmbedWindow", "RavenNotify", "RavenInputRead", "RavenGamepadRead", "RavenGamepadRumble", "RavenTabletName", "RavenTabletRead", "RavenTabletWatch", "RavenWmaDecode",
                            "RavenActivationUri", "RavenClipboardEmpty", "RavenClipboardFind", "RavenClipboardHold", "RavenClipboardOpen", "RavenClipboardPut", "RavenClipboardRead", "RavenClipboardRendering", "RavenCreateSharedVisual", "RavenInternetWork", "RavenPublishPackage", "RavenReadKeyFile", "RavenVerifyPackageSignature", "RavenWinRTClassLibrary", "RavenWriteKeyFile"]}
# win32u.dll, the calls into the window manager's kernel side, has no import library in mingw-w64: the private calls programs look up.
NAMES_ONLY["win32u"] = ["NtCreateCompositionInputSink"]
# atlthunk.dll, the window procedure thunks of Windows 10, has no import library in mingw-w64; its four functions are listed here.
NAMES_ONLY["atlthunk"] = ["AtlThunk_AllocateData", "AtlThunk_DataToCode", "AtlThunk_FreeData", "AtlThunk_InitData"]
# The Windows Runtime's strings, which combase.dll exports and runtimeobject.dll and its API sets pass on.
WINRT_STRING_WORDS = {"WindowsCompareStringOrdinal": 3, "WindowsConcatString": 3, "WindowsCreateString": 3, "WindowsCreateStringReference": 4,
                      "WindowsDeleteString": 1, "WindowsDeleteStringBuffer": 1, "WindowsDuplicateString": 2, "WindowsGetStringLen": 1,
                      "WindowsGetStringRawBuffer": 2, "WindowsInspectString": 6, "WindowsIsStringEmpty": 1, "WindowsPreallocateStringBuffer": 3,
                      "WindowsPromoteStringBuffer": 2, "WindowsReplaceString": 4, "WindowsStringHasEmbeddedNull": 2, "WindowsSubstring": 3,
                      "WindowsSubstringWithSpecifiedLength": 4, "WindowsTrimStringEnd": 3, "WindowsTrimStringStart": 3}
# combase.dll, Windows' COM and Windows Runtime base, has no import library in mingw-w64: the functions programs and the .NET runtime take from it.
COMBASE_WORDS = {"CLSIDFromString": 2, "CoCreateFreeThreadedMarshaler": 2, "CoCreateGuid": 1, "CoCreateInstance": 5, "CoDecrementMTAUsage": 1, "CoGetApartmentType": 2,
                 "CoGetMalloc": 2, "CoIncrementMTAUsage": 1, "CoInitializeEx": 2, "CoTaskMemAlloc": 1, "CoTaskMemFree": 1, "CoTaskMemRealloc": 2,
                 "CoUninitialize": 0, "GetErrorInfo": 2, "RoActivateInstance": 2, "RoFailFastWithErrorContext": 1,
                 "RoFailFastWithErrorContextInternal2": 3, "RoGetActivationFactory": 3,
                 "RoGetParameterizedTypeInstanceIID": 5, "RoInitialize": 1, "RoOriginateError": 2, "RoOriginateErrorW": 3,
                 "RoOriginateLanguageException": 3, "RoParseTypeName": 3, "RoResolveNamespace": 8, "RoUninitialize": 0, "SetErrorInfo": 2,
                 "StringFromGUID2": 3, "WindowsCompareStringOrdinal": 3, "WindowsCreateString": 3, "WindowsCreateStringReference": 4,
                 "WindowsDeleteString": 1, "WindowsDuplicateString": 2, "WindowsGetStringLen": 1, "WindowsGetStringRawBuffer": 2,
                 "WindowsIsStringEmpty": 1}
COMBASE_WORDS.update(WINRT_STRING_WORDS)
# The Windows Runtime's error of a thread, which raven-shell.dll keeps.
COMBASE_WORDS.update({"GetRestrictedErrorInfo": 1, "SetRestrictedErrorInfo": 1, "RoClearError": 0})
# The errors, registrations and types of the Windows Runtime, which runtimeobject.dll passes on as well.
COMBASE_WORDS.update({
    "IsErrorPropagationEnabled": 0, "RoCaptureErrorContext": 1, "RoFreeParameterizedTypeExtra": 1,
    "RoGetActivatableClassRegistration": 2, "RoGetAgileReference": 4, "RoGetApartmentIdentifier": 1,
    "RoGetBufferMarshaler": 1, "RoGetMatchingRestrictedErrorInfo": 2, "RoGetMetaDataFile": 5,
    "RoGetServerActivatableClasses": 3, "RoInspectCapturedStackBackTrace": 6, "RoInspectThreadErrorInfo": 5,
    "RoParameterizedTypeExtraGetTypeSignature": 1, "RoRegisterActivationFactories": 4, "RoRegisterForApartmentShutdown":
    3, "RoReportFailedDelegate": 2, "RoReportUnhandledError": 1, "RoResolveRestrictedErrorInfoReference": 2,
    "RoRevokeActivationFactories": 1, "RoTransformError": 3, "RoTransformErrorW": 4, "RoUnregisterForApartmentShutdown":
    1})
# What ole32.dll and combase.dll both export; the words of its arguments are those of ole32.dll.
COMBASE_WITH_OLE32 = """
    CLIPFORMAT_UserFree CLIPFORMAT_UserFree64 CLIPFORMAT_UserMarshal CLIPFORMAT_UserMarshal64 CLIPFORMAT_UserSize CLIPFORMAT_UserSize64
    CLIPFORMAT_UserUnmarshal CLIPFORMAT_UserUnmarshal64 CLSIDFromOle1Class CLSIDFromProgID CLSIDFromProgIDEx CoAddRefServerProcess
    CoAllowUnmarshalerCLSID CoCancelCall CoCopyProxy CoCreateInstanceEx CoCreateInstanceFromApp CoCreateObjectInContext CoDeactivateObject
    CoDecodeProxy CoDisableCallCancellation CoDisconnectContext CoDisconnectObject CoEnableCallCancellation CoFileTimeNow
    CoFreeUnusedLibraries CoFreeUnusedLibrariesEx CoGetActivationState CoGetApartmentID CoGetCallContext CoGetCallState CoGetCallerTID
    CoGetCancelObject CoGetClassObject CoGetClassVersion CoGetContextToken CoGetCurrentLogicalThreadId CoGetCurrentProcess
    CoGetDefaultContext CoGetInstanceFromFile CoGetInstanceFromIStorage CoGetInterfaceAndReleaseStream CoGetMarshalSizeMax CoGetModuleType
    CoGetObjectContext CoGetPSClsid CoGetProcessIdentifier CoGetStandardMarshal CoGetStdMarshalEx CoGetSystemSecurityPermissions
    CoGetTreatAsClass CoImpersonateClient CoInitializeSecurity CoInitializeWOW CoInvalidateRemoteMachineBindings CoIsHandlerConnected
    CoIsOle1Class CoLockObjectExternal CoMarshalHresult CoMarshalInterThreadInterfaceInStream CoMarshalInterface CoPopServiceDomain
    CoPushServiceDomain CoQueryAuthenticationServices CoQueryClientBlanket CoQueryProxyBlanket CoReactivateObject CoRegisterActivationFilter
    CoRegisterClassObject CoRegisterInitializeSpy CoRegisterMallocSpy CoRegisterMessageFilter CoRegisterPSClsid CoRegisterSurrogate
    CoRegisterSurrogateEx CoReleaseMarshalData CoReleaseServerProcess CoResumeClassObjects CoRetireServer CoRevertToSelf CoRevokeClassObject
    CoRevokeInitializeSpy CoRevokeMallocSpy CoSetCancelObject CoSetProxyBlanket CoSuspendClassObjects CoSwitchCallContext CoTestCancel
    CoTreatAsClass CoUnloadingWOW CoUnmarshalHresult CoUnmarshalInterface CoVrfCheckThreadState CoVrfGetThreadState CoVrfReleaseThreadState
    CoWaitForMultipleHandles CoWaitForMultipleObjects CreateErrorInfo CreateStreamOnHGlobal DcomChannelSetHResult DllDebugObjectRPCHook
    EnableHookObject FreePropVariantArray GetHGlobalFromStream GetHookInterface HACCEL_UserFree HACCEL_UserFree64 HACCEL_UserMarshal
    HACCEL_UserMarshal64 HACCEL_UserSize HACCEL_UserSize64 HACCEL_UserUnmarshal HACCEL_UserUnmarshal64 HBITMAP_UserFree HBITMAP_UserFree64
    HBITMAP_UserMarshal HBITMAP_UserMarshal64 HBITMAP_UserSize HBITMAP_UserSize64 HBITMAP_UserUnmarshal HBITMAP_UserUnmarshal64
    HBRUSH_UserFree HBRUSH_UserFree64 HBRUSH_UserMarshal HBRUSH_UserMarshal64 HBRUSH_UserSize HBRUSH_UserSize64 HBRUSH_UserUnmarshal
    HBRUSH_UserUnmarshal64 HDC_UserFree HDC_UserFree64 HDC_UserMarshal HDC_UserMarshal64 HDC_UserSize HDC_UserSize64 HDC_UserUnmarshal
    HDC_UserUnmarshal64 HGLOBAL_UserFree HGLOBAL_UserFree64 HGLOBAL_UserMarshal HGLOBAL_UserMarshal64 HGLOBAL_UserSize HGLOBAL_UserSize64
    HGLOBAL_UserUnmarshal HGLOBAL_UserUnmarshal64 HICON_UserFree HICON_UserFree64 HICON_UserMarshal HICON_UserMarshal64 HICON_UserSize
    HICON_UserSize64 HICON_UserUnmarshal HICON_UserUnmarshal64 HMENU_UserFree HMENU_UserFree64 HMENU_UserMarshal HMENU_UserMarshal64
    HMENU_UserSize HMENU_UserSize64 HMENU_UserUnmarshal HMENU_UserUnmarshal64 HMONITOR_UserFree HMONITOR_UserFree64 HMONITOR_UserMarshal
    HMONITOR_UserMarshal64 HMONITOR_UserSize HMONITOR_UserSize64 HMONITOR_UserUnmarshal HMONITOR_UserUnmarshal64 HPALETTE_UserFree
    HPALETTE_UserFree64 HPALETTE_UserMarshal HPALETTE_UserMarshal64 HPALETTE_UserSize HPALETTE_UserSize64 HPALETTE_UserUnmarshal
    HPALETTE_UserUnmarshal64 HRGN_UserFree HRGN_UserMarshal HRGN_UserSize HRGN_UserUnmarshal HWND_UserFree HWND_UserFree64 HWND_UserMarshal
    HWND_UserMarshal64 HWND_UserSize HWND_UserSize64 HWND_UserUnmarshal HWND_UserUnmarshal64 HkOleRegisterObject IIDFromString
    NdrOleInitializeExtension NdrProxyForwardingFunction10 NdrProxyForwardingFunction11 NdrProxyForwardingFunction12
    NdrProxyForwardingFunction13 NdrProxyForwardingFunction14 NdrProxyForwardingFunction15 NdrProxyForwardingFunction16
    NdrProxyForwardingFunction17 NdrProxyForwardingFunction18 NdrProxyForwardingFunction19 NdrProxyForwardingFunction20
    NdrProxyForwardingFunction21 NdrProxyForwardingFunction22 NdrProxyForwardingFunction23 NdrProxyForwardingFunction24
    NdrProxyForwardingFunction25 NdrProxyForwardingFunction26 NdrProxyForwardingFunction27 NdrProxyForwardingFunction28
    NdrProxyForwardingFunction29 NdrProxyForwardingFunction3 NdrProxyForwardingFunction30 NdrProxyForwardingFunction31
    NdrProxyForwardingFunction32 NdrProxyForwardingFunction4 NdrProxyForwardingFunction5 NdrProxyForwardingFunction6
    NdrProxyForwardingFunction7 NdrProxyForwardingFunction8 NdrProxyForwardingFunction9 ObjectStublessClient10 ObjectStublessClient11
    ObjectStublessClient12 ObjectStublessClient13 ObjectStublessClient14 ObjectStublessClient15 ObjectStublessClient16
    ObjectStublessClient17 ObjectStublessClient18 ObjectStublessClient19 ObjectStublessClient20 ObjectStublessClient21
    ObjectStublessClient22 ObjectStublessClient23 ObjectStublessClient24 ObjectStublessClient25 ObjectStublessClient26
    ObjectStublessClient27 ObjectStublessClient28 ObjectStublessClient29 ObjectStublessClient3 ObjectStublessClient30 ObjectStublessClient31
    ObjectStublessClient32 ObjectStublessClient4 ObjectStublessClient5 ObjectStublessClient6 ObjectStublessClient7 ObjectStublessClient8
    ObjectStublessClient9 ProgIDFromCLSID PropVariantClear PropVariantCopy StringFromCLSID StringFromIID UpdateDCOMSettings
    UpdateProcessTracing WdtpInterfacePointer_UserFree WdtpInterfacePointer_UserFree64 WdtpInterfacePointer_UserMarshal
    WdtpInterfacePointer_UserMarshal64 WdtpInterfacePointer_UserSize WdtpInterfacePointer_UserSize64 WdtpInterfacePointer_UserUnmarshal
    WdtpInterfacePointer_UserUnmarshal64
""".split()
NAMES_ONLY["combase"] = sorted({*COMBASE_WORDS, *COMBASE_WITH_OLE32})
# slc.dll, the software licensing client, has no import library in mingw-w64: the documented queries of Windows policy values.
SLC_WORDS = {"SLGetWindowsInformation": 4, "SLGetWindowsInformationDWORD": 2}
NAMES_ONLY["slc"] = sorted(SLC_WORDS)
# sppc.dll, the Software Protection Platform client, has no import library in mingw-w64 either: the documented functions over the
# licenses and policies it keeps.
SPPC_WORDS = {"SLClose": 1, "SLConsumeRight": 5, "SLGetApplicationInformation": 6, "SLGetApplicationPolicy": 5,
              "SLGetAuthenticationResult": 3, "SLGetInstalledProductKeyIds": 4, "SLGetLicense": 4, "SLGetLicenseFileId": 4,
              "SLGetLicenseInformation": 6, "SLGetLicensingStatusInformation": 6, "SLGetPKeyId": 6, "SLGetPKeyInformation": 6, "SLGetPolicyInformation": 5,
              "SLGetPolicyInformationDWORD": 3, "SLGetProductSkuInformation": 6, "SLGetSLIDList": 6, "SLGetServiceInformation": 5,
              "SLInstallLicense": 4, "SLInstallProofOfPurchase": 6, "SLLoadApplicationPolicies": 4, "SLOpen": 1,
              "SLPersistApplicationPolicies": 3, "SLDepositOfflineConfirmationId": 4, "SLGenerateOfflineInstallationId": 3, "SLReArm": 4,
              "SLSetAuthenticationData": 3, "SLUninstallLicense": 2, "SLUninstallProofOfPurchase": 2, "SLUnloadApplicationPolicies": 2}
# Programs look for SLDepositMigrationBlob as the sign of a current platform, and for SLRegisterPlugin and SLPersistRTSPayloadOverride
# with the rest of the client. Windows documents neither them nor their arguments, so they have no argument words.
NAMES_ONLY["sppc"] = sorted([*SPPC_WORDS, "SLDepositMigrationBlob", "SLPersistRTSPayloadOverride", "SLRegisterPlugin"])
# wintypes.dll, which resolves Windows Runtime type names to their metadata files, has no import library in mingw-w64: the functions
# the .NET runtime loads from it by name.
WINTYPES_WORDS = {"RoGetMetaDataFile": 5, "RoIsApiContractMajorVersionPresent": 3, "RoIsApiContractPresent": 4, "RoParseTypeName": 3,
                  "RoResolveNamespace": 8}
NAMES_ONLY["wintypes"] = sorted(WINTYPES_WORDS)
# opencl.dll, which the driver of a graphics card brings on Windows, with the words of its 32-bit callers: a value of 64 bits takes two.
OPENCL_WORDS = {"clBuildProgram": 6, "clCloneKernel": 2, "clCompileProgram": 9, "clCreateBuffer": 6, "clCreateBufferWithProperties": 7,
                "clCreateCommandQueue": 5, "clCreateCommandQueueWithProperties": 4, "clCreateContext": 6, "clCreateContextFromType": 6,
                "clCreateFromGLBuffer": 5, "clCreateFromGLRenderbuffer": 5, "clCreateFromGLTexture": 7, "clCreateFromGLTexture2D": 7,
                "clCreateFromGLTexture3D": 7, "clCreateImage": 7, "clCreateImage2D": 9, "clCreateImage3D": 11,
                "clCreateImageWithProperties": 8, "clCreateKernel": 3, "clCreateKernelsInProgram": 4, "clCreatePipe": 7,
                "clCreateProgramWithBinary": 7, "clCreateProgramWithBuiltInKernels": 5, "clCreateProgramWithIL": 4,
                "clCreateProgramWithSource": 5, "clCreateSampler": 5, "clCreateSamplerWithProperties": 3, "clCreateSubBuffer": 6,
                "clCreateSubDevices": 5, "clCreateUserEvent": 2, "clEnqueueAcquireGLObjects": 6, "clEnqueueBarrier": 1,
                "clEnqueueBarrierWithWaitList": 4, "clEnqueueCopyBuffer": 9, "clEnqueueCopyBufferRect": 13,
                "clEnqueueCopyBufferToImage": 9, "clEnqueueCopyImage": 9, "clEnqueueCopyImageToBuffer": 9, "clEnqueueFillBuffer": 9,
                "clEnqueueFillImage": 8, "clEnqueueMapBuffer": 11, "clEnqueueMapImage": 13, "clEnqueueMarker": 2,
                "clEnqueueMarkerWithWaitList": 4, "clEnqueueMigrateMemObjects": 8, "clEnqueueNDRangeKernel": 9,
                "clEnqueueNativeKernel": 10, "clEnqueueReadBuffer": 9, "clEnqueueReadBufferRect": 14, "clEnqueueReadImage": 11,
                "clEnqueueReleaseGLObjects": 6, "clEnqueueSVMFree": 8, "clEnqueueSVMMap": 9, "clEnqueueSVMMemFill": 8,
                "clEnqueueSVMMemcpy": 8, "clEnqueueSVMMigrateMem": 9, "clEnqueueSVMUnmap": 5, "clEnqueueTask": 5,
                "clEnqueueUnmapMemObject": 6, "clEnqueueWaitForEvents": 3, "clEnqueueWriteBuffer": 9, "clEnqueueWriteBufferRect": 14,
                "clEnqueueWriteImage": 11, "clFinish": 1, "clFlush": 1, "clGetCommandQueueInfo": 5, "clGetContextInfo": 5,
                "clGetDeviceAndHostTimer": 3, "clGetDeviceIDs": 6, "clGetDeviceInfo": 5, "clGetEventInfo": 5, "clGetEventProfilingInfo": 5,
                "clGetExtensionFunctionAddress": 1, "clGetExtensionFunctionAddressForPlatform": 2, "clGetGLObjectInfo": 3,
                "clGetGLTextureInfo": 5, "clGetHostTimer": 2, "clGetImageInfo": 5, "clGetKernelArgInfo": 6, "clGetKernelInfo": 5,
                "clGetKernelSubGroupInfo": 8, "clGetKernelWorkGroupInfo": 6, "clGetMemObjectInfo": 5, "clGetPipeInfo": 5,
                "clGetPlatformIDs": 3, "clGetPlatformInfo": 5, "clGetProgramBuildInfo": 6, "clGetProgramInfo": 5, "clGetSamplerInfo": 5,
                "clGetSupportedImageFormats": 7, "clLinkProgram": 9, "clReleaseCommandQueue": 1, "clReleaseContext": 1,
                "clReleaseDevice": 1, "clReleaseEvent": 1, "clReleaseKernel": 1, "clReleaseMemObject": 1, "clReleaseProgram": 1,
                "clReleaseSampler": 1, "clRetainCommandQueue": 1, "clRetainContext": 1, "clRetainDevice": 1, "clRetainEvent": 1,
                "clRetainKernel": 1, "clRetainMemObject": 1, "clRetainProgram": 1, "clRetainSampler": 1, "clSVMAlloc": 5, "clSVMFree": 2,
                "clSetCommandQueueProperty": 5, "clSetContextDestructorCallback": 3, "clSetDefaultDeviceCommandQueue": 3,
                "clSetEventCallback": 4, "clSetKernelArg": 4, "clSetKernelArgSVMPointer": 3, "clSetKernelExecInfo": 4,
                "clSetMemObjectDestructorCallback": 3, "clSetProgramReleaseCallback": 3, "clSetProgramSpecializationConstant": 4,
                "clSetUserEventStatus": 2, "clUnloadCompiler": 0, "clUnloadPlatformCompiler": 1, "clWaitForEvents": 2}
NAMES_ONLY["opencl"] = sorted(OPENCL_WORDS)
NAMES_ONLY_WORDS = {**OPENCL_WORDS, **COMBASE_WORDS, **WINTYPES_WORDS, **SLC_WORDS, **SPPC_WORDS, "NtCreateCompositionInputSink": 2, "AtlThunk_AllocateData": 0, "AtlThunk_DataToCode": 1, "AtlThunk_FreeData": 1, "AtlThunk_InitData": 3, "RavenFontClose": 1, "RavenFontGlyphs": 4, "RavenFontInfo": 2, "RavenFontMetrics": 3, "RavenFontName": 4, "RavenFontOpen": 3,
                    "RavenFontOutline": 4, "RavenFontRender": 10, "RavenFontScan": 2, "RavenFontTable": 5, "RavenTrace": 1,
                    "RavenCanvasBatch": 2, "RavenCanvasBounds": 2, "RavenCanvasChanged": 3, "RavenCanvasCreate": 2, "RavenCanvasDestroy": 1, "RavenCanvasDraw": 4, "RavenCanvasPixels": 8, "RavenCanvasShow": 4, "RavenCanvasSize": 2, "RavenPathCombine": 8, "RavenPathWiden": 7,
                    "RavenShaderRequest": 2, "RavenShaderResult": 4, "RavenShaderRelease": 1, "RavenNotify": 3,
                    "RavenClipboardEmpty": 0, "RavenClipboardFind": 2, "RavenClipboardHold": 2, "RavenClipboardOpen": 2, "RavenClipboardPut": 5, "RavenClipboardRead": 3, "RavenClipboardRendering": 1, "RavenGrantPath": 2, "RavenOpenAddress": 2, "RavenInputContext": 3, "RavenInputMethodOpen": 2, "RavenInputPlace": 2, "RavenInputRestart": 0, "RavenComposeMail": 2, "RavenComputeEvent": 1, "RavenComputeLabel": 2, "RavenComputeShare": 4, "RavenSandboxRead": 2, "RavenSandboxWrite": 1, "RavenSandboxLog": 2, "RavenSnapshotList": 2, "RavenSnapshotTake": 1, "RavenSnapshotRestore": 1, "RavenSnapshotDelete": 1, "RavenHostOpen": 1, "RavenHostApps": 2, "RavenAppList": 2, "RavenAppDiscard": 1,
                    "RavenAudioOpen": 6, "RavenAudioSetEvent": 2, "RavenAudioStart": 1, "RavenAudioStop": 1, "RavenAudioReset": 1, "RavenAudioClose": 1,
                    "RavenLinkMap": 1, "RavenLinkWait": 3, "RavenLinkWake": 1, "RavenMetafileClose": 3, "RavenMetafileCreate": 5, "RavenEmbedWindow": 2, "RavenInputRead": 4, "RavenGamepadRead": 2, "RavenGamepadRumble": 3, "RavenTabletName": 2, "RavenTabletRead": 4, "RavenTabletWatch": 4, "RavenWmaDecode": 5,
                    "RavenActivationUri": 2, "RavenCreateSharedVisual": 1, "RavenInternetWork": 1, "RavenPublishPackage": 2, "RavenReadKeyFile": 5, "RavenVerifyPackageSignature": 5, "RavenWinRTClassLibrary": 3, "RavenWriteKeyFile": 9}


def exports(library):
    if library in NAMES_ONLY:
        return sorted(NAMES_ONLY[library])
    output = subprocess.run(["x86_64-w64-mingw32-nm", "-g", "--defined-only", str(DIRECTORY / f"lib{library}.a")],
                            check=True, capture_output=True, text=True).stdout
    names = set()
    for line in output.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "TD" and not parts[2].startswith(("_", ".")) and "@" not in parts[2]:
            names.add(parts[2])
    return sorted(names | set(EXTRA.get(library, [])))


def stdcall_words(library):
    """Argument words by function name from the decorated symbols of the 32-bit import library (_Name@bytes)."""
    if library in NAMES_ONLY:
        return {name: NAMES_ONLY_WORDS[name] for name in NAMES_ONLY[library] if name in NAMES_ONLY_WORDS}
    archive = DIRECTORY32 / f"lib{library}.a"
    output = subprocess.run(["i686-w64-mingw32-nm", "-g", "--defined-only", str(archive)], check=True, capture_output=True,
                            text=True).stdout if archive.exists() else ""
    words = {}
    for line in output.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "TD":
            match = re.fullmatch(r"_(\w+)@(\d+)", parts[2])
            if match and int(match.group(2)) % 4 == 0:
                words[match.group(1)] = int(match.group(2)) // 4
    for name, count in EXTRA_WORDS.get(library, {}).items():
        words.setdefault(name, count)
    return words


def main():
    out = ["// Generated by scripts/generate-system-exports.py from mingw-w64 import libraries. Do not edit.\n"]
    for library in LIBRARIES:
        names = exports(library)
        out.append(f'static constexpr std::string_view {library}_exports[]{{\n')
        for start in range(0, len(names), 6):
            out.append("\t" + ",".join(f'"{name}"' for name in names[start:start + 6]) + ",\n")
        out.append("};\n")
    out.append("static constexpr std::pair<std::string_view, std::span<const std::string_view>> libraries[]{\n")
    for library in LIBRARIES:
        out.append(f'\t{{"{FILE_NAMES.get(library, library + ".dll")}", {library}_exports}},\n')
    out.append("};\n")
    Path(sys.argv[1]).write_text("".join(out))
    if len(sys.argv) > 2:
        arguments = ["// Generated by scripts/generate-system-exports.py from the mingw-w64 32-bit import libraries. Do not edit.\n"]
        tables = []
        for library in LIBRARIES:
            words = stdcall_words(library)
            if not words:
                continue
            tables.append(library)
            arguments.append(f'static constexpr std::pair<std::string_view, uint8_t> {library}_words[]{{\n')
            items = sorted(words.items())
            for start in range(0, len(items), 6):
                arguments.append("\t" + ",".join(f'{{"{name}",{count}}}' for name, count in items[start:start + 6]) + ",\n")
            arguments.append("};\n")
        arguments.append("static constexpr std::pair<std::string_view, std::span<const std::pair<std::string_view, uint8_t>>> argument_tables[]{\n")
        for library in tables:
            arguments.append(f'\t{{"{FILE_NAMES.get(library, library + ".dll")}", {library}_words}},\n')
        arguments.append("};\n")
        Path(sys.argv[2]).write_text("".join(arguments))


main()

#!/usr/bin/env python3
import argparse
import atexit
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description="Build the common controls and the other guest components")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--arch", choices=("x64", "x86"), default="x64", help="build the 64-bit components, or the 32-bit ones for PE32 programs")
    parser.add_argument("--components", default="all", help="comma separated: comctl32, user32, shell, crt (default: all that exist for the architecture)")
    args = parser.parse_args()
    x86 = args.arch == "x86"
    triple = "i686-w64-mingw32" if x86 else "x86_64-w64-mingw32"
    # PE32 libraries are stdcall decorated at link time and export plain names; the entry point is _DllMain@12.
    entry_point = "_DllMain@12" if x86 else "DllMain"
    link_extra = ["-Wl,--kill-at"] if x86 else []
    bases = dict(comctl32=0x1f000000, user32=0x1f400000, shell=0x1f800000, crt=0x1fc00000) if x86 else dict(
        comctl32=0x1f0000000, user32=0x1f4000000, shell=0x1f8000000, crt=0x1fc000000)
    wanted = {"comctl32", "user32", "shell", "crt", "dwrite", "d2d1", "uianimation"} if args.components == "all" else set(args.components.split(","))
    if x86:
        # The 32-bit C runtime component is built by the main build; the others are described here.
        wanted.discard("crt")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    # The tools' temporary files go to a directory of their own, removed on exit, so none of them stays in the output.
    output.mkdir(parents=True, exist_ok=True)
    scratch = tempfile.mkdtemp(prefix=".tmp-", dir=output)
    atexit.register(shutil.rmtree, scratch, True)
    env = dict(os.environ, TMPDIR=scratch, TMP=scratch, TEMP=scratch)
    repo = Path(__file__).resolve().parents[1]
    for tool in (triple + "-gcc", triple + "-windres"):
        if not shutil.which(tool):
            raise RuntimeError(f"required controls build tool is missing: {tool}")
    records = []

    def run(command, cwd=None):
        result = subprocess.run(command, cwd=cwd, env=env, capture_output=True, text=True)
        records.append(dict(command=[str(part) for part in command], returncode=result.returncode))
        if result.returncode:
            raise RuntimeError(result.stderr or "controls build command failed: " + " ".join(map(str, command)))
        return result

    def decorated(object_files):
        """Defined global functions of the objects by plain name, with their stdcall argument bytes on 32 bits (None for the others)."""
        names = {}
        for line in run([triple + "-nm", "-g", "--defined-only", *object_files]).stdout.splitlines():
            parts = line.split()
            if len(parts) != 3 or parts[1] not in "TtDdBbRr":
                continue
            symbol = parts[2]
            if x86:
                match = re.fullmatch(r"_(\w+)@(\d+)", symbol)
                if match:
                    names[match.group(1)] = int(match.group(2))
                elif symbol.startswith("_"):
                    names.setdefault(symbol[1:], None)
            else:
                names[symbol] = None
        return names

    def definition_line(name, bytes_):
        return " " + name + ("@" + str(bytes_) if x86 and bytes_ is not None else "") + "\n"

    objects = output / "objects"
    shutil.rmtree(objects, ignore_errors=True)
    objects.mkdir()
    own_comctl32 = repo / "native/guest/raven-comctl32"
    own_user32 = repo / "native/guest/raven-user32"
    sources = sorted(own_comctl32.glob("*.c"))

    def compile_object(path):
        name = "comctl32_" + path.stem
        run([triple + "-gcc", "-c", "-O2", "-w", "-fno-builtin", "-D_COMCTL32_", "-D_WIN32_WINNT=0x600", "-D_WIN32_IE=0x0600", "-DUNICODE", "-D_UNICODE",
             f"-ffile-prefix-map={repo}=raven", path, "-o", objects / (name + ".o")])
        return objects / (name + ".o")

    with ThreadPoolExecutor(max_workers=2) as pool:
        compiled = list(pool.map(compile_object, sources))
    # The exports with their public numbers, including the unnamed ones and those that forward to the system.
    functions = decorated(compiled)

    def decorate_export(line):
        match = re.fullmatch(r"(\w+)(?:=([\w.]+))?(.*)", line)
        name, target, rest = match.groups()
        if target and "." in target:
            return " " + name + "=" + target + rest + "\n"
        bytes_ = functions.get(target or name)
        suffix = "@" + str(bytes_) if x86 and bytes_ is not None else ""
        return " " + name + ("=" + target + suffix if target else suffix) + rest + "\n"

    (output / "comctl32.def").write_text("NAME comctl32.dll\nEXPORTS\n" + "".join(decorate_export(line) for line in (own_comctl32 / "exports.txt").read_text().splitlines()))
    resources = output / "comctl32-resources"
    run([sys.executable, own_comctl32 / "make_resources.py", resources])
    run([triple + "-windres", "-O", "coff", "-I", resources, "-i", resources / "comctl32.rc", "-o", objects / "comctl32.res.o"])
    run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{bases['comctl32']:#x},--no-insert-timestamp", *link_extra,
         "-o", output / "comctl32.dll", *compiled, objects / "comctl32.res.o", output / "comctl32.def",
         "-luser32", "-lgdi32", "-ladvapi32", "-lkernel32", "-lole32", "-loleaut32", "-luxtheme", "-lshlwapi", "-luuid", "-lgcc"])
    if not wanted & {"user32", "shell", "crt", "dwrite", "d2d1", "uianimation"}:
        print(output / "comctl32.dll")
        return
    # The host services Raven's components call: fonts measured and rasterized with FreeType, surfaces drawn with Skia, and the sandbox
    # calls of the control panel and the file picker.
    host_names = ["RavenFontClose", "RavenClipboardEmpty", "RavenClipboardFind", "RavenClipboardHold", "RavenClipboardOpen", "RavenClipboardPut", "RavenClipboardRead", "RavenClipboardRendering", "RavenFontGlyphs", "RavenFontInfo", "RavenFontMetrics", "RavenFontName", "RavenFontOpen", "RavenFontOutline",
                  "RavenFontRender", "RavenFontScan", "RavenFontTable", "RavenTrace", "RavenCanvasBatch", "RavenCanvasBounds", "RavenCanvasChanged", "RavenCanvasCreate", "RavenCanvasDestroy", "RavenCanvasDraw",
                  "RavenCanvasPixels", "RavenCanvasShow", "RavenCanvasSize", "RavenPathCombine", "RavenPathWiden",
                  "RavenGrantPath", "RavenSandboxRead", "RavenSandboxWrite", "RavenSandboxLog", "RavenSnapshotList", "RavenSnapshotTake", "RavenSnapshotRestore", "RavenSnapshotDelete", "RavenMetafileClose", "RavenMetafileCreate", "RavenHostOpen", "RavenHostApps", "RavenAppList", "RavenAppDiscard", "RavenInputContext", "RavenInputMethodOpen", "RavenInputPlace", "RavenInputRestart"]
    # A 32-bit program calls them as stdcall functions, named by the bytes of their arguments, which the import names leave out.
    host_words = {"RavenFontClose": 1, "RavenClipboardEmpty": 0, "RavenClipboardFind": 2, "RavenClipboardHold": 2, "RavenClipboardOpen": 2, "RavenClipboardPut": 5, "RavenClipboardRead": 3, "RavenClipboardRendering": 1, "RavenFontGlyphs": 4, "RavenFontInfo": 2, "RavenFontMetrics": 3, "RavenFontName": 4, "RavenFontOpen": 3,
                  "RavenFontOutline": 4, "RavenFontRender": 10, "RavenFontScan": 2, "RavenFontTable": 5, "RavenTrace": 1, "RavenCanvasBatch": 2, "RavenCanvasBounds": 2, "RavenCanvasChanged": 3,
                  "RavenCanvasCreate": 2, "RavenCanvasDestroy": 1, "RavenCanvasDraw": 4, "RavenCanvasPixels": 8, "RavenCanvasShow": 4, "RavenCanvasSize": 2,
                  "RavenPathCombine": 8, "RavenPathWiden": 7, "RavenGrantPath": 2, "RavenSandboxRead": 2, "RavenSandboxWrite": 1, "RavenSandboxLog": 2,
                  "RavenSnapshotList": 2, "RavenSnapshotTake": 1, "RavenSnapshotRestore": 1, "RavenSnapshotDelete": 1, "RavenMetafileClose": 3, "RavenMetafileCreate": 5, "RavenHostOpen": 1, "RavenHostApps": 2, "RavenAppList": 2, "RavenAppDiscard": 1, "RavenInputContext": 3, "RavenInputMethodOpen": 2, "RavenInputPlace": 2, "RavenInputRestart": 0}
    (output / "ravenhost.def").write_text("LIBRARY ravenhost.dll\nEXPORTS\n" + "".join(
        (f"{name}@{host_words[name] * 4}" if x86 else name) + "\n" for name in host_names))
    run([triple + "-dlltool", *(["--kill-at"] if x86 else []), "-d", output / "ravenhost.def", "-l", output / "libravenhost.a"])
    # The user32 component: Raven code on the public headers, with resources it generates itself.
    user_flags = ["-O2", "-w", "-fno-builtin", "-D_USER32_", "-D_GDI32_", "-D_WIN32_WINNT=0x600", "-DWINVER=0x600", "-DOEMRESOURCE", "-DUNICODE", "-D_UNICODE",
                  f"-ffile-prefix-map={repo}=raven", "-I" + str(own_user32)]
    user_sources = [own_user32 / name for name in ("ansi_faces.c", "ansi_messages.c", "ansi_windows.c", "arrange.c", "button.c", "chars.c", "classes.c", "clipboard.c", "combo.c", "crt.c", "dde.c", "dde_client.c", "dde_data.c",
                                                   "dde_pack.c", "dde_server.c", "dialog.c", "draw.c", "edit.c", "format.c",
                                                   "gdi.c", "input_context.c", "input_legacy.c", "input_method.c", "input_text.c", "listbox.c", "mdi.c", "menu_forms.c", "messagebox.c", "metafile.c", "play_emf.c", "play_wmf.c", "scrollbar.c", "static.c", "text.c", "window_forms.c")]

    def compile_user(path):
        run([triple + "-gcc", "-c", *user_flags, path, "-o", objects / ("user32_" + path.stem + ".o")])
        return objects / ("user32_" + path.stem + ".o")

    with ThreadPoolExecutor(max_workers=2) as pool:
        user_objects = list(pool.map(compile_user, user_sources))
    defined = decorated(user_objects)
    exported = (own_user32 / "exports.txt").read_text().split()
    (output / "raven-user32.def").write_text("NAME raven-user32.dll\nEXPORTS\n" + "".join(definition_line(name, defined[name]) for name in exported))
    # The built-in bitmaps and icons that user32 serves to LoadBitmap and LoadImage without a module.
    resources = output / "user32-resources"
    run([sys.executable, own_user32 / "make_resources.py", resources])
    run([triple + "-windres", "-O", "coff", "-I", resources, "-i", resources / "user32.rc", "-o", objects / "user32.res.o"])
    run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{bases['user32']:#x},--no-insert-timestamp", *link_extra,
         "-o", output / "raven-user32.dll", *user_objects, objects / "user32.res.o", output / "raven-user32.def",
         output / "libravenhost.a", "-luser32", "-lgdi32", "-luxtheme", "-lkernel32", "-lgcc"])
    if not wanted & {"shell", "crt", "dwrite", "d2d1", "uianimation"}:
        print(output / "raven-user32.dll")
        return
    # The shell component is Raven code on the public headers: the file dialogs and the class registries of COM and the Windows Runtime.
    shell_support = repo / "native/guest/raven-shell"
    shell_objects = [objects / "shell.o", objects / "shell_link.o", objects / "shell_com.o", objects / "shell_crt.o", objects / "shell_stream.o", objects / "shell_dialog.o",
                     objects / "shell_netaddress.o", objects / "shell_winrt.o", objects / "shell_knownfolder.o", objects / "shell_rot.o", objects / "shell_folder.o", objects / "shell_errorinfo.o",
                     objects / "shell_clipboard.o", objects / "shell_path.o", objects / "shell_request.o",
                     objects / "shell_fileinfo.o", objects / "shell_format.o", objects / "shell_dragdrop.o", objects / "shell_restricted.o"]
    # The functions of these libraries that the component defines are its own, not imports.
    shell_flags = ["-O2", "-w", "-ffreestanding", "-D_COMDLG32_", "-D_OLE32_=", "-D_SHELL32_=", "-D_SHLWAPI_=", f"-ffile-prefix-map={repo}=raven"]
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "shell.c", "-o", shell_objects[0]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "link.c", "-o", shell_objects[1]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "com.c", "-o", shell_objects[2]])
    run([triple + "-gcc", "-c", *shell_flags, "-fno-builtin", own_comctl32 / "crt.c", "-o", shell_objects[3]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "stream.c", "-o", shell_objects[4]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "dialog.c", "-o", shell_objects[5]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "netaddress.c", "-o", shell_objects[6]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "winrt.c", "-o", shell_objects[7]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "knownfolder.c", "-o", shell_objects[8]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "rot.c", "-o", shell_objects[9]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "folder.c", "-o", shell_objects[10]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "errorinfo.c", "-o", shell_objects[11]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "clipboard.c", "-o", shell_objects[12]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "path.c", "-o", shell_objects[13]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "request.c", "-o", shell_objects[14]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "fileinfo.c", "-o", shell_objects[15]])
    # shlwapi's wnsprintf and its relatives share the formatter of user32's wsprintf.
    run([triple + "-gcc", "-c", *shell_flags, "-fno-builtin", "-D_USER32_", "-DRAVEN_FORMAT_SHLWAPI", own_user32 / "format.c", "-o", shell_objects[16]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "dragdrop.c", "-o", shell_objects[17]])
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "restricted.c", "-o", shell_objects[18]])
    # The common dialogs of comdlg32.dll beside the file dialog, and the paths shlwapi fits to a width.
    failures = []
    for source in ("commdlg", "color", "font", "find", "printers", "setup", "print", "printsheet", "pagesetup", "compact", "itemarray", "itemlist", "filedrop", "browse", "opening",
                   "oleclass", "oleadvise", "olemenu", "comcalls", "moniker", "monikerbind",
                   "olepicture", "olecache", "olehandler", "olecontain", "oleicon", "olewire", "association", "itemmenu", "iconsource", "icons", "shellmisc", "changes", "dragimage", "shellnames", "shellpaths", "shellparts", "shellruns", "openwith", "iconpick", "properties", "folderlooks",
                   "shlwapi_text", "shlwapi_names", "shlwapi_settings", "shlwapi_threads",
                   "oleverbs", "shlwapi_blocks", "visualbasic",
                   "application_identity", "propvariant", "propserial", "object", "ownclasses", "fileoperation", "destinations", "progressdialog",
                   "defaultprograms", "categories", "desktopobjects"):
        shell_objects.append(objects / f"shell_{source}.o")
        try:
            run([triple + "-gcc", "-c", *shell_flags, shell_support / f"{source}.c", "-o", shell_objects[-1]])
        except RuntimeError as failure:
            failures.append(str(failure))
    # One build tells what is wrong with every source.
    if failures:
        raise RuntimeError("".join(failures))
    # The searches of text are the same functions in shlwapi.dll and comctl32.dll.
    shell_objects.append(objects / "comctl32_searches.o")
    shell_defined = decorated(shell_objects)
    shell_names = ("GetRunningObjectTable", "CreateItemMoniker", "CoCreateInstance", "CoCreateInstanceEx", "CoGetClassObject", "CoGetTreatAsClass", "CoGetMalloc", "SHCreateItemFromParsingName", "SHGetPropertyStoreForWindow", "PropVariantClear", "SHAppBarMessage", "GetOpenFileNameW", "GetSaveFileNameW", "CommDlgExtendedError", "GetFileTitleW", "GetOpenFileNameA", "GetSaveFileNameA", "GetFileTitleA", "ChooseColorA", "ChooseColorW",
                   "ChooseFontA", "ChooseFontW", "FindTextA", "FindTextW", "ReplaceTextA", "ReplaceTextW", "PrintDlgA", "PrintDlgW",
                   "ExtractIconA", "SHDefExtractIconA", "SHExtractIconsW", "DuplicateIcon", "FreeIconList", "ExtractAssociatedIconA",
                   "ExtractAssociatedIconW", "ExtractAssociatedIconExA", "ExtractAssociatedIconExW", "ShellMessageBoxA", "ShellMessageBoxW",
                   "SHGetDiskFreeSpaceExA", "SHGetDiskFreeSpaceExW", "RealDriveType", "IsLFNDriveA", "IsLFNDriveW", "DoEnvironmentSubstA",
                   "DoEnvironmentSubstW", "CheckEscapesA", "CheckEscapesW", "PathCleanupSpec", "PathGetShortPath", "PathIsExe",
                   "PathYetAnotherMakeUniqueName", "SHLimitInputEdit", "SHRestricted", "ILSaveToStream", "ILCreateFromPathA",
                   "PrintDlgExA", "PrintDlgExW", "PageSetupDlgA", "PageSetupDlgW", "IUnknown_QueryService", "QISearch", "CLSIDFromProgID",
                   "CLSIDFromString",
                   "SHCreateStreamOnFileA", "SHCreateStreamOnFileW", "SHCreateStreamOnFileEx", "SHCreateMemStream", "IStream_Read", "IStream_Write", "IStream_Reset", "IStream_Size", "IStream_Copy", "IStream_ReadStr", "IStream_WriteStr", "PropVariantCopy", "CoGetContextToken", "CoGetObjectContext", "CoGetDefaultContext", "ExtractIconExW", "ExtractIconW", "SHDefExtractIconW", "UiaGetReservedNotSupportedValue", "UiaGetReservedMixedAttributeValue", "SHGetMalloc",
                   "OpenRegStream", "SHOpenRegStreamW", "SHOpenRegStreamA", "SHOpenRegStream2W", "SHOpenRegStream2A", "InitNetworkAddressControl",
                   "CreateRandomAccessStreamOnFile", "CreateStreamOverRandomAccessStream", "RoGetActivationFactory", "RoActivateInstance", "RoGetAgileReference", "RoFailFastWithErrorContext", "RoFailFastWithErrorContextInternal2", "CoCreateFreeThreadedMarshaler",
                   "SHGetDesktopFolder", "SHCreateItemFromIDList", "SHCreateShellItem", "CreateFileMoniker", "SHLoadIndirectString", "SHGetPropertyStoreFromParsingName", "ILGetSize", "ILGetNext", "ILFindLastID", "ILClone", "ILCloneFirst", "ILCombine", "ILFree", "ILCreateFromPathW", "SHILCreateFromPath", "SHParseDisplayName", "SHBindToParent", "SHGetDataFromIDListW", "ILIsEqual",
                   "CreateErrorInfo", "SetErrorInfo", "GetErrorInfo", "CoWaitForMultipleHandles", "OleGetClipboard", "OleSetClipboard", "ReleaseStgMedium", "OleRun",
                   "CoRegisterClassObject", "CoRevokeClassObject", "CoResumeClassObjects", "CoSuspendClassObjects", "CoAddRefServerProcess", "CoReleaseServerProcess",
                   "SHGetFileInfoW", "SHGetFileInfoA", "PathCompactPathW", "PathCompactPathA", "PathSetDlgItemPathW", "PathSetDlgItemPathA", "wnsprintfW", "wnsprintfA", "wvnsprintfW", "wvnsprintfA",
                   "RegisterDragDrop", "RevokeDragDrop", "DoDragDrop", "OleDuplicateData",
                   "RoOriginateError", "RoOriginateErrorW", "RoOriginateLanguageException", "GetRestrictedErrorInfo", "SetRestrictedErrorInfo", "RoClearError",
                   "RoGetErrorReportingFlags", "RoSetErrorReportingFlags", "RoRegisterActivationFactories", "RoRevokeActivationFactories", "RoTransformError",
                   "RoTransformErrorW", "RoGetMatchingRestrictedErrorInfo", "RoCaptureErrorContext", "IsErrorPropagationEnabled", "RoReportFailedDelegate",
                   "RoReportUnhandledError",
                   "SHCreateShellItemArray", "SHCreateShellItemArrayFromIDLists", "SHCreateShellItemArrayFromShellItem", "SHCreateShellItemArrayFromDataObject",
                   "SHSimpleIDListFromPath", "ILRemoveLastID", "ILAppendID", "ILIsParent", "ILFindChild", "SHGetPathFromIDListA", "SHGetFolderLocation", "SHGetNameFromIDList", "SHGetIDListFromObject",
                   "SHCreateItemWithParent", "SHCreateItemFromRelativeName", "SHCreateItemInKnownFolder", "SHGetKnownFolderItem", "SHGetItemFromDataObject", "SHGetItemFromObject", "SHBindToObject",
                   "SHCLSIDFromString", "SHAlloc", "SHFree", "SHCreateDataObject", "SetCurrentProcessExplicitAppUserModelID", "DllGetClassObject", "GetCurrentProcessExplicitAppUserModelID", "DragQueryFileW", "DragQueryFileA", "DragQueryPoint", "DragFinish", "DragAcceptFiles", "SHBrowseForFolderW", "SHBrowseForFolderA",
                   "FindExecutableW", "FindExecutableA", "ShellExecuteExA", "SHOpenFolderAndSelectItems", "SHOpenWithDialog", "SHAssocEnumHandlers", "SHAssocEnumHandlersForProtocolByApplication", "PickIconDlg", "Shell_GetCachedImageIndexW", "Shell_GetCachedImageIndexA",
                   "Shell_GetCachedImageIndex", "SHGetIconOverlayIndexW", "SHGetIconOverlayIndexA", "SHObjectProperties", "SHMultiFileProperties", "SHGetSetFolderCustomSettings",
                   "SHGetInstanceExplorer", "SHSetInstanceExplorer", "ExtractIconExA", "SHGetImageList",
                   "SHQueryRecycleBinW", "SHQueryRecycleBinA", "SHEmptyRecycleBinW", "SHEmptyRecycleBinA", "SHFreeNameMappings",
                   "ProgIDFromCLSID", "CLSIDFromProgIDEx", "OleRegGetUserType", "OleRegGetMiscStatus", "OleRegEnumVerbs", "OleRegEnumFormatEtc", "CoTreatAsClass",
                   "OleGetAutoConvert", "OleSetAutoConvert", "OleDoAutoConvert", "GetClassFile", "CoGetPSClsid", "CoIsOle1Class", "CreateDataAdviseHolder",
                   "CreateOleAdviseHolder", "OleCreateMenuDescriptor", "OleDestroyMenuDescriptor", "OleSetMenuDescriptor", "IsAccelerator", "OleTranslateAccelerator",
                   "CoBuildVersion", "OleBuildVersion", "CoGetCurrentProcess", "CoGetCurrentLogicalThreadId", "CoGetCallerTID", "CoGetState", "CoSetState",
                   "CoEnableCallCancellation", "CoDisableCallCancellation", "CoRegisterChannelHook", "CoAllowSetForegroundWindow", "CoQueryProxyBlanket", "CoCopyProxy",
                   "CoIsHandlerConnected", "IsValidInterface", "CoCreateInstanceFromApp", "CoLoadLibrary", "CoFreeLibrary", "CoFreeAllLibraries", "CoFileTimeNow",
                   "CoFileTimeToDosDateTime", "CoDosDateTimeToFileTime", "FreePropVariantArray", "StgConvertPropertyToVariant", "StgConvertVariantToProperty",
                   "CreateAntiMoniker", "CreatePointerMoniker", "CreateClassMoniker", "CreateGenericComposite", "MonikerCommonPrefixWith", "MonikerRelativePathTo",
                   "MkParseDisplayName", "CoGetObject",
                   "CreateDataCache", "OleCreateDefaultHandler", "OleCreateEmbeddingHelper", "OleCreate", "OleCreateEx", "OleCreateFromData",
                   "OleCreateFromDataEx", "OleCreateFromFile", "OleCreateFromFileEx", "OleCreateLink", "OleCreateLinkEx", "OleCreateLinkFromData",
                   "OleCreateLinkFromDataEx", "OleCreateLinkToFile", "OleCreateLinkToFileEx", "OleCreateStaticFromData", "OleLoad", "OleSave", "OleDraw",
                   "OleIsRunning", "OleLockRunning", "OleSetContainedObject", "OleNoteObjectVisible", "OleQueryCreateFromData", "OleQueryLinkFromData",
                   "OleGetIconOfClass", "OleGetIconOfFile", "OleMetafilePictFromIconAndLabel", "CoGetInstanceFromFile", "CoGetInstanceFromIStorage",
                   "CoMarshalHresult", "CoUnmarshalHresult", "CoGetCancelObject", "CoSetCancelObject",
                   "AssocCreate", "AssocCreateForClasses", "AssocQueryStringW", "AssocQueryStringA", "AssocQueryStringByKeyW", "AssocQueryStringByKeyA", "AssocQueryKeyW",
                   "AssocQueryKeyA", "AssocGetPerceivedType", "AssocIsDangerous", "SHCreateDefaultContextMenu", "CDefFolderMenu_Create2", "SHCreateDefaultExtractIcon",
                    "IsCharSpaceW", "IsCharSpaceA", "ChrCmpIA", "StrCmpCA", "StrCmpCW", "StrCmpICA", "StrCmpICW", "StrCmpNCA", "StrCmpNCW", "StrCpyW", "StrCatW",
                    "StrCatChainW", "StrCatBuffA", "StrNCatA", "StrDupA", "SHUnicodeToAnsi", "SHAnsiToUnicode", "SHAnsiToAnsi", "SHUnicodeToUnicode", "StrChrNW",
                    "StrChrIA", "StrStrNW", "StrStrNIW", "SHStripMneumonicW", "SHStripMneumonicA", "StrFormatByteSizeEx", "StrFormatByteSize64A", "StrFormatByteSizeA",
                    "StrFromTimeIntervalW", "StrFromTimeIntervalA", "SHFormatDateTimeW", "SHFormatDateTimeA", "StrRetToBSTR", "StrRetToStrA", "HashData", "UrlHashA",
                    "UrlHashW", "ParseURLW", "ParseURLA", "UrlGetLocationW", "UrlGetLocationA", "UrlCompareW", "UrlCompareA", "UrlIsNoHistoryA", "UrlIsNoHistoryW",
                    "UrlIsOpaqueA", "UrlIsOpaqueW", "PathCreateFromUrlAlloc", "PathFindNextComponentW", "PathFindNextComponentA", "PathFindSuffixArrayW",
                    "PathFindSuffixArrayA", "PathIsSameRootW", "PathIsSameRootA", "PathRemoveBlanksW", "PathRemoveBlanksA", "PathFindOnPathW", "PathFindOnPathA",
                    "PathMatchSpecExW", "PathMatchSpecExA", "PathBuildRootA", "PathMakePrettyA", "PathMakeSystemFolderA", "PathUnmakeSystemFolderA",
                    "PathParseIconLocationA", "PathRenameExtensionA", "PathUnExpandEnvStringsA", "PathUndecorateA", "SHRegOpenUSKeyW", "SHRegCreateUSKeyW",
                    "SHRegCloseUSKey", "SHRegQueryUSValueW", "SHRegQueryUSValueA", "SHRegWriteUSValueW", "SHRegWriteUSValueA", "SHRegDeleteUSValueW",
                    "SHRegDeleteEmptyUSKeyW", "SHRegDeleteUSValueA", "SHRegDeleteEmptyUSKeyA", "SHRegOpenUSKeyA", "SHRegCreateUSKeyA", "SHRegEnumUSKeyW",
                    "SHRegEnumUSKeyA", "SHRegEnumUSValueW", "SHRegEnumUSValueA", "SHRegQueryInfoUSKeyW", "SHRegQueryInfoUSKeyA", "SHRegDuplicateHKey", "SHRegGetIntW",
                    "SHDeleteOrphanKeyW", "SHDeleteOrphanKeyA", "SHRegGetPathA", "SHRegSetPathA", "SHRegGetValueFromHKCUHKLM", "GetAcceptLanguagesW",
                    "GetAcceptLanguagesA", "SHMessageBoxCheckW", "SHMessageBoxCheckA", "SHRunIndirectRegClientCommand", "WhichPlatform", "IsInternetESCEnabled",
                    "SHSetThreadRef", "SHGetThreadRef", "SHReleaseThreadRef", "SetProcessReference", "GetProcessReference", "SHCreateThreadRef",
                    "SHCreateThreadWithHandle", "SHCreateThread", "SHAllocShared", "SHLockShared", "SHUnlockShared", "SHFreeShared", "IUnknown_AtomicRelease",
                    "IUnknown_Set", "IUnknown_SetSite", "IUnknown_GetSite", "IUnknown_GetWindow", "ConnectToConnectionPoint", "IStream_WritePidl", "IStream_ReadPidl",
                    "SHSkipJunction", "SHCreateStreamWrapper", "SHGetViewStatePropertyBag", "MLLoadLibraryW", "MLLoadLibraryA", "MLFreeLibrary",
                    "SHSendMessageBroadcastW", "SHSendMessageBroadcastA", "GetMenuPosFromID", "SHIsChildOrSelf", "SHCreateShellPalette", "GetDpiForShellUIComponent",
                    "StrChrA", "StrChrW", "StrChrIW", "StrRChrA", "StrRChrW", "StrRChrIA", "StrRChrIW", "StrCmpNA", "StrCmpNW", "StrCmpNIA",
                    "StrCmpNIW", "StrCSpnA", "StrCSpnW", "StrCSpnIA", "StrCSpnIW", "StrRStrIA", "StrRStrIW", "StrStrA", "StrStrW", "StrStrIA",
                    "StrStrIW", "StrToIntA", "StrToIntW", "IntlStrEqWorkerA", "IntlStrEqWorkerW", "SHAddDataBlock", "SHRemoveDataBlock", "SHFindDataBlock",
                    "SHFreeDataBlockList", "SHReadDataBlockList", "SHWriteDataBlockList", "FDSA_Initialize", "FDSA_Destroy", "FDSA_InsertItem", "FDSA_DeleteItem",
                    "OleUIAddVerbMenuA", "OleUIAddVerbMenuW", "PdhVbGetDoubleCounterValue",
                    "RegisterScaleChangeEvent", "UnregisterScaleChangeEvent", "RegisterScaleChangeNotifications", "RevokeScaleChangeNotifications")
    shell_names += ("SHChangeNotifyRegister", "SHChangeNotifyDeregister", "SHChangeNotification_Lock", "SHChangeNotification_Unlock",
                    "SHChangeNotify", "DAD_SetDragImage", "DAD_ShowDragImage", "DAD_DragEnterEx", "DAD_DragMove", "DAD_DragLeave", "DAD_AutoScroll",
                    "ShellExecuteEx", "Shell_NotifyIcon", "DragQueryFile", "SHGetPathFromIDList", "DoEnvironmentSubst", "IsLFNDrive",
                    "ILCreateFromPath", "SHGetDiskFreeSpaceA", "SHRegOpenKeyA", "SHRegOpenKeyW", "SHRegCloseKey", "SHRegDeleteKeyW",
                    "SHRegQueryValueA", "SHRegQueryValueW", "SHRegQueryValueExA", "SHRegQueryValueExW", "SheChangeDirA", "SheChangeDirW",
                    "SheGetDirW", "SheGetDirA", "IsNetDrive", "Win32DeleteFile", "SHPathPrepareForWriteA", "SHGetFolderPathEx", "ShellExec_RunDLLW",
                    "ShellExec_RunDLLA", "ShellExec_RunDLL", "SHCoCreateInstance", "SHCreateStdEnumFmtEtc", "RegenerateUserEnvironment")
    # The names of new files and links, the merging of menus, and the pages, properties and settings programs share with the shell.
    shell_names += ("StrNCmpA", "StrNCmpW", "StrNCmpIA", "StrNCmpIW", "StrNCpyA", "StrNCpyW", "StrCpyNA", "PathQualify", "PathResolve",
                    "PathMakeUniqueName", "SHValidateUNC", "SHGetLocalizedName", "SHSetLocalizedName", "SHRemoveLocalizedName",
                    "SHGetNewLinkInfoW", "SHGetNewLinkInfoA", "SHGetNewLinkInfo", "Shell_MergeMenus", "SHCreatePropSheetExtArray",
                    "SHDestroyPropSheetExtArray", "SHAddFromPropSheetExtArray", "SHReplaceFromPropSheetExtArray", "SHPropStgReadMultiple",
                    "SHPropStgWriteMultiple", "SHPropStgCreate", "SHGetSetSettings", "ReadCabinetState", "Shell_GetImageLists",
                    "SHFormatDrive")
    # The windows and programs the shell opens for others, unread mail, and folders and lists put together.
    shell_names += ("ShellAboutW", "ShellAboutA", "Control_RunDLLW", "Control_RunDLLA", "Control_RunDLL", "OpenAs_RunDLLW",
                    "OpenAs_RunDLLA", "OpenAs_RunDLL", "RestartDialogEx", "RestartDialog", "GetFileNameFromBrowse",
                    "SHSetUnreadMailCountW", "SHGetUnreadMailCountW", "SHEnumerateUnreadMailAccountsW", "SHBindToFolderIDListParentEx",
                    "SHBindToFolderIDListParent", "SHGetRealIDL", "CIDLData_CreateFromIDArray", "SHGetAttributesFromDataObject",
                    "DllGetVersion", "ShlwapiDllGetVersion", "SHDoDragDrop", "SHTestTokenMembership", "SHIsFileAvailableOffline", "SHLoadInProc", "SHStartNetConnectionDialogW",
                    "SHUpdateImageW", "SHUpdateImageA", "SHUpdateRecycleBinIcon")
    shell_names += tuple(kind + call for kind in (
                    "CLIPFORMAT", "HACCEL", "HBITMAP", "HBRUSH", "HDC", "HENHMETAFILE", "HGLOBAL", "HICON", "HMENU", "HMETAFILE", "HMETAFILEPICT", "HPALETTE",
                    "HWND", "SNB", "STGMEDIUM", "WdtpInterfacePointer")
                         for call in ("_UserSize", "_UserMarshal", "_UserUnmarshal", "_UserFree"))
    icons = output / "shell-resources"
    run([sys.executable, shell_support / "make_icons.py", icons])
    run([triple + "-windres", "-O", "coff", "-I", icons, "-i", icons / "shell.rc", "-o", objects / "shell.res.o"])
    (output / "raven-shell.def").write_text("NAME raven-shell.dll\nEXPORTS\n" + "".join(definition_line(name, shell_defined.get(name)) for name in shell_names))
    run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{bases['shell']:#x},--no-insert-timestamp", *link_extra,
         "-o", output / "raven-shell.dll", *shell_objects, objects / "shell.res.o", output / "raven-shell.def", "-lshell32", "-luser32", "-lgdi32", "-ladvapi32", "-lkernel32", "-lole32", "-loleaut32", "-lshlwapi", "-luuid", "-lruntimeobject", "-lgcc"])
    # raven-picker.exe: the file dialog of every program, run apart from it so that the runtime can trust it with the host's files.
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "picker.c", "-o", objects / "picker.o"])
    run([triple + "-gcc", "-nostdlib", "-mwindows", f"-Wl,--entry,{'_raven_program_entry@0' if x86 else 'raven_program_entry'},--no-insert-timestamp", *link_extra,
         "-o", output / "raven-picker.exe", objects / "picker.o", shell_objects[5], shell_objects[13], shell_objects[3], "-L" + str(output), "-lravenhost",
         "-luser32", "-lgdi32", "-ladvapi32", "-lkernel32", "-lgcc"])
    # raven-host.exe: the bridge a Linux program the prefix exposes is started through.
    run([triple + "-gcc", "-c", *shell_flags, shell_support / "bridge.c", "-o", objects / "bridge.o"])
    run([triple + "-gcc", "-nostdlib", "-mwindows", f"-Wl,--entry,{'_raven_program_entry@0' if x86 else 'raven_program_entry'},--no-insert-timestamp", *link_extra,
         "-o", output / "raven-host.exe", objects / "bridge.o", output / "libravenhost.a", "-lkernel32", "-lgcc"])
    # control.exe: the control panel, a program on the public headers that asks for the common controls 6 in its manifest.
    control_support = repo / "native/guest/raven-control"
    control_objects = [objects / "control.o", objects / "control_res.o"]
    run([triple + "-gcc", "-c", "-O2", "-Wall", "-fno-builtin", f"-ffile-prefix-map={repo}=raven", control_support / "control.c", "-o", control_objects[0]])
    run([triple + "-windres", "-O", "coff", "-I" + str(control_support), "-i", control_support / "control.rc", "-o", control_objects[1]])
    run([triple + "-gcc", "-nostdlib", "-mwindows", f"-Wl,--entry,{'_raven_program_entry@0' if x86 else 'raven_program_entry'},--no-insert-timestamp", *link_extra,
         "-o", output / "control.exe", *control_objects, shell_objects[3], output / "libravenhost.a", "-luser32", "-lgdi32", "-ladvapi32", "-lcomctl32",
         "-lole32", "-luuid", "-lkernel32", "-lgcc"])
    # dism.exe: the feature servicing tool, as far as turning on the .NET Framework 3.5 from a local package and adding servicing packages;
    # a console program.
    dism_support = repo / "native/guest/raven-dism"
    for source in ("dism", "servicing", "appx"):
        run([triple + "-gcc", "-c", "-O2", "-Wall", "-fno-builtin", f"-ffile-prefix-map={repo}=raven", dism_support / f"{source}.c", "-o",
             objects / f"{source}.o"])
    # As on Windows, the tool asks to run as an administrator, and so do the installers it starts.
    run([triple + "-windres", "-O", "coff", "-I" + str(dism_support), "-i", dism_support / "dism.rc", "-o", objects / "dism_res.o"])
    run([triple + "-gcc", "-nostdlib", "-mconsole", f"-Wl,--entry,{'_raven_program_entry@0' if x86 else 'raven_program_entry'},--no-insert-timestamp", *link_extra,
         "-o", output / "dism.exe", objects / "dism.o", objects / "servicing.o", objects / "appx.o", objects / "dism_res.o", shell_objects[3],
         "-lruntimeobject", "-ladvapi32", "-lkernel32", "-lgcc"])
    # fondue.exe: Windows Features on Demand, which offers the .NET Framework 3.5 to a program that needs it and has dism.exe install it.
    run([triple + "-gcc", "-c", "-O2", "-Wall", "-fno-builtin", f"-ffile-prefix-map={repo}=raven", dism_support / "fondue.c", "-o", objects / "fondue.o"])
    run([triple + "-gcc", "-nostdlib", "-mwindows", f"-Wl,--entry,{'_raven_program_entry@0' if x86 else 'raven_program_entry'},--no-insert-timestamp", *link_extra,
         "-o", output / "fondue.exe", objects / "fondue.o", shell_objects[3], "-lcomdlg32", "-luser32", "-ladvapi32", "-lkernel32", "-lgcc"])
    # regedit.exe: the Registry Editor as setup programs run it, importing .reg files with /s.
    run([triple + "-gcc", "-c", "-O2", "-Wall", "-fno-builtin", f"-ffile-prefix-map={repo}=raven", dism_support / "regedit.c", "-o", objects / "regedit.o"])
    run([triple + "-gcc", "-nostdlib", "-mwindows", f"-Wl,--entry,{'_raven_program_entry@0' if x86 else 'raven_program_entry'},--no-insert-timestamp", *link_extra,
         "-o", output / "regedit.exe", objects / "regedit.o", shell_objects[3], "-ladvapi32", "-lkernel32", "-lgcc"])
    if "dwrite" in wanted:
        # The DirectWrite component: Raven code on the public headers, whose fonts come from the host through ravenhost.dll.
        dwrite_support = repo / "native/guest/raven-dwrite"
        dwrite_objects = [objects / "dwrite.o", objects / "dwrite_crt.o"]
        dwrite_flags = ["-O2", "-Wall", "-Wno-unused-function", "-Wno-unused-variable", "-ffreestanding", "-fno-builtin", f"-ffile-prefix-map={repo}=raven"]
        if x86:
            # Widths are kept as they are stored: the x87 registers would compare them with more digits than the caller was told.
            dwrite_flags += ["-msse2", "-mfpmath=sse", "-mincoming-stack-boundary=2"]
        run([triple + "-gcc", "-c", *dwrite_flags, "-I" + str(dwrite_support), dwrite_support / "dwrite.c", "-o", dwrite_objects[0]])
        run([triple + "-gcc", "-c", *dwrite_flags, dwrite_support / "crt.c", "-o", dwrite_objects[1]])
        factory_export = definition_line("DWriteCreateFactory", decorated(dwrite_objects)["DWriteCreateFactory"])
        (output / "raven-dwrite.def").write_text("NAME raven-dwrite.dll\nEXPORTS\n" + factory_export)
        image_base = 0x1fb00000 if x86 else 0x1fb000000
        run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{image_base:#x},--no-insert-timestamp", *link_extra,
             "-o", output / "raven-dwrite.dll", *dwrite_objects, output / "raven-dwrite.def", "-L" + str(output), "-lravenhost", "-lgdi32", "-lkernel32", "-lgcc"])
    if "d2d1" in wanted:
        # The Direct2D component: Raven code on the public headers; surfaces live with the host and are drawn with Skia through ravenhost.dll,
        # text comes from the DirectWrite component and pictures from the imaging component.
        d2d1_support = repo / "native/guest/raven-d2d1"
        d2d1_objects = [objects / "d2d1.o", objects / "d2d1_shader_run.o", objects / "d2d1_crt.o"]
        d2d1_flags = ["-O2", "-Wall", "-Wno-unused-function", "-Wno-unused-variable", "-ffreestanding", "-fno-builtin", "-fno-math-errno",
                      f"-ffile-prefix-map={repo}=raven"]
        run([triple + "-gcc", "-c", *d2d1_flags, "-I" + str(d2d1_support), d2d1_support / "d2d1.c", "-o", d2d1_objects[0]])
        run([triple + "-gcc", "-c", *d2d1_flags, d2d1_support / "shader_run.c", "-o", d2d1_objects[1]])
        run([triple + "-gcc", "-c", *d2d1_flags, repo / "native/guest/raven-dwrite/crt.c", "-o", d2d1_objects[2]])
        # Programs linked with the SDK's import library (Office, the Windows App SDK's compositor) bind the first five functions by number.
        d2d1_exports = decorated(d2d1_objects)
        numbered = ("D2D1CreateFactory", "D2D1MakeRotateMatrix", "D2D1MakeSkewMatrix", "D2D1IsMatrixInvertible", "D2D1InvertMatrix")
        (output / "raven-d2d1.def").write_text("NAME raven-d2d1.dll\nEXPORTS\n" + "".join(
            definition_line(name, d2d1_exports[name]).rstrip() + f" @{number}\n" for number, name in enumerate(numbered, 1)) + "".join(
            definition_line(name, d2d1_exports[name]) for name in (
                "D2D1ComputeMaximumScaleFactor", "D2D1ConvertColorSpace", "D2D1CreateDevice", "D2D1CreateDeviceContext", "D2D1SinCos", "D2D1Tan",
                "D2D1Vec3Length")))
        image_base = 0x1fa00000 if x86 else 0x1fa000000
        run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{image_base:#x},--no-insert-timestamp", *link_extra,
             "-o", output / "raven-d2d1.dll", *d2d1_objects, output / "raven-d2d1.def", "-L" + str(output), "-lravenhost", "-ldwrite",
             "-lwindowscodecs", "-luser32", "-lgdi32", "-lkernel32", "-lgcc"])
    if "uianimation" in wanted:
        # The Windows Animation component: Raven code on the public headers, the classes UIAnimation.dll registers.
        animation_support = repo / "native/guest/raven-uianimation"
        animation_objects = [objects / "uianimation.o", objects / "uianimation_crt.o"]
        animation_flags = ["-O2", "-Wall", "-Wno-unused-function", "-Wno-unused-variable", "-ffreestanding", "-fno-builtin", "-fno-math-errno",
                           f"-ffile-prefix-map={repo}=raven"]
        run([triple + "-gcc", "-c", *animation_flags, "-I" + str(animation_support), animation_support / "uianimation.c", "-o", animation_objects[0]])
        run([triple + "-gcc", "-c", *animation_flags, repo / "native/guest/raven-dwrite/crt.c", "-o", animation_objects[1]])
        (output / "raven-uianimation.def").write_text("NAME raven-uianimation.dll\nEXPORTS\nDllCanUnloadNow PRIVATE\nDllGetClassObject PRIVATE\n")
        run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{0x1f900000 if x86 else 0x1f9000000:#x},--no-insert-timestamp",
             *link_extra, "-o", output / "raven-uianimation.dll", *animation_objects, output / "raven-uianimation.def", "-L" + str(output), "-lravenhost",
             "-luuid", "-lkernel32", "-lgcc"])
    if "crt" in wanted:
        # The C runtime component: the Universal CRT entry points programs import from ucrtbase.dll.
        crt_object = objects / "ucrtbase.o"
        run([triple + "-gcc", "-c", "-O2", "-w", "-ffreestanding", "-fno-builtin", f"-ffile-prefix-map={repo}=raven",
             repo / "native/guest/raven-crt/ucrtbase.c", "-o", crt_object])
        run([triple + "-gcc", "-shared", "-nostdlib", f"-Wl,--entry,{entry_point},--image-base,{bases['crt']:#x},--no-insert-timestamp", *link_extra,
             "-o", output / "ucrtbase.dll", crt_object, "-lkernel32", "-lgcc"])
    result = dict(commands=records,
                  component_sha256={name: hashlib.sha256((output / name).read_bytes()).hexdigest()
                                    for name in ("comctl32.dll", "raven-user32.dll", "raven-shell.dll", "raven-dwrite.dll", "raven-d2d1.dll", "raven-uianimation.dll",
                                                 "ucrtbase.dll")
                                    if (output / name).exists()},
                  user32_exports=exported)
    (output / "provenance.json").write_text(json.dumps(result, indent=2) + "\n")
    print(output / "comctl32.dll")


if __name__ == "__main__":
    main()

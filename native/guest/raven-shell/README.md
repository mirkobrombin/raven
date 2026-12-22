# Shell component

`shell.c` is Raven code, built by `scripts/provision-controls.py` into `raven-shell.dll` on the
public Windows headers. It supplies what the system libraries of the guest cannot answer on their own:

- the common file dialogs: `GetOpenFileName`, `GetSaveFileName` and the `IFileOpenDialog` /
  `IFileSaveDialog` objects (with `IFileDialogCustomize` check boxes), all driven by one dialog
  template assembled in memory and shown by the dialog manager of the user32 component;
- the other common dialogs of `comdlg32.dll`: `ChooseColor` (`color.c`), `ChooseFont` (`font.c`), `FindText` and `ReplaceText` (`find.c`), with
  the control numbers, hooks, templates and registered messages programs know them by;
- shell items (`IShellItem`, `IShellItemArray`) and `SHCreateItemFromParsingName`;
- the class registry behind `CoCreateInstance`, which creates the file dialog classes.
- `ExtractIconExW` and `ExtractIconW`: the icons of a program, a library or an .ico file, at the system's large and small sizes.
- UI Automation's reserved "not supported" and "mixed attribute" values, one object each for the process.
- the task allocator, through `CoGetMalloc` and the shell's `SHGetMalloc`.
- the error objects of automation (`errorinfo.c`): `CreateErrorInfo` makes one, `SetErrorInfo` hands it to the calling thread and
  `GetErrorInfo` takes it back, once.
- the free-threaded marshaler (`CoCreateFreeThreadedMarshaler`), which agile objects aggregate: it marshals interface pointers between
  the apartments of the process as the pointers themselves.
- streams over registry values (`SHOpenRegStream`, `SHOpenRegStream2`, `OpenRegStream`), written back when a writable one is released.
- the network address control that `InitNetworkAddressControl` registers (`netaddress.c`): an edit field that reads a host name or an
  IPv4 or IPv6 address with an optional port.
- item id lists and the file system namespace (`folder.c`): `SHGetDesktopFolder`, `IShellFolder`, `IEnumIDList` and the `IL*` calls.
- shell items from lists, folders, known folders and data objects (`itemlist.c`), their arrays and what they bind to (`itemarray.c`).
- dropped files (`filedrop.c`): `DragQueryFile` and the data object that carries files between windows.
- `SHBrowseForFolder` (`browse.c`), which chooses the folder in the file dialog.
- who opens a document, showing it in its folder, and the recycle bin of drive C: (`opening.c`).
- what the registry says of an embedded class (`oleclass.c`): its names, verbs, formats and replacements, and the class of a file.
- the monikers of the system (`moniker.c`): files, items, classes, pointers, new objects and their composites; what they lead to, how
  names become monikers and their form in a stream are in `monikerbind.c`.
- the objects a document embeds: the pictures kept of them (`olepicture.c`, `olecache.c`), the handler that stands for an object until its
  program runs, and for links (`olehandler.c`), the calls that make, load, save and draw them (`olecontain.c`), objects shown as icons
  (`oleicon.c`) and how handles, media and interfaces travel in a call (`olewire.c`).
- the holders of an object's listeners (`oleadvise.c`), the menu bar and keys it shares with its container (`olemenu.c`), and the small
  calls about threads, libraries and proxies (`comcalls.c`).
- the known folder manager (`knownfolder.c`): `IKnownFolderManager` and `IKnownFolder` for the standard folders, with their
  canonical names, categories, CSIDL numbers and paths, and the lookup of the folder that holds a path.

Its exports replace the same-named exports of `comdlg32.dll`, `ole32.dll`, `shell32.dll` and `uiautomationcore.dll`
for programs that import those libraries. Setting `RAVEN_TRACE_SHELL` to a guest file path appends one line per
interface request and dialog call to that file.

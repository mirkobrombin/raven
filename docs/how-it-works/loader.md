---
title: "Loading programs and libraries"
order: 5
description: "How Raven reads a Windows executable, finds the libraries it imports, binds its imports and starts it: the PE reader, the search order, API sets, side-by-side assemblies and .NET programs."
covers: ["native/peparse", "native/pe", "native/nt/loader.cpp", "native/nt/loader.h", "native/nt/dependencies.cpp", "native/nt/apiset.cpp", "native/nt/actctx.cpp", "native/nt/actctx.h"]
---
Before a program runs, Raven does what the Windows loader does: it reads the executable, finds every library it needs, places them in memory, connects each import to the function it names, and runs each library's initialisation before the program's entry point.

## Reading the file

Windows executables and libraries are PE files. Raven reads them with a reader written in Rust (`native/peparse`): the headers and sections, the import, delayed import and export tables, and the resources. Every offset and size in the file is checked against the bytes it points into, and every sum against overflow. A file that breaks a rule is refused with the reason, never read past its end, so a damaged or hostile file cannot make the loader read memory it should not.

## Placing an image in memory

Sections are mapped where the image asks to be, with the protection each section declares: code executable and read-only, data writable. A library that cannot have its preferred address is moved and its relocations are applied; every fixup is checked before any is applied.

A library's file is mapped read-only and shared between every process that loads it, so a library of hundreds of megabytes is read from disk once, not once per program.

## Finding libraries

For each library a module imports, the loader looks, in order:

1. Among the libraries already loaded.
2. In the side-by-side assemblies the module's manifest names, a private assembly beside the program among them.
3. Beside the program, then in the system folder.

Most system libraries are not files at all: Raven answers them itself (see [How calls are answered](/docs/how-it-works/system-calls/)). A program that ships its own copy of a library Windows lets it replace, such as `d3d9.dll` from a graphics wrapper, gets its own copy instead.

### API sets

Modern Windows libraries import from names such as `api-ms-win-core-synch-l1-2-0.dll`. These are **API set contracts**: names for a group of functions, not files. Raven ties each contract to the system library that implements it (`native/nt/apiset.cpp`). C runtime contracts resolve to Raven's C runtime component, whatever version the module names.

### Side-by-side assemblies

A manifest, embedded in a program or beside it, can name side-by-side assemblies: specific versions of the common controls, of the Visual C++ runtime, or private assemblies of the program's own. Raven reads the manifests into **activation contexts** (`native/nt/actctx.cpp`): the assemblies, the libraries and window classes each declares, and the COM classes it serves without the registry. The process starts with the context of its own manifest, and each thread keeps the stack of contexts it activated, as on Windows.

## Binding and starting

Each import is bound to the export it names, by name or by number. A missing library or export stops the program before it starts. Raven reports every import it could not resolve at once, the first one leading, so a program with several missing pieces shows all of them in one run.

Then each library's entry point runs with `DLL_PROCESS_ATTACH`, in dependency order, and the program's thread-local storage callbacks run before the entry point, as Windows orders them. When a thread starts or ends, the executable's TLS callbacks are told first, then every loaded library in load order (in reverse order on exit), except libraries that asked not to be told.

## .NET programs

A .NET program carries a runtime header in its image. Windows starts such a program at `_CorExeMain` in `mscoree.dll` whatever its entry point says, and Raven does the same. A .NET program built for any processor (a 32-bit file with only managed code) runs as a 64-bit process, as on 64-bit Windows: its headers are rewritten in memory to the 64-bit form the loader of such a process expects.

## Where to read

| Path | What it holds |
| --- | --- |
| `native/peparse/` | The PE reader, in Rust |
| `native/pe/` | Images in memory, relocations, the set of loaded modules and their export indexes |
| `native/nt/loader.cpp`, `dependencies.cpp` | Finding, ordering and binding libraries |
| `native/nt/apiset.cpp` | API set contracts |
| `native/nt/actctx.cpp` | Manifests and activation contexts |

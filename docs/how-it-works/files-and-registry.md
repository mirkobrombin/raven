---
title: "Files and the registry"
order: 8
description: "How Windows paths become Linux paths, why case does not matter, how program layers reach the file system, and how one registry is shared by every process of a prefix."
covers: ["native/nt/paths.cpp", "native/nt/paths.h", "native/nt/file_api.cpp", "native/nt/pipe.cpp", "native/nt/registry.cpp", "native/nt/registry.h", "native/nt/registry_api.cpp"]
---
## Drives

A prefix is a folder. Its `drive_c` folder is the `C:` drive; any other `drive_<letter>` folder is that drive letter. `Z:` is special: it shows your Linux files at their own spelling, but only the ones the sandbox grants (see [Sandbox and layers](/docs/how-it-works/sandbox-and-layers/)).

A program's profile is `C:\Users\<you>`, made the first time a program asks for it, together with `AppData\Roaming`, `AppData\Local\Temp`, `Documents` and `Desktop`. The user name a program sees is your Linux login name (`$USER`).

## From a Windows path to a Linux one

Raven turns every path a program gives into a full drive-qualified path, without `.` or `..` parts, then into a Linux path on the drive's folder.

**Case.** Windows file names ignore case; Linux names do not. When a name is not found as spelled, Raven looks in the folder for an entry that differs only by case, so a program that asks for `Config.INI` finds `config.ini`. Each folder's entries are indexed by their upper-case spelling: programs look for files that are not there by the hundred, and each miss must be cheap.

**Speed.** A path on a drive of the prefix is looked up from the drive's folder, held open, so the kernel walks only the part below it, not every folder above the prefix on each call. Path lookups that change nothing are served beside the runtime's turn (see [Threads and waits](/docs/how-it-works/threads-and-waits/)).

**Layers.** For a program that has a layer, a path it does not own resolves to its layer's copy when there is one. Before the program changes a file it does not own, the file is copied into its layer, and the path names the copy from then on. Deleting such a file only hides it from that program. A folder listing shows the prefix's entries and the layer's together, less what the program deleted.

**32-bit programs.** As on 64-bit Windows, a 32-bit program that asks for `C:\Windows\System32` is sent to `C:\Windows\SysWOW64`, unless it turned the redirection off.

## Files

`CreateFile`, `ReadFile`, `WriteFile` and their relatives are answered on the Linux file the path resolves to. Reading and writing an ordinary file, moving its pointer and asking its size are served beside the turn, so threads doing file work do not wait for one another. Overlapped transfers complete through events and completion ports as on Windows.

**Pipes.** Named and anonymous pipes move their data through Linux sockets. A server end listens for clients; a client end is connected when it opens the pipe.

## The registry

Every process of a prefix sees one registry, as every program on a Windows machine does. It lives in one hive file in the prefix, `registry.dat`.

A change is not written by rewriting the hive: it is appended to the hive file as a record, under a lock the processes of the prefix share. Each process reads the records others appended since it last looked, before its next call, so a value one program writes is the value another reads next. When the records outgrow the hive they change, the file is written again whole, atomically.

Registry calls hold the registry's own lock and are served beside the runtime's turn, so several threads read and write keys at once. Key names sort without regard to case, as in a real hive.

**Layers.** A change to a key a program does not own goes to a hive file of that program's own, read over the shared one: the program sees its change, no other program does. The keys through which programs join the system (what runs at start, what is installed, file associations, COM classes, services, fonts) are always shared.

**Windows' own values.** A new hive is seeded with the values Windows ships that programs read to learn where they are and what they run on: the system's version, folders, fonts and the like.

## Where to read

| File | What it holds |
| --- | --- |
| `native/nt/paths.cpp`, `paths.h` | Drives, case, layers and redirection |
| `native/nt/file_api.cpp` | File calls |
| `native/nt/pipe.cpp` | Pipes |
| `native/nt/registry.cpp`, `registry.h`, `registry_api.cpp` | The registry, its hive file and its layers |

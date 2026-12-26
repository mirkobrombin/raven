---
title: "Sandbox and layers"
order: 4
description: "What a program can reach of your Linux files, how grants work, the Landlock confinement under it, and how Raven decides what each program owns in a shared prefix."
covers: ["native/nt/sandbox.cpp", "native/nt/sandbox.h", "native/nt/confine.cpp", "native/nt/confine.h", "native/nt/apps.cpp", "native/nt/apps.h", "native/nt/snapshot.cpp", "native/nt/paths.h"]
---
Raven keeps two promises about a Windows program: it reaches none of your Linux files unless you hand them over, and what it changes in the prefix can be told apart from what other programs changed. The first is the **sandbox**, the second the **layers**. Both hold for every program, without setup. [Prefixes](/docs/run-apps/prefixes/) describes what they mean in daily use; this page describes how they work.

## What a program sees of your files

A program sees the prefix: its `C:` drive, any further drives the prefix has, and its registry. Your Linux files are not there. They appear on the `Z:` drive only as far as they are **granted**, at their Linux spelling: a granted `/home/you/Pictures` is `Z:\home\you\Pictures`, and the folders above it show only the way to it, not what else they hold. A path that is not granted reads as missing to every call, and nothing can be made there.

Grants come from four places:

- **At launch**: the program's own folder and every path named on its command line. A file stays granted to the program, so that a second start can pass it to the copy that already runs.
- **The file dialog**: a file or folder chosen in Raven's file dialog, to open or to save, is granted to the program for reading and writing. It stays granted.
- **The control panel**: its Privacy & security page grants folders to every program of the prefix or to one of them.
- **`sandbox.conf`**: the file beside the prefix the control panel writes. `read PATH` and `write PATH` grant a path to every program, `app-read PROGRAM<tab>PATH` and `app-write PROGRAM<tab>PATH` to one; `network off` and `app-network-off PROGRAM` take the network away.

A line for one program also applies to the programs it starts, and to the programs these start in turn. On Windows, a program also gives its access to the programs it starts. Thus a launcher that can write to a game folder gives this access to the game. When you remove the line, the program and the programs it started lose the access.

Paths are compared after following links as far as they exist, so a link cannot lead out of a grant.

The file dialog and the control panel are themselves Windows programs, but **trusted**: they come from Raven's own folder, which no program can change, they see every file, and only they can grant one. No other program may write into them, start threads in them or drive their windows.

## The confinement under it

The checks above live in the runtime, which answers every file call. Should a program ever find its way past them, a second barrier holds: on kernels with Landlock (Linux 5.13 and later), the runtime confines itself and the programs it starts to the prefix, Raven's own files, the system's libraries and devices, and the paths granted at launch.

What cannot be known in advance, a grant made later through the file dialog, goes through a **broker**: a process started before the confinement, outside it. The runtime asks the broker, which checks the grant itself, opens the path and hands back the descriptor; it also makes, removes and renames on granted paths, starts Raven's trusted programs, and opens web addresses with your desktop's handler. The broker checks the file it opened is the one granted, whatever a link swapped meanwhile.

Where the kernel can, abstract Unix sockets outside the confinement are closed too. `RAVEN_TRACE_CONFINE=1` tells whether the confinement took effect.

## Host bridges

A host bridge is a named pipe that a Linux program, its helper, serves instead of a program of the prefix. Software outside Raven installs the helper.

- The line `bridge NAME` in `sandbox.conf` gives the pipe `\\.\pipe\NAME` to the bridge. A name has letters, digits, `.`, `_` and `-`.
- The file `/usr/share/raven/bridges/NAME.conf` names the helper, in the line `helper = /absolute/path`.

Only root can have write access to that file, to the helper and to the folders above them. Symbolic links are not permitted there.

When a program opens the pipe, the broker starts a new helper outside the confinement. The helper gets the path of the prefix as its argument and the connection, a socket, as descriptor 3. It starts in the folder `/`. The connection is a byte stream.

No program of the prefix can serve the pipe: `CreateNamedPipe` fails with error 5. When there is no permitted helper, an open fails with error 2, and `sandbox.log` in the prefix gets a line with the refused file. When the runtime is not confined, an open fails with error 5.

## What each program owns

Programs in one prefix see one another, as on a Windows machine: an add-in finds the program it extends, a launcher finds the games it installed. What keeps them apart is ownership.

**An installation owns what it changed.** Before an installer runs, Raven takes a snapshot of the prefix (the ten newest are kept). When the installation ends, Raven compares the prefix with the snapshot: the folders and files the installer made or changed, and the registry keys it made or whose values it changed, belong to the program it installed. An installation that changed nothing installed nothing.

**A program owns what it makes where nothing was.** A launcher that downloads a game owns the game's files, so when the game later changes them, it changes what its launcher owns.

**A program nothing installed** is known by its executable, by file name and a digest of where it is, so two programs of the same name stay apart. A portable program that lives in a folder of the prefix owns that folder.

The records are in `<prefix>.apps`, which a confined runtime may only read.

## Layers

A program writes straight into what it owns. What it changes **anywhere else** in the prefix lands in its own **layer** in `<prefix>.layers/<program>/`, which only it sees. The program reads the prefix with its layer on top, so it sees its own changes; other programs see the prefix as it was. A layer can be listed and thrown away at any time (`--list-apps`, `--discard-layer`, or the Snapshots page of the control panel), which undoes everything that program changed outside what it owns.

Some things are everyone's and never go to a layer: your documents, the temporary folders, drives other than `C:`, and the registry keys through which programs join the system: what runs at the next start, what is installed and how to remove it, file associations and COM classes, shared libraries, services and fonts. Installers and Windows' own programs write into the prefix directly, as they always did.

## Where to read

| File | What it holds |
| --- | --- |
| `native/nt/sandbox.cpp`, `sandbox.h` | Grants, `sandbox.conf`, trusted programs |
| `native/nt/confine.cpp`, `confine.h` | The Landlock confinement and the broker |
| `native/nt/apps.cpp`, `apps.h` | Program identity, ownership, layers |
| `native/nt/snapshot.cpp` | Snapshots before installations |
| `native/nt/paths.h`, `paths.cpp` | Drives, `Z:`, and how a Windows path becomes a Linux one |

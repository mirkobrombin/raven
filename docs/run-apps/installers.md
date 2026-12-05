---
title: "Installers and runtimes"
order: 2
description: "Run a program's own installer as you would on Windows, install the runtimes it needs (Visual C++, DirectX, .NET Framework, OpenAL), and undo an installation."
covers: ["native/nt/elevation.cpp", "native/nt/apps.cpp", "native/nt/snapshot.cpp", "native/guest/raven-msi", "scripts/native-redist-matrix.py", "scripts/native-directx-redist.py", "scripts/native-dotnet-setup.py"]
---
Raven runs a program's installer unmodified: the `setup.exe` or `.msi` the vendor publishes, with its own pages, choices and progress bar. There is no list of supported installers and no recipe per program. What the installer does is what Windows would let it do.

## Run an installer

```sh
build/native/raven --run-process --execution=native --desktop=wayland /path/to/setup.exe
```

For a Windows Installer package, run `msiexec.exe` with it, as on Windows:

```sh
build/native/raven --run-process --execution=native --desktop=wayland \
  build/native/msiexec.exe -- /i /path/to/package.msi
```

When the installer ends, the program is in the prefix, with its Start menu entries, file associations and uninstaller registered as the installer left them.

## Installers are recognised

Raven treats a program as an installer when its manifest asks for administrator rights, when its name says so (`setup`, `install`, `uninst`, `update`, `patch`, `redist`, or an `-Inst` token as in `Product-Inst.exe`), when it is `msiexec.exe`, or when it installs Windows Installer packages itself. Such a program:

- **gets a snapshot** of the prefix taken before it runs. The ten newest snapshots are kept;
- **owns what it changed.** When it ends, Raven compares the prefix with the snapshot, and the files and registry keys the installation made or changed belong to the program it installed. See [Sandbox and layers](/docs/how-it-works/sandbox-and-layers/#what-each-program-owns).

Programs an installer starts (an unpacked `setup.exe`, a bundled runtime installer) install with it.

A program **starts elevated**, as after a User Account Control prompt, when its manifest asks for administrator rights, or when it is a 32-bit program that states no execution level and is named like a setup program (`setup`, `install`, `update`, `patch`, `upgrade`), which Windows also starts elevated. `--elevated` on the command line does the same for any program.

`RAVEN_NO_SNAPSHOT=1` skips the snapshot, for an installer you run often in a throwaway prefix.

## Runtimes

Many programs need a runtime installed first. Their own setups usually install it for you; you can also run Microsoft's packages yourself, silent or with their windows:

| Runtime | Packages | Tested |
| --- | --- | --- |
| Visual C++ | 2005 to 2022, 32-bit and 64-bit | Each alone, and all twelve together in one prefix, oldest first and newest first, then the older ones again over the newer: every program built against each runtime still runs |
| DirectX | End-User Runtimes of June 2010 | D3DX, the shader compiler, XAudio2, X3DAudio and XInput load from the system folders and work, in both widths; a second run over the installed runtimes succeeds |
| .NET Framework | 4.8 offline installer, `/q /norestart` | The installer unpacks itself, hands over to its own setup, and a program then runs on the framework |
| OpenAL | Creative's installer | The router and its DirectSound wrapper answer in both widths |

Raven's own components cover what these runtimes provide for programs that never install them: its C runtime answers the universal C runtime contracts, and its XAudio2 2.9 and Direct3D libraries are always present.

## Programs tested through their installers

Each of these is installed from the vendor's own installer and used as a person uses it, on a fresh prefix, in Raven's test suite:

| Program | What the test does |
| --- | --- |
| 7-Zip | Installs from both the EXE and the MSI package, then uses the file manager |
| Notepad++ | Creates, saves and reopens a document across three sessions |
| VLC | Installs and plays a video, checking the frames it shows |
| KeePass 2.57 | Installs the .NET Framework 4.8 it asks for, then keeps passwords in it |
| Mp3tag | Installs and tags a folder of MP3 files |
| paint.net 5.2 | Installs, draws and saves a picture |

## Remove a program

A program's uninstaller works as on Windows; run it from the control panel's Apps page or directly. To throw away what a program changed outside what it owns, discard its layer:

```sh
build/native/raven --list-apps
build/native/raven --discard-layer <program>
```

The control panel's Snapshots page does the same on screen. See [Prefixes](/docs/run-apps/prefixes/).

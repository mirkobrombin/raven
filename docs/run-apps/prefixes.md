---
title: "Prefixes and snapshots"
order: 1
description: "Where installed programs live, when another prefix is worth it, Raven's built-in tools and snapshots."
---
A prefix is the Windows installation programs see: its drives, registry, settings and installed programs. You do not have to choose one. Without `RAVEN_PREFIX`, Raven uses `$HOME/.local/share/raven/default`, and every program you install goes there, as it would on one Windows PC.

Programs in the same prefix see each other, and each one still keeps its own changes apart from the others. Set `RAVEN_PREFIX` only when you want a program fully apart, for example to try something you may throw away.

## Why one prefix is enough

With Wine, a separate prefix is the usual way to keep programs from breaking each other: everything in a prefix is shared, so one installer can overwrite what another program relies on, and every program can read your home folder. Raven divides the prefix itself, so you get that separation without managing prefixes:

- **Each program owns what it installed.** When an installer ends, what it made belongs to the program it installed. A program writes what it owns in place, where the others see it, as on Windows.
- **What a program changes elsewhere stays its own.** A change to anything it does not own, such as a system file or a registry key another program uses, goes to a layer only that program sees. The others keep the original, and throwing the layer away undoes the change for that program alone.
- **What Windows shares stays shared.** Your documents, the temporary folders and the registry keys every program reads, such as Run, Uninstall and file types, are common to all, so programs still work together: one opens the files another made, an uninstaller finds its entry.
- **No program reaches your Linux files on its own.** A program sees only its own folder, the paths on its command line and what you choose in its file dialogs. Everything else is refused and written to `sandbox.log`. On kernels with Landlock, Raven confines itself too.
- **Installers start from a snapshot.** Raven takes one before every installer it recognises, so a bad installation is one `--restore-prefix` away.

A second prefix adds one thing on top: programs in it do not see the programs, files and shared settings of the first. That is useful for an experiment or a clean bug report, and rarely needed otherwise.

The prefix is separate from the Linux runtime that runs the application. It does not boot Windows or contain a Windows kernel. Raven supplies the system services and loads its guest components alongside the application's libraries.

## What it contains

| Location | Contents |
| --- | --- |
| `drive_c/` | The application's `C:` drive |
| `drive_c/windows/system32/` | 64-bit system tools and files |
| `drive_c/windows/syswow64/` | 32-bit system tools and files |
| `drive_c/Program Files/` | The usual location for 64-bit applications |
| `drive_c/Program Files (x86)/` | The usual location for 32-bit applications |
| `drive_c/Users/` | Windows user folders |
| `registry.dat` | Raven's persistent registry data |

Raven creates the initial folders automatically. The Windows Fonts folder contains links to available host fonts. On process startup, the launcher copies the system tools available beside the runtime into the prefix and registers the supplied COM components when needed. Which components are available depends on your build: the nightly build has them all, a build from source the [components](/docs/contribute/building/#the-components) it was configured with.

## How it differs from a Wine prefix

Both projects use the word *prefix* for the directory that holds a Windows environment. That shared term does not make their prefixes interchangeable.

Raven uses `RAVEN_PREFIX`, its own registry format and drive mapping, and its own loader and system components. A Wine prefix is prepared for Wine's runtime and configuration tools. Do not point Raven at an existing Wine prefix or use `wineboot`, `winecfg` or Winetricks to configure a Raven prefix. Create a new Raven prefix and run the application's installer through Raven.

Software that installs standard Windows dependencies can still use Windows installers inside Raven. Those installed packages belong to the prefix they were installed in.

## What each program owns

When an installer ends, what it made belongs to the program it installed. A program nothing installed is known by its executable, and owns the folder it runs from inside the prefix.

Each program writes what it owns, and whatever it creates where nothing was, in place, where every program sees it. What it changes anywhere else in the prefix goes to a layer only that program sees. Your documents, the temporary folders and the registry keys Windows reads for every program, such as Run, Uninstall and file types, stay shared.

```sh
build/native/raven --list-apps
build/native/raven --discard-layer NAME
```

`--list-apps` names the programs; `--discard-layer` throws away one program's layer. The control panel does the same.

## What a program can reach

A program sees none of your Linux files except the ones you hand it: its own folder, the host paths on its command line, and what you choose in its file dialogs, which appear under `Z:` at their usual spelling. Anything else it asks for is refused and written to the prefix's `sandbox.log`. The control panel manages the folders programs may open, network access, the refusals and the Linux programs the prefix may hand files to; the settings live in `sandbox.conf` in the prefix.

Snapshots cover the prefix, not files a program changes in the host folders you handed it.

## Use another prefix

Only if you want to. A second prefix is a second Windows installation: programs in it see nothing of the first one.

```sh
export RAVEN_PREFIX="$HOME/.local/share/raven/experiment"
build/native/raven --snapshot-prefix clean
```

This creates the initial directories and saves a snapshot. System tools are prepared when you first run a process. Use an absolute path, and keep the variable set for the installer, the installed program and any tools you run on its behalf; a new terminal needs the same `export` again. For a single command, set it inline:

```sh
RAVEN_PREFIX="$HOME/.local/share/raven/experiment" \
  build/native/raven --run-process --execution=native \
  --desktop=wayland /path/to/editor.exe
```

## Built-in tools

The nightly build has these programs in `runtime/`; a build from source with the [installer and desktop components](/docs/contribute/building/#the-components) places them beside `build/native/raven`. Run them through Raven in the prefix you want to manage: the default one, or the one `RAVEN_PREFIX` names.

| Program | Use |
| --- | --- |
| `control.exe` | Raven's settings panel: system information, personalization, installed applications and runtime options |
| `regedit.exe` | Import Windows `.reg` files into this prefix; the current implementation has no graphical registry browser |
| `msiexec.exe` | Install or remove Windows Installer packages |
| `regsvr32.exe` | Register a COM DLL in the prefix |
| `dism.exe` | Query or enable Raven's supported Windows features; currently `NetFx3` |
| `fondue.exe` | Ask for and install the supported .NET Framework 3.5 feature from a local package |

These are the implementations supplied by Raven and its open source components. Their names do not imply that every option of the Windows programs is implemented. A minimal build may omit them; check the component setup if an executable is missing.

### Open the settings panel

```sh
build/native/raven --run-process --execution=native \
  --desktop=wayland build/native/control.exe
```

Open a particular page by passing `System`, `Personalization`, `Apps` or `Raven` after `--`:

```sh
build/native/raven --run-process --execution=native \
  --desktop=wayland build/native/control.exe -- Apps
```

The Apps page reads the prefix's installed-program registrations. The Raven page stores tracing and compatibility options in that prefix's registry. Restart an application to pick up changed runtime options; an explicitly set environment variable takes precedence over its registry setting.

### Import registry settings

```sh
build/native/raven --run-process --execution=native \
  --stdio=inherit build/native/regedit.exe \
  -- /s 'Z:\path\to\settings.reg'
```

Use a Windows path for a guest program's file arguments. In this example, `Z:\path\to\settings.reg` refers to `/path/to/settings.reg` on Linux. Take a snapshot first if you need to undo an import.

### Install an MSI package

```sh
build/native/raven --run-process --execution=native \
  --desktop=wayland build/native/msiexec.exe \
  -- /i 'Z:\path\to\application.msi'
```

For a COM DLL that needs manual registration:

```sh
build/native/raven --run-process --execution=native \
  --stdio=inherit build/native/regsvr32.exe \
  -- 'C:\Program Files\App\component.dll'
```

Use the corresponding tool under `build/native/x86/` when registering a 32-bit DLL.

### Install application dependencies

Raven provides the integration for supported Windows features, not Microsoft's redistributable packages. Supply the package an application needs, such as a Visual C++ Redistributable or .NET Framework installer, and run it in the same prefix as the application, using the [normal installer command](/docs/get-started/first-application/#install-it).

For .NET Framework 3.5, the supplied DISM implementation accepts the full `dotnetfx35.exe` package or an extracted source directory:

```sh
build/native/raven --run-process --execution=native \
  --stdio=inherit build/native/dism.exe \
  -- /Online /Get-Features

build/native/raven --run-process --execution=native \
  --stdio=inherit build/native/dism.exe \
  -- /Online /Enable-Feature /FeatureName:NetFx3 \
  '/Source:Z:\path\to\dotnetfx35.exe'
```

The graphical feature prompt is available through `fondue.exe -- /enable-feature:NetFx3`. It asks you to select a local package when no source is configured. This feature support does not install .NET Framework 4.x automatically or guarantee that every managed application works.

## Snapshots

```sh
build/native/raven --snapshot-prefix before-update
build/native/raven --list-snapshots
```

A snapshot's name is a timestamp followed by your label. Unchanged files are shared with earlier snapshots through hard links, so taking one is quick and cheap.

## Restore

The most recent snapshot:

```sh
build/native/raven --restore-prefix
```

A specific one, by the name `--list-snapshots` prints:

```sh
build/native/raven --restore-prefix SNAPSHOT_NAME
```

Close the applications using the prefix first. Raven saves the state it replaces as a new snapshot, so a restore can be undone too.

## Automatic snapshots before installers

Raven attempts a snapshot before running a recognised installer and retains up to ten automatic snapshots. Recognition and snapshot creation can fail. A child installer may rely on the outer installer's checkpoint, if one was created. Take a manual snapshot before an installation you need to undo, check that the command succeeds and confirm its name with `--list-snapshots` before proceeding.

## Reproducing a problem

A new, empty prefix is the cleanest way to show a problem to someone else: it rules out anything other programs installed. It is a tool for that moment, not a requirement for everyday use.

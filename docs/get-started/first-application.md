---
title: "Your first application"
order: 2
description: "Run an installer and start the program it installs."
---
## Before you start

[Install Raven](/docs/get-started/installation/) first. The nightly build has everything a desktop program needs; a build from source needs [its components](/docs/contribute/building/#the-components) as well. The commands below write `build/native/raven`; with the nightly build, type `raven`.

Programs go into Raven's default prefix, `$HOME/.local/share/raven/default`, which Raven creates the first time it runs. You need nothing else: programs installed there see each other as they would on one Windows PC, and each keeps its own changes apart. [Why one prefix is enough](/docs/run-apps/prefixes/#why-one-prefix-is-enough) explains how Raven divides it between programs, and how to use a separate prefix if you ever want one.

## Install it

Run the vendor's installer the way you would on Windows:

```sh
build/native/raven --run-process --execution=native \
  --desktop=wayland /path/to/setup.exe
```

Raven attempts an automatic snapshot for recognised installers. Create a manual snapshot when you need a guaranteed checkpoint: run `build/native/raven --snapshot-prefix before-install` first, check that it succeeds and confirm the checkpoint with `build/native/raven --list-snapshots`. Installer detection and snapshot creation can fail; do not assume a [rollback point](/docs/run-apps/prefixes/) exists.

## Start it

The installed program is under `drive_c/Program Files` (or `Program Files (x86)` for 32-bit software) inside the prefix:

```sh
build/native/raven --run-process --execution=native \
  --desktop=wayland \
  "$HOME/.local/share/raven/default/drive_c/Program Files/App/app.exe"
```

The program runs until it ends, as on Windows. `--timeout-ms=N` gives a run a limit in milliseconds, which is useful in scripts.

## Start it from your desktop

Raven does not add installed programs to your desktop's menu yet. To start one from the menu, write a desktop entry for it, for example `~/.local/share/applications/app-raven.desktop`:

```ini
[Desktop Entry]
Type=Application
Name=App (Raven)
Exec=raven --run-process --execution=native --desktop=wayland "/home/you/.local/share/raven/default/drive_c/Program Files/App/app.exe"
```

Use the full path to `raven` if it is not on the path your desktop starts programs with.

## Console programs

Connect a command-line tool to your terminal with `--stdio=inherit`:

```sh
build/native/raven --run-process --execution=native \
  --stdio=inherit /path/to/program.exe
```

## Pass arguments

Everything after `--` goes to the program:

```sh
build/native/raven --run-process --execution=native \
  --stdio=inherit /path/to/program.exe -- --version
```

The options before the program may come in any order. The [command-line reference](/docs/reference/command-line/) lists them all.

## If it does not work

Keep the terminal output and see [troubleshooting](/docs/run-apps/troubleshooting/). A report with the application version and the exact command is the quickest to fix.

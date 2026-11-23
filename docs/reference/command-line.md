---
title: "Command-line reference"
order: 1
description: "The launcher, the inspection modes, the prefix commands and the installed-program commands."
---
The examples run from the source folder with Raven built in `build/native/raven`.

## Run a program

```text
raven --run-process --execution=native [--timeout-ms=N] [--desktop=wayland|x11] [--stdio=inherit] [--elevated] program.exe [library.dll ...] [-- argument ...]
```

| Option | Meaning |
| --- | --- |
| `--run-process` | Start a Windows process |
| `--execution=native` | Run its code directly on the CPU |
| `--timeout-ms=N` | A limit for the run, 1 to 86400000 ms, or `none`; without it the program runs until it ends |
| `--desktop=wayland` | Show its windows on your Wayland desktop; `--desktop=x11` uses the experimental X11 desktop |
| `--stdio=inherit` | Connect it to your terminal |
| `--elevated` | Start it elevated, as after a User Account Control prompt |
| `library.dll` | Extra libraries to load with the program |
| `--` | Everything after it goes to the program |

The options come in the order above. Quote paths with spaces:

```sh
build/native/raven --run-process --execution=native \
  --desktop=wayland --stdio=inherit \
  "/path/to/My App.exe" -- "argument with spaces"
```

## Inspect an executable

```sh
build/native/raven --inspect program.exe
build/native/raven --inspect-imports program.exe
build/native/raven --inspect-exports library.dll
build/native/raven --inspect-delay-imports program.exe
build/native/raven --inspect-resources program.exe
```

They print the headers, the imported and exported functions, the delay-loaded libraries and the resources of a PE file. `--inspect-imports` is the quickest way to see what a program needs.

## Loader modes

```text
raven --map-image program.exe [base-address]
raven --dump-image program.exe [base-address]
raven --bind-imports program.exe library.dll ...
raven --run-entry --execution=native program.exe
raven --run-modules --execution=native program.exe library.dll ...
```

These lower-level modes are for working on Raven itself; applications use `--run-process`.

## Snapshots

```text
raven --snapshot-prefix [label]
raven --list-snapshots
raven --restore-prefix [snapshot-name]
```

They act on the prefix in `RAVEN_PREFIX`, or the default one. Without a name, `--restore-prefix` restores the newest snapshot. See [prefixes and snapshots](/docs/run-apps/prefixes/).

## Installed programs

```text
raven --list-apps
raven --discard-layer program
```

`--list-apps` prints the programs installations recorded in the prefix. `--discard-layer` throws away what one of them changed outside what it owns. See [Installers and runtimes](/docs/run-apps/installers/#remove-a-program).

The options ending in `-fd=`, `--grant-read=`, `--grant-write=`, `--grant-program=`, `--parent-program=`, `--parent-identity=` and `--noninteractive` are passed by Raven to the processes it starts for a program; they are not meant to be typed. To let a program reach your files, use `sandbox.conf` or the file dialog (see [Sandbox and layers](/docs/how-it-works/sandbox-and-layers/)).

## Settings and installation tools

The desktop and installer components provide `control.exe`, `regedit.exe`, `msiexec.exe`, `regsvr32.exe`, `dism.exe` and `fondue.exe`. Launch them through `--run-process` in the prefix they should manage; their arguments follow `--`, just like any other Windows program.

The [built-in tools guide](/docs/run-apps/prefixes/#built-in-tools) covers their purpose and launch commands, including .NET Framework 3.5 feature installation from a local package.

## Environment

The variables a run usually needs. [Environment variables](/docs/reference/environment-variables/) lists every variable Raven reads.

| Variable | Role |
| --- | --- |
| `RAVEN_PREFIX` | Another prefix to use instead of the default `$HOME/.local/share/raven/default`; optional |
| `RAVEN_TIMEOUT_MS` | A limit, in milliseconds or `none`, for every run that names none with `--timeout-ms`; unset by default |
| `HOME` | Where the default prefix lives |
| `WAYLAND_DISPLAY` | Your Wayland session |
| `XDG_RUNTIME_DIR` | Your session's runtime folder |
| `RAVEN_TESTDATA_DIR` | Where tests keep generated and downloaded programs |

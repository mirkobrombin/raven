---
title: "Troubleshooting"
order: 9
description: "Find your problem by what you see: the message in the terminal, a missing window, files the program cannot open, no sound, a black or slow game, a broken prefix. What it means, how to check, and what to do."
covers: ["native/nt/providers.cpp", "native/pe/module_set.cpp", "native/nt/seh.cpp", "native/nt/sandbox.cpp", "native/cpu/native_cpu.cpp"]
---
Start from what you see. Raven writes its own messages to the terminal, each starting with `raven:`, so run the program from a terminal when something goes wrong and keep what it prints.

| You see | Go to |
| --- | --- |
| `raven: unimplemented native API ...` | [A function is missing](#a-function-is-missing) |
| `raven: missing PE module: ...` or `raven: missing PE export: ...` | [A library or function cannot be found](#a-library-or-function-cannot-be-found) |
| `raven: unhandled exception ...` or `raven: fail fast exception ...` | [The program crashes](#the-program-crashes) |
| No window | [No window appears](#no-window-appears) |
| "File not found", an empty folder, a file that does not save | [The program cannot see your files](#the-program-cannot-see-your-files) |
| Silence | [No sound](#no-sound) |
| A black window, or a slow game | [Black window or slow graphics](#black-window-or-slow-graphics) |
| The program ends after a while by itself | [The program closes after a fixed time](#the-program-closes-after-a-fixed-time) |
| A prefix that worked and does not any more | [A prefix broke after an installation](#a-prefix-broke-after-an-installation) |

## A function is missing

```text
raven: unimplemented native API SetSomethingW
```

The program called a Windows function Raven knows by name but does not answer yet. This is not something you can fix by settings: the function needs to be written. [Open an issue](https://github.com/mirkobrombin/raven/issues) with the program, its version and this line; it tells exactly what to implement. [Adding a function](/docs/contribute/adding-code/) explains where it would go, if you want to write it.

## A library or function cannot be found

```text
raven: missing PE module: example.dll (all unresolved: example.dll!Open example.dll!Close)
```

The program imports a library Raven does not have and the program did not bring, or a function of it that does not exist. The message lists every import that could not be resolved, the first one first. Check what the program needs:

```sh
build/native/raven --inspect-imports /path/to/program.exe
```

- A library of a **runtime the program expects to be installed**, such as `msvcp140.dll`, `d3dx9_43.dll` or `xinput1_3.dll`: install that runtime first, as on Windows; see [Installers and runtimes](/docs/run-apps/installers/#runtimes).
- A library that **should be beside the program**: the installer did not finish, or the program was copied without it.
- A **Windows system library**: report it as for a missing function.

## The program crashes

```text
raven: unhandled exception c0000005 at 7ff612341234 (program.exe+1234)
```

The program raised an exception nothing handled: an access violation (`c0000005`) or another error of its own. The module and offset tell where. `raven: fail fast exception ...` is a program that stopped itself on purpose, often because a call it made failed; the line names the codes it saw.

A crash is usually the result of an earlier answer the program did not expect. `RAVEN_TRACE_API=1` prints every call Raven answers (`RAVEN_TRACE_X86=1` for a 32-bit program), and the last ones before the crash are the lead; `RAVEN_TRACE_EXCEPTIONS=1` prints each exception as it is raised, with the code addresses on its stack. [Environment variables](/docs/reference/environment-variables/#diagnostics) lists the other traces. Report the crash with the lines Raven printed.

## The program closes after a fixed time

A run ends on its own only when a limit was given. Check the command for `--timeout-ms` and the environment for `RAVEN_TIMEOUT_MS`, which gives every run a limit; Raven's test suite sets it to five seconds.

## No window appears

Check that the command has `--desktop=wayland` and that you run it from your desktop session:

```sh
printf '%s\n' "$WAYLAND_DISPLAY" "$XDG_RUNTIME_DIR"
```

If both are set, try one of the Direct3D test programs from the build to tell a graphics setup problem from a problem in the application.

## The file is not recognised

Some download pages save an HTML page under an `.exe` name. Check the file with:

```sh
build/native/raven --inspect /path/to/program.exe
```

and download it again from the vendor if it is not a PE file.

## The installer finishes but the program does not start

Start the installed program in the prefix you installed it into: the default one, or the one `RAVEN_PREFIX` named during the installation. `build/native/raven --inspect-imports` shows the libraries and functions it needs; the first missing one Raven reports is the thing to mention in a bug report. Check the [compatibility page](/docs/run-apps/compatibility/) for the same version.

## Text is missing or wrong

Note which program, window and text. If you added or moved fonts on the host after creating the prefix, a fresh prefix picks up the current ones.

## A prefix broke after an installation

Close its programs and list the available snapshots. If a checkpoint from before the installation exists, restore it by name. Automatic installer snapshots are attempted, so a checkpoint may be missing:

```sh
build/native/raven --list-snapshots
build/native/raven --restore-prefix SNAPSHOT_NAME
```

## A download fails while configuring

The build checks every pinned download against its hash. A failure usually means no network or an upstream file that changed; the error shows the address and the hash it expected.

## Report a problem

[Open an issue](https://github.com/mirkobrombin/raven/issues) with your Raven revision, distribution, kernel, graphics driver, the application and its version, the exact command, and the terminal output. For a window or drawing problem, add a screenshot.

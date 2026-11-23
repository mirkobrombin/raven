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

## No window appears

**On Wayland**, check that the command has `--desktop=wayland` and that you run it from your desktop session:

```sh
printf '%s\n' "$WAYLAND_DISPLAY" "$XDG_RUNTIME_DIR"
```

Both must be set. `cannot connect native Wayland presentation` means Raven reached no compositor there. `Wayland compositor lacks required presentation protocols` means your compositor lacks one of the protocols Raven needs: the compositor, shared memory and the XDG shell.

**On X11**, use `--desktop=x11` and check that `DISPLAY` is set. The X11 desktop is experimental.

Some programs show nothing until they finish loading, or start minimised to the tray. If the program is still running (it has not returned to the prompt) wait, and check the tray.

## The program cannot see your files

A program sees only its own folder, the files you name on its command line, and what you choose in its file dialogs; everything else on your Linux system is refused, and the refusal is written to `sandbox.log` in the prefix:

```sh
tail ~/.local/share/raven/default/sandbox.log
```

Each line has the time, the program, what it tried and the path. To give a program a folder for good, add it in the control panel or in `sandbox.conf` in the prefix:

```text
read /home/you/Music
write /home/you/Documents/Projects
```

`read` and `write` apply to every program of the prefix; `app-read` and `app-write` to one program and the programs it starts. Granted paths appear under `Z:` at their Linux spelling. See [Sandbox and layers](/docs/how-it-works/sandbox-and-layers/).

## No sound

Raven plays through your sound server with the PulseAudio protocol. Check that one is running and answers:

```sh
pactl info
```

With PipeWire, its PulseAudio service (`pipewire-pulse`) must be running. Without a sound server, programs run silently and keep their timing. `RAVEN_AUDIO=null` does the same on purpose.

## Black window or slow graphics

Direct3D and Vulkan programs need a working Vulkan driver on your system:

```sh
vulkaninfo --summary
```

It should list your graphics card. If it lists only `llvmpipe`, Vulkan runs on the processor: programs work, but games are slow. Install your card's Vulkan driver (Mesa's `mesa-vulkan-drivers`, or your vendor's).

With a build from source, Direct3D also needs DXVK and vkd3d-proton configured; see [Graphics](/docs/run-apps/graphics/). The nightly build has them.

## The program runs, but slowly

Raven is fastest on Linux 5.11 or later, where the program's system calls reach Raven directly. On an older kernel, or with `RAVEN_PTRACE=1` set, every call goes through a debugger and programs are much slower. Check your kernel with `uname -r`.

## The program closes after a fixed time

A run ends on its own only when a limit was given. Check the command for `--timeout-ms` and the environment for `RAVEN_TIMEOUT_MS`, which gives every run a limit; Raven's test suite sets it to five seconds.

## The file is not recognised

Some download pages save an HTML page under an `.exe` name. Check the file with:

```sh
build/native/raven --inspect /path/to/program.exe
```

and download it again from the vendor if it is not a PE file.

## Text is missing or wrong

Note which program, window and text. If you added or moved fonts on your system after creating the prefix, a fresh prefix picks up the current ones.

## A prefix broke after an installation

Close its programs and list the available snapshots. Raven takes one before each installer it recognises; restore the one from before the installation:

```sh
build/native/raven --list-snapshots
build/native/raven --restore-prefix SNAPSHOT_NAME
```

To undo only what one program changed, discard its layer instead; see [Installers and runtimes](/docs/run-apps/installers/#remove-a-program).

## A download fails while configuring

The build checks every pinned download against its hash. A failure usually means no network or an upstream file that changed; the error shows the address and the hash it expected.

## Report a problem

[Open an issue](https://github.com/mirkobrombin/raven/issues) with:

- the Raven revision (`SOURCE.txt` of the nightly build, or `git rev-parse HEAD`), your distribution, kernel and graphics driver;
- the program and its version, and where it comes from;
- the exact command, and everything Raven printed;
- for a window or drawing problem, a screenshot.

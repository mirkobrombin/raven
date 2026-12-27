---
title: "Environment variables"
order: 2
description: "Every variable Raven reads: where programs run, how they run, and what Raven reports while they do."
covers: ["native/main.cpp", "native/launcher.cpp", "native/nt/providers.cpp", "native/nt/threads.cpp", "native/nt/system_api.cpp", "native/nt/registry_api.cpp", "native/nt/confine.cpp"]
---
Raven needs no variable to run a program. The ones on this page change where a program runs, how Raven runs it, or what Raven reports while it does. Variables that tune the execution engine exist mostly to compare two ways of doing the same thing; their defaults are the ones Raven is tested with.

> [!TIP]
> A program started by another one inherits the same environment, so a variable set on the command line also reaches the installers, helpers and child processes the first program starts.

## Where and how a program runs

| Variable | Effect |
| --- | --- |
| `RAVEN_PREFIX` | The prefix to use instead of the default `$HOME/.local/share/raven/default`. See [Prefixes](/docs/run-apps/prefixes/). |
| `RAVEN_TIMEOUT_MS` | A time limit, in milliseconds or `none`, for every run that names none with `--timeout-ms`. Unset, a program runs until it ends. |
| `RAVEN_APP_ID` | The application ID the desktop groups the program's windows under and finds its icon by. Without it every program is `raven.native`. |
| `RAVEN_GUEST_<NAME>` | Reaches the program as the variable `<NAME>`: `RAVEN_GUEST_LANG=it` gives the program `LANG=it`. A program gets the environment of a Windows session (`USERPROFILE`, `TEMP`, `Path` and the rest), not your Linux environment: this is the only way to add to it. |
| `RAVEN_GUEST_PATH` | The search path, in Windows form, for programs started with no environment of their own. |
| `RAVEN_THEME` | `classic` draws windows and controls without the visual styles. |
| `RAVEN_AUDIO` | `null` plays nothing: programs see a working audio device whose sound goes nowhere. |
| `RAVEN_COMMIT_LIMIT_MB` | How much memory a program may commit, in MiB. Empty or `0` leaves the limit to Linux. Large programs, browser engines among them, need more than the default. |
| `RAVEN_SLICE_MS` | The length of a time slice, in milliseconds, when one thread runs at a time (5 by default, `0` turns slicing off). Threads that run in parallel have no slice. |
| `RAVEN_CONTINUE_UNIMPLEMENTED` | A call to a function Raven does not have fails with `ERROR_CALL_NOT_IMPLEMENTED` instead of stopping the program. |
| `RAVEN_SURVEY_MISSING` | Reports each missing function once and fails it, so one run lists every function a program reaches. |
| `RAVEN_NO_SNAPSHOT` | Runs an installer without taking the snapshot of the prefix Raven keeps before each installation. |
| `RAVEN_NO_CONFINE` | `1` runs without the Landlock confinement. The rest of the sandbox stays. Use it only to find out whether the confinement is what stops a program. |
| `RAVEN_NO_ROOT_DOWNLOAD` | Checks code signatures against the certificate roots Raven already has, without downloading missing ones. |

Programs can set some of these themselves, through the control panel: the `RAVEN_TRACE_*` variables, `RAVEN_CONTINUE_UNIMPLEMENTED`, `RAVEN_SLICE_MS` and `RAVEN_COMMIT_LIMIT_MB`, stored under the program's environment in the registry. A variable that names a folder or a prefix is never taken from there: it would hand the program a way out of the sandbox.

## Libraries

| Variable | Effect |
| --- | --- |
| `RAVEN_D3D_DIRECTORY` | Folders, separated by colons, to take the Direct3D libraries (DXVK, vkd3d-proton, DXGI) from instead of the ones Raven provides. |
| `RAVEN_OPENGL_DIRECTORY` | A folder with a Windows build of `opengl32.dll` and its companions, used instead of Raven's OpenGL bridge. |
| `RAVEN_NATIVE_OPENGL` | `0` turns the OpenGL bridge off; `1` keeps it on even when `RAVEN_OPENGL_DIRECTORY` is set. |
| `RAVEN_PREFER_LOCAL_DLLS` | `1` lets a program's own copies of the libraries Windows allows it to replace win over Raven's. |

## The execution engine

These choose between two ways Raven can do the same thing. The defaults are the faster, tested ones; the alternatives remain for comparison and for finding which part a problem comes from.

| Variable | Effect |
| --- | --- |
| `RAVEN_PARALLEL` / `RAVEN_SERIAL` | A program's threads run in parallel, each on its own host thread, unless `RAVEN_SERIAL` is set or the process may use one processor only. |
| `RAVEN_PARALLEL_PROGRAM` | Runs only the named program's threads in parallel; each program it starts decides again. |
| `RAVEN_PTRACE` | Drives the program with `ptrace` instead of the agent Raven places inside it. See [Execution](/docs/how-it-works/execution/). |
| `RAVEN_SECCOMP` | For 64-bit programs, catches system calls with a seccomp filter under `ptrace` instead of the agent. |
| `RAVEN_TRAPPED_CALLS` | Answers every call with a breakpoint stop instead of the call stubs threads wait in. |
| `RAVEN_COROUTINE_HOST` | Serves every guest thread from one host thread that switches between them. |
| `RAVEN_NTSYNC` | `0` keeps waitable objects in Raven's own table instead of the kernel's `/dev/ntsync`. |
| `RAVEN_POLLED_WAITS` | Waits inside the runtime by polling, instead of blocking the waiting thread's own host thread. |
| `RAVEN_GUEST_EVENTS` | `0` leaves every event set and reset to the runtime, instead of letting the program's threads do it themselves. |
| `RAVEN_DIRECT_DRAWING` | Makes a program wait for each line, text and transfer it draws, instead of drawing them on the host thread while the program goes on. |
| `RAVEN_GUEST_HEAP` | Uses a heap inside 32-bit programs instead of the runtime's. Off by default. |
| `RAVEN_NO_GUEST_PATHS` | Answers in the runtime the calls the program otherwise answers inside itself, for comparing the two. |
| `RAVEN_VULKAN_INPROCESS` | `1` loads the Vulkan driver inside a 64-bit program, so its graphics calls do not cross to the runtime. Experimental. |
| `RAVEN_WARM` | `0` starts the runtime from scratch every time instead of reusing one kept ready by the previous start. |
| `RAVEN_WARM_SECONDS` | How long, in seconds, a runtime kept ready waits for the next start (10 by default). |

## Diagnostics

Each of these adds lines to the program's error output. `RAVEN_TRACE_FILE=path` sends the output of every process, children included, to `path.<pid>` instead.

### Calls

| Variable | What it reports |
| --- | --- |
| `RAVEN_TRACE_API` | Every call the runtime answers (`1`), or only the calls named in a comma-separated list. |
| `RAVEN_TRACE_API_ON` | A file name: while the file exists every call is traced. |
| `RAVEN_TRACE_PROGRAM` | Limits `RAVEN_TRACE_API` to the program of that name. |
| `RAVEN_TRACE_ARGS` | Shows more arguments than the four in registers, where the call's arguments are known. |
| `RAVEN_TRACE_STRINGS` | Shows the text that arguments point at. |
| `RAVEN_TRACE_X86` | The calls of 32-bit programs; `2` also shows the text arguments point at. |
| `RAVEN_TRACE_X86_THREADS` | Prefixes each 32-bit call with its thread. |
| `RAVEN_TRACE_DEBUG` | The messages a program sends to a debugger with `OutputDebugString`. Raven plays the debugger. |
| `RAVEN_LIST_SERVED` | A file name: writes every system function the runtime answers, one `LIBRARY!NAME` per line, and ends the run. The [API reference](/docs/reference/api/) is made from it. |

### Faults and exceptions

| Variable | What it reports |
| --- | --- |
| `RAVEN_TRACE_EXCEPTIONS` | Every exception as it is raised, before any handler sees it, with the code addresses on its stack; also who ends a process with a failure. |
| `RAVEN_TRACE_FAULT` | Each processor fault as it is handed to the program, with the module it happened in. |
| `RAVEN_TRACE_SEH` | How structured exception handling walks the stack and which handler it calls. |
| `RAVEN_TRACE_STACK` | The stack of a breakpoint that is no function of a library. |
| `RAVEN_BACKTRACE` | The registers and stack of an exception nothing handles, and where in the runtime a fault of the runtime itself happened. |

### Threads and waits

| Variable | What it reports |
| --- | --- |
| `RAVEN_TRACE_WAITS` | Whether waits use `/dev/ntsync`, and what each wait for several objects is given. |
| `RAVEN_TRACE_TIMEOUTS` | Waits that end by their time-out, from that many milliseconds on. |
| `RAVEN_TRACE_SHARED` | Each set and take of an event shared with another process. |
| `RAVEN_TRACE_GUEST_EVENTS` | How many event sets and resets the program made itself. |
| `RAVEN_DUMP_THREADS_ON` | A file name: whenever it is touched, every process lists its threads, their state and the wait each is in. |

### Files, memory and objects

| Variable | What it reports |
| --- | --- |
| `RAVEN_TRACE_PATHS` | How many times folders were checked while paths were resolved. |
| `RAVEN_TRACE_IO` | Each file read. |
| `RAVEN_TRACE_MEMORY` | Every virtual memory request, with its arguments and the status it got. |
| `RAVEN_TRACE_HANDLES` | Each handle as it is made, and the call that made it. |
| `RAVEN_TRACE_NAMED` | Each named object a process opens or creates, and the file that holds it. |
| `RAVEN_TRACE_CONFINE` | That the Landlock confinement took effect, and how many threads were already running outside it. |

### Windows, input and graphics

| Variable | What it reports |
| --- | --- |
| `RAVEN_TRACE_MSG` | Window messages, and what each retrieval of the queue returns. |
| `RAVEN_TRACE_PAINT` | Painting and invalidation. |
| `RAVEN_TRACE_ACTIVATION` | The active window, and what `GetForegroundWindow` answers. |
| `RAVEN_TRACE_KEYS` | Keyboard input as it arrives from the desktop. |
| `RAVEN_TRACE_TIME` | Pointer events stamped as the desktop hands them over. |
| `RAVEN_TRACE_CURSOR`, `RAVEN_TRACE_NC`, `RAVEN_TRACE_TIMERS` | Cursors, window frames and timers. |
| `RAVEN_DUMP_WINDOWS` | Lists the windows once, after nine seconds or the number of seconds given. |
| `RAVEN_DUMP_WINDOWS_ON` | A file name: whenever it is touched, every process lists its windows. |
| `RAVEN_TRACE_PRESENT` | Why a swap chain was refused. |
| `RAVEN_TRACE_FPS` | Frames presented per second. |
| `RAVEN_TRACE_DWRITE` | Fonts DirectWrite looks for and finds. |
| `RAVEN_DUMP_HLSL` | A folder: shaders that fail to compile are written there with their macros. |
| `RAVEN_TRACE_X11` | The X11 desktop's requests and events. |

### Network and security

| Variable | What it reports |
| --- | --- |
| `RAVEN_TRACE_SOCKETS` | Socket calls. |
| `RAVEN_TRACE_WININET` | WinINet requests. |
| `RAVEN_TRACE_SCHANNEL` | TLS handshakes. |
| `RAVEN_TRACE_BCRYPT` | Cryptography calls. |
| `RAVEN_TRACE_AUTHENTICODE` | What a code signature check found, and the time the signature was judged at. |

### Performance

| Variable | What it reports |
| --- | --- |
| `RAVEN_CYCLES` | Every that many seconds, what calls cost in processor cycles: crossing to the runtime, waiting for it, being served and going back. |
| `RAVEN_PROFILE` | `1`: at the end, how many times each function was called and how long the runtime spent on it, and how long the program ran between calls. A number above 1 prints the same every that many seconds. `RAVEN_PROFILE_ROWS` sets how many rows. |
| `RAVEN_SAMPLE_GUEST` | Every five seconds, where the program spent its running time, by module and 256-byte block. A program name in place of `1` samples only that program. |

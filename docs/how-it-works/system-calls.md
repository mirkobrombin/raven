---
title: "How calls are answered"
order: 2
description: "What happens when a Windows program calls CreateFileW or CreateWindowExW: the libraries Raven gives it, the three ways a call reaches an answer, and what a missing function does."
covers: ["native/nt/providers.cpp", "native/nt/system_exports.h", "native/nt/system_exports.cpp", "native/cpu/gates.S", "native/cpu/served_stub.h", "native/cpu/preludes.S", "native/guest"]
---
A Windows program does not talk to the kernel directly. It calls functions in system libraries, `kernel32.dll`, `user32.dll`, `gdi32.dll` and a few hundred more, and those libraries do the work. Raven gives the program those libraries in two forms.

## Libraries the runtime answers

For each Windows system library a program may import, the runtime builds a library in the guest's memory with the same name and the same exports, by name and by number. Its functions hold no implementation. Each one is a short stub that hands the call to the runtime, which reads the arguments from the guest's registers and stack, does the work on the Linux side, and writes the result back where the calling convention expects it.

The names come from Windows' own export lists, kept in `native/nt/system_exports.inc`, so a program that looks a function up with `GetProcAddress` finds what it would find on Windows. A number with no known name still gets an export, so a program that imports by number still loads; calling it names the number.

## Raven's own libraries

Some libraries are better written as real Windows code than answered from outside: they call one another heavily, keep their state in the program's memory, or are themselves built on other system libraries. Raven builds those from its own C sources in `native/guest/`, with a Windows compiler, and loads them into the program like any other DLL. Rich Edit (`riched20.dll`), Direct2D (`d2d1.dll`), DirectWrite, the common controls, the shell, OLE Automation, the C runtime and the Windows Runtime classes are among them.

These libraries call the runtime through the same system functions any program uses. A program cannot tell the two kinds apart.

## Three ways a call is answered

A call to a function the runtime answers takes one of three paths.

**A breakpoint.** The stub ends in a breakpoint instruction. The thread stops, the agent hands the stop to the runtime (see [Execution](/docs/how-it-works/execution/)), the runtime recognises the address as a function and serves it. This always works, and it costs a signal and a wake-up.

**A served stub.** When a program's threads run in parallel, the stub instead writes its arguments into a block of memory the thread shares with the runtime, publishes which function it is, and spins until the answer appears there (`native/cpu/gates.S`). The thread's own host thread, which waits on that block, serves the call and writes the answer. No signal is involved. If no answer comes after a thousand rounds the stub falls back to its breakpoint, so a long call never keeps a processor busy.

**A prelude.** Some calls need nothing the program cannot already see. `GetTickCount`, reading a window's style, a system metric or a locale setting: the runtime publishes the data in memory the guest can read, and a short routine in the guest answers from it without leaving the program (`native/cpu/preludes.S`). Whatever a prelude cannot answer goes on to the breakpoint, with the registers as the caller left them.

## Inside the runtime

The runtime looks a function up in a registry of handlers by name, then asks a chain of dispatchers, each responsible for a part of the system: the environment, modules, resources, memory, objects, the heap, the desktop and windows, and Vulkan. The first that knows the name serves the call.

## A function nothing answers

When a program calls a function no part of Raven answers, Raven stops the program and names the function:

```text
raven: unimplemented native API <FunctionName>
```

A missing function never returns an invented result: a program that went on with a wrong answer would fail later, somewhere unrelated, and much harder to trace.

Two variables change this for diagnosis. `RAVEN_CONTINUE_UNIMPLEMENTED` makes such a call fail with `ERROR_CALL_NOT_IMPLEMENTED` and lets the program decide; `RAVEN_SURVEY_MISSING` does the same and lists each missing function once, so one run shows everything a program reaches.

The [API reference](/docs/reference/api/) lists, for each library, the functions Raven answers.

## Libraries a program ships

Some programs ship their own copy of a system library beside their executable: graphics wrappers such as DXVK or ReShade ship `d3d9.dll` or `dxgi.dll`, mod loaders ship `version.dll` or `winmm.dll`. For those, as on Windows, the program's copy loads instead of Raven's. Core libraries such as `kernel32.dll` and `ntdll.dll` are always Raven's. `RAVEN_PREFER_LOCAL_DLLS=1` lets a program's copy win for any library outside that core.

## Where to read

| File | What it holds |
| --- | --- |
| `native/nt/providers.cpp` | Building the libraries the runtime answers, and serving each call |
| `native/nt/system_exports.inc`, `system_exports.cpp` | The export names and numbers of every system library |
| `native/cpu/gates.S`, `served_stub.h` | Served stubs and the block they share with the runtime |
| `native/cpu/preludes.S` | Calls answered inside the program |
| `native/guest/` | Raven's own libraries, one folder each |

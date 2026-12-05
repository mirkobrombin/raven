---
title: "Debug your application on Raven"
order: 3
description: "When your Windows application misbehaves on Raven: what it needs, what it calls, where it fails, and what to put in a report so it gets fixed."
covers: ["native/main.cpp", "native/nt/api.cpp", "native/nt/seh.cpp", "native/nt/providers.cpp"]
---
You know your application; Raven knows what your application asked of Windows. This page puts the two together, from the cheapest check to the most detailed one.

Run every step from a terminal, in a prefix of its own so nothing else installed changes the result:

```sh
export RAVEN_PREFIX=~/raven-test/myapp
```

## 1. What it needs

```sh
build/native/raven --inspect-imports MyApp.exe
build/native/raven --inspect-delay-imports MyApp.exe
```

These list every library and function your executable imports, the delayed ones too. A library that is neither yours nor a Windows system library is a runtime your installer must bring, such as the Visual C++ runtime. The [API reference](/docs/reference/api/) lists, for each system library, the functions Raven answers; a function your program imports that is not there will stop it with `raven: unimplemented native API` when it is called.

## 2. Where it stops

Run it and read what Raven prints. Every line of Raven's own starts with `raven:`; [Troubleshooting](/docs/run-apps/troubleshooting/) explains each kind. The ones that matter most to a developer:

| Line | Means |
| --- | --- |
| `raven: unimplemented native API Name` | Your program called a function Raven does not answer yet |
| `raven: missing PE module: ...` | A library could not be found; the message lists every unresolved import |
| `raven: unhandled exception CODE at ADDRESS (module+offset)` | An exception nothing caught, and where |
| `raven: fail fast exception CODE from ...` | Your program, or a library it uses, stopped itself |

The `module+offset` is an offset in your own build: with your symbols, it is a line of your code.

## 3. What it called

```sh
RAVEN_TRACE_API=1 build/native/raven --run-process --execution=native MyApp.exe 2> calls.txt
```

`RAVEN_TRACE_API=1` prints every call Raven answers as `api Name( arguments )`, with the module and offset that called it; for a 32-bit program use `RAVEN_TRACE_X86=1`. The output is long; read it backwards from the failure. Narrow it down:

- `RAVEN_TRACE_API=CreateFileW,ReadFile` traces only the functions named;
- `RAVEN_TRACE_STRINGS=1` shows the text the arguments point at, file names and registry keys among them;
- `RAVEN_TRACE_PROGRAM=MyApp.exe` traces only your program, not the helpers it starts;
- `RAVEN_TRACE_FILE=/tmp/trace` writes each process's lines to its own file, `trace.<pid>`, instead of the terminal.

The trace shows what your program asked, not what Raven answered: compare it with what your code expects at that point. A call that fails where your program does not expect it is the usual cause of a failure that shows up much later.

## 4. How it failed

| Variable | Shows |
| --- | --- |
| `RAVEN_TRACE_EXCEPTIONS=1` | Every exception as it is raised, with the code addresses on its stack, before any handler sees it |
| `RAVEN_TRACE_FAULT=1` | Each processor fault as it is handed to your program |
| `RAVEN_TRACE_SEH=1` | How the stack is walked for a handler, and which handler runs |
| `RAVEN_BACKTRACE=1` | Registers and stack of an exception nothing handles |
| `RAVEN_TRACE_DEBUG=1` | What your program writes with `OutputDebugString`: Raven plays the debugger |

`OutputDebugString` is often the quickest way in: a debug build of your application that logs through it shows its own view of what went wrong, next to Raven's.

[Environment variables](/docs/reference/environment-variables/#diagnostics) lists every trace, for threads and waits, files, the registry, windows, graphics and the network.

## 5. Report it

A report that can be acted on has:

- the Raven revision and how you got it (nightly or source);
- what your application does at that point, and what it should do;
- the command, and Raven's lines around the failure;
- the trace of the calls just before it, when you have one;
- if you can, a small program that does the same calls and fails the same way. It becomes the test that proves the fix, and it is the fastest way to one.

[Open an issue](https://github.com/mirkobrombin/raven/issues) with it.

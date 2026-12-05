---
title: "Execution"
order: 1
description: "How a Windows program's machine code runs directly on your processor, in a Linux process of its own, and how Raven gets control back when the program needs the system."
covers: ["native/cpu/native_cpu.cpp", "native/cpu/native_cpu.h", "native/cpu/agent.S", "native/cpu/agent.h", "native/cpu/agent_tasks.cpp", "native/cpu/bootstrap.S", "native/cpu/bootstrap_linux.c"]
---
Raven does not translate or interpret a program's code. The instructions in a Windows executable are x86 instructions, the same your processor runs for Linux programs, so Raven loads them into memory and lets the processor run them. What differs between Windows and Linux is not the processor but the system around it: how a program asks for memory, files, windows or threads. Raven's work is to answer those requests.

## Two processes

Every Windows program runs as two Linux processes:

- **The guest** holds the program: its executable, its libraries, its memory and its threads. It starts from a small bootstrap (`native/cpu/bootstrap.S`) with no C library of its own, so nothing of Linux sits in the address space where Windows code expects to find its own things.
- **The runtime** (`raven`) is the half that plays the Windows kernel and system libraries. It creates the guest, maps the program into it, and answers every request the program makes.

The two share memory for the data they exchange. The program's own code never calls Linux: only the short routines the runtime places in the guest may, for the few things it lets the guest do itself, such as setting an event.

A guest that needs Linux libraries in its own address space, such as a Vulkan driver loaded into the program, starts from a second bootstrap (`native/cpu/bootstrap_linux.c`) that brings the host's C library along. Windows code still runs on its own threads; a thread that calls into Linux code borrows a C library thread block for the length of that call.

## Getting control back: the agent

A program stops being able to run on its own in three cases: it makes a system call, it calls a breakpoint Raven placed at a system function, or its code faults. In each case Linux delivers a signal to the thread. Raven places a small piece of code in the guest, the **agent** (`native/cpu/agent.S`), that handles those signals:

1. The thread switches to its own alternate signal stack and runs the agent.
2. The agent writes the signal, its details and the interrupted registers into a block of memory the thread shares with the runtime, and tells the runtime.
3. It waits, spinning a little and then sleeping on a futex, while the runtime serves the request and edits the saved registers as the answer requires.
4. It returns through `rt_sigreturn`, and the thread resumes from the registers the runtime left.

System calls are caught with **Syscall User Dispatch**, a Linux feature (5.11 and later) that turns every system call made outside a chosen range of addresses into a `SIGSYS` signal. The chosen range is the agent's own code: the agent may talk to Linux, the program may not.

Because the agent runs in the guest, a stopped thread costs a signal and a wake-up, not a round trip through `ptrace`. The runtime still uses `ptrace` to set the guest up, and falls back to it on kernels without Syscall User Dispatch or when `RAVEN_PTRACE` is set.

## 32-bit programs

A 32-bit Windows program runs on a 64-bit processor the same way it runs on 64-bit Windows: in **compatibility mode**. Raven gives each thread a 32-bit code segment through the local descriptor table (`modify_ldt`) and keeps every address the program uses below 4 GiB. The program's code runs unchanged; its calls to the system go through the same agent and runtime as a 64-bit program's.

## Threads

Each Windows thread is a Linux task of the guest process, started and ended by the runtime, not a thread of any C library. On a machine with more than one processor, each guest thread also gets its own host thread in the runtime, so threads that call the system at the same time are served at the same time. See [Threads and waits](/docs/how-it-works/threads-and-waits/).

## Faults and exceptions

When a thread faults (an invalid access, a division by zero, a breakpoint the program set itself), the agent hands the fault to the runtime like any other signal. The runtime turns it into a Windows exception and runs the program's structured exception handling: it walks the stack with the program's unwind data and calls its handlers, as Windows does. Only an exception no handler takes ends the program, and Raven then names it, with the module and offset where it happened.

> [!TIP]
> `RAVEN_TRACE_EXCEPTIONS=1` names every exception as it is raised, and `RAVEN_BACKTRACE=1` shows the registers and the stack of the one that ends a program. See [Environment variables](/docs/reference/environment-variables/#faults-and-exceptions).

## Where to read

| File | What it holds |
| --- | --- |
| `native/cpu/native_cpu.cpp` | Creating the guest, its memory and threads, and serving its stops |
| `native/cpu/agent.S`, `agent.h` | The signal handler placed in the guest, and the layout of its block |
| `native/cpu/agent_tasks.cpp` | Threads handed to the agent instead of `ptrace` |
| `native/cpu/bootstrap.S`, `bootstrap_linux.c` | The two ways a guest starts |
| `native/nt/seh.cpp` | Structured exception handling for 64-bit programs |

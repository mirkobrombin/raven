---
title: "Threads and waits"
order: 3
description: "How a program's threads run in parallel, how the runtime serves several of them at once, and how Windows waits on events, mutexes and semaphores map onto Linux."
covers: ["native/nt/threads.cpp", "native/nt/threads.h", "native/nt/desktop_lock.h", "native/waits", "native/model", "native/nt/guest_events.cpp"]
---
A Windows program with eight threads expects eight threads to run at once, and to wait on events, mutexes and semaphores with the rules Windows gives them. Raven runs each thread on the processor directly and keeps those rules in a part of the runtime that is specified formally and checked on every change.

## One host thread for each guest thread

Each thread of a program is a Linux task of the guest process. On a machine with more than one processor, the runtime gives each of those tasks a host thread of its own, which serves the calls that task makes. Two threads that call the system at once are served at once, on two processors, as Windows would serve them.

With one processor, or with `RAVEN_SERIAL` set, the threads take turns instead: one runs at a time, and a thread that computes without calling the system is interrupted after a time slice (5 ms, `RAVEN_SLICE_MS`) so the others are not starved.

## The turn, and what is served beside it

Part of what the runtime keeps is shared by every thread: the table of windows, the loaded modules, the handle table. A call that changes such state takes **the turn**, which one host thread holds at a time. A call that only touches what its own thread owns, or state with a lock of its own, is served **beside the turn**, without waiting for it:

- waits on events, mutexes and semaphores, and setting them;
- reading and writing ordinary files, moving the file pointer, asking a file's size;
- the registry, which has its own lock;
- allocating, freeing and protecting memory;
- making and closing events, mutexes and semaphores.

Window and drawing calls go through the **desktop lock** (`native/nt/desktop_lock.h`). A call that only works on objects its thread names takes the lock shared, so several threads can draw into their own windows at once; one that changes the desktop as a whole takes it alone.

`RAVEN_CYCLES` reports, every few seconds, how long calls waited for the turn and for the desktop lock, and how many were served beside them.

## Waits

Windows has one model for waiting: a thread waits on one object or on a set of them, for any or for all, with or without a time-out, and may be woken early by an asynchronous procedure call. Events reset by hand or on their own, mutexes belong to the thread that took them and are abandoned when it ends, semaphores count.

Raven keeps those objects in `native/waits`, written in Rust. Whoever changes an object hands it, in the same step and under the table's lock, to the waits it now satisfies, oldest first, and wakes their threads; a waiting thread never polls. On kernels with `/dev/ntsync`, the Linux driver written for exactly these Windows semantics, the objects are kernel objects and the kernel does the handing over. Without it, Raven's own table does the same.

The behaviour is specified in TLA+ (`native/model/Waits.tla`, with `Address.tla` for `WaitOnAddress`, `Completion.tla` for completion ports and `Messages.tla` for message queues), and every change is checked in continuous integration against the specification with TLC, and against thread interleavings with loom.

### Events the program sets itself

Setting an event is among the most frequent calls a program makes. When the kernel objects come from `/dev/ntsync`, Raven gives the program's threads the descriptors of its events and lets a short routine in the guest set and reset them directly, without crossing to the runtime. `RAVEN_GUEST_EVENTS=0` sends every set back to the runtime.

## A program that stops answering

`RAVEN_DUMP_THREADS_ON=/path/to/file` names a file: whenever you touch it, every Raven process lists its threads, what each one waits for, since when, and in which function. A program that hangs shows there which thread waits for what.

## Where to read

| Path | What it holds |
| --- | --- |
| `native/nt/threads.cpp`, `threads.h` | Guest threads, host threads, the turn and time slices |
| `native/nt/desktop_lock.h` | The lock over windows and drawing |
| `native/waits/` | Waitable objects and waits, on `/dev/ntsync` or Raven's own table |
| `native/model/` | The TLA+ specifications the waits are checked against |
| `native/nt/guest_events.cpp` | Events the program sets without leaving the guest |

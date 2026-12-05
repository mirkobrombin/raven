---
title: "Run Windows applications"
description: "Install a Windows program with its own installer, run it, and keep it apart from the others."
applies: ["Linux x86_64", "64-bit and 32-bit programs"]
---
Raven runs a Windows program from its own installer, the one you would use on a PC. There is no virtual machine and no list of overrides to maintain: the program's code runs on your CPU and Raven answers every call it makes to the system.

## Where programs live

Programs are installed into a **prefix**: a Windows installation with its own `C:` drive and registry. Raven has a default one and uses it unless you say otherwise, so programs see each other as they would on one Windows machine, while each keeps its own changes in a layer of its own. Setting `RAVEN_PREFIX` to another directory is a choice, for a program you want fully apart: [why one prefix is enough](/docs/run-apps/prefixes/#why-one-prefix-is-enough) explains what Raven already keeps apart for you. [Prefixes and snapshots](/docs/run-apps/prefixes/) explains what a prefix holds, how snapshots and per-program layers work, and the tools that come with it.

## What a program can reach

A program sees none of your Linux files except the ones you hand it: its own folder, the host paths on its command line and what you choose in its file dialogs. Anything else it asks for is refused and written to the prefix's `sandbox.log`.

> [!TIP]
> Raven takes a snapshot of the prefix before every installer it recognises. `raven --restore-prefix` brings the newest one back.

## In this section

- [Prefixes and snapshots](/docs/run-apps/prefixes/): the prefix, its snapshots, layers and built-in tools.
- [Graphics and desktop](/docs/run-apps/graphics/): Wayland, the experimental X11 desktop, and Direct3D through Vulkan.
- [Application compatibility](/docs/run-apps/compatibility/): the applications tested so far, stage by stage.
- [Troubleshooting](/docs/run-apps/troubleshooting/): what to check when a program does not start, and how to report it.

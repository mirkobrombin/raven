---
title: "Port and ship Windows applications"
description: "Bring a Windows application to Linux through Raven, and keep it working as both change."
applies: ["Linux x86_64", "Application developers"]
---
This section is for people who make Windows software: an existing application you want your users to run on Linux, or a new one you write for Windows and want to reach Linux through Raven without a second code base.

> [!IMPORTANT]
> Raven is in early development. Linux x86_64 is the supported host; macOS is planned. Check the [compatibility results](/docs/run-apps/compatibility/) and test your own application before you tell users it works.

## What carries over unchanged

Raven runs the same binaries Windows runs, 64-bit and 32-bit, installed by the same installers:

| Area | Status in Raven |
| --- | --- |
| Installers | NSIS, Inno Setup and Windows Installer (MSI), with custom actions, rollback and elevation |
| Visual C++ runtimes | 2005 to 2022, x86 and x64 |
| .NET Framework | 4.8 from Microsoft's offline installer; 3.5 enabled from its package |
| Direct3D 8, 9 and 11 | Through DXVK, including 32-bit programs |
| Direct3D 12 | Through vkd3d-proton, including ray tracing |
| Side-by-side assemblies | Manifests, WinSxS and activation contexts |

## Test your application

1. [Build Raven](/docs/get-started/installation/). For a clean test, point `RAVEN_PREFIX` at a new, empty directory, so nothing else installed affects the result.
2. Run your own installer in it, exactly as a user would, and start the program it installs.
3. If something fails, `raven --inspect-imports` lists the libraries and functions your program needs; the first missing one is the thing to report.

## In this section and nearby

| Page | What it covers |
| --- | --- |
| [Packaged apps, UWP and the Windows Runtime](/docs/port-and-ship/packaged-apps/) | MSIX packages, package identity, and the Windows Runtime classes Raven provides |
| [Debug your application on Raven](/docs/port-and-ship/debugging/) | What your application needs, what it calls and where it fails |
| [Test your application in CI](/docs/port-and-ship/testing-in-ci/) | Your Windows tests on Linux runners, windows included |
| [Installers and runtimes](/docs/run-apps/installers/) | How your installer runs, the runtimes it may install, and the programs tested through their installers |
| [Graphics](/docs/how-it-works/graphics/) | What your Direct3D, Vulkan or OpenGL calls become |
| [Command-line reference](/docs/reference/command-line/) | Running your program, inspecting its imports and exports |

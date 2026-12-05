---
title: "Benchmarks"
description: "Comparisons with Wine and Soda, the controlled ClassiCube results and reproduction commands."
---
Raven is compared here with Wine 11.0 and Soda 11.0-32-experimental, on the same machine and the same programs.

## The machine

| Component | Value |
| --- | --- |
| CPU | Intel Core i7-13700H (14 cores, 20 threads, up to 5.0 GHz); 8 logical CPUs available to the benchmark environment |
| Memory | 31 GiB |
| Kernel | Linux 7.3.5 |
| Userland | Ubuntu 26.04.1 LTS |
| Graphics | Mesa 26.0.8 lavapipe (software Vulkan), two rendering threads |
| Display | labwc 0.9.3, headless, one isolated instance per run |

These results describe this software Vulkan configuration. Hardware GPU performance has not been established by these benchmarks.

## How the runs were made

The charts show reported medians for the workloads below. The supplied CLI runner initialises reference prefixes and copies them for measured trials; the application runner performs an unmeasured warm-up. Other runners have their own prefix setup, so a single prefix rule does not describe the whole suite. A run that did not finish is shown as "did not run", never as zero.

These results were measured on 26 November 2026 with Raven at commit `b672366d`. Process start-up and the two application windows were measured again the same day at `c8ec8591`, which fixes how a new thread first gets its turn; the [downloadable data](/assets/benchmarks/benchmarks.json) names both binaries by SHA-256. Raven ran beside each of the other two runtimes, so its value is the median of all its verified samples from both sessions.

## Start-up, a database query and Direct3D 11

![Process completion time](/assets/benchmarks/benchmark-cli.svg)

A program that exits at once, a SQLite query over eight million rows, and a Direct3D 11 triangle checked pixel by pixel. Raven starts a process in 0.04 seconds, against 3.9 seconds for Wine 11 and 0.82 for Soda, and finishes the query in 1.5 seconds against 5.2 and 2.4. Raven's start-up is the median of 15 runs repeated afterwards on the same machine. The Soda Direct3D 11 run did not finish within its 600-second limit. SQLite measures the entire launched command, including process start-up; it does not isolate query computation time.

## Application windows

![Time until the main window appears](/assets/benchmarks/benchmark-apps.svg)

The time from launch to the main window of Notepad++ and of the ClassiCube launcher: 0.52 seconds for Notepad++ on Raven, against 0.89 for Wine 11 and 0.78 for Soda. The runner looks for the window about every 50 milliseconds, so it cannot tell apart times closer than that, such as Raven's ClassiCube launcher at 0.05 or 0.11 seconds.

## Direct3D 11 frame rate

![Direct3D 11 presentation rate](/assets/benchmarks/benchmark-frames.svg)

2,000 frames presented at 256 by 256 pixels: 2,587 frames per second on Raven, 1,876 on Wine 11 and 1,870 on Soda, the median of runs alternating the runtimes.

## ClassiCube

![ClassiCube frame rate](/assets/benchmarks/benchmark-games.svg)

Four rounds alternating Raven with each other runtime, so Raven has eight samples, all retained:

| Runtime | Median FPS | Samples (FPS) |
| --- | ---: | --- |
| Raven | 90.5 | 89, 94, 92, 90, 92, 90, 91, 89 |
| Wine 11.0 | 85.5 | 86, 86, 85, 85 |
| Soda 11.0-32 exp. | 85.0 | 87, 86, 84, 83 |

Raven uses its default execution mode. The controlled workload uses ClassiCube 1.3.8 built for Direct3D 11, seed 1, a 128 by 64 by 128 world, a 640 by 480 window and view distance 128. It counts frames during seconds 5 through 15 after world load.

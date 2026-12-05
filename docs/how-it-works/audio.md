---
title: "Audio"
order: 9
description: "How a program's sound reaches your speakers: one stream engine in the runtime, and WASAPI, XAudio2, DirectSound and WinMM built on it inside the program."
covers: ["native/nt/audio_engine.cpp", "native/nt/audio_engine.h", "native/nt/audio_service.cpp", "native/guest/raven-media", "native/guest/raven-xaudio2", "native/guest/raven-dsound", "native/guest/raven-winmm"]
---
Windows has four generations of audio interfaces, and programs use all of them: WinMM's wave functions from the 1990s, DirectSound, WASAPI and XAudio2. In Raven all four rest on one stream engine in the runtime, which talks to your sound server.

## The stream engine

A stream is a ring of audio frames in memory the program and the runtime both map, with a device behind it: for playback the program fills the ring and the device takes from it, for recording the other way round. The device is your sound server, through the PulseAudio protocol, which PipeWire also serves. Without a sound server, or with `RAVEN_AUDIO=null`, the device is a clock that plays to nowhere and records silence in real time, so programs keep their timing.

Because the ring is shared memory, writing audio costs the program no call to the runtime: only starting, stopping and the once-per-period wake-up cross over.

A stream takes integer samples of 8, 16, 24 or 32 bits, or 32-bit floats, with one to eight channels, so programs' formats reach the sound server unconverted.

## The interfaces on top

All four are Raven's own libraries, built from its sources and running inside the program:

| Interface | Library | What it does in Raven |
| --- | --- | --- |
| WinMM | `winmm.dll` | `waveOut` and `waveIn`, `PlaySound`, the mixer and multimedia timers |
| DirectSound | `dsound.dll` | Sound buffers, the primary buffer, notifications, 3D buffers and the listener, capture, all mixed in the library |
| WASAPI | `mmdevapi.dll` | One output and one input device, audio clients in shared mode, render and capture clients, session and stream volumes |
| XAudio2 2.9 | `xaudio2_9.dll` | Source, submix and mastering voices, filters, sends, effect chains with XAPOs, reverb and volume meter, X3DAudio |

WASAPI plays every format the stream engine takes in shared mode, without conversion; exclusive mode is refused, as on a device whose owner does not allow it.

XAudio2 mixes inside the program, as on Windows: its voices, their filters and effect chains run there, and the mastering voice hands the mix to a stream.

## Where to read

| Path | What it holds |
| --- | --- |
| `native/nt/audio_engine.cpp`, `audio_engine.h` | Streams and the sound server |
| `native/guest/raven-media/mmdevapi.c` | WASAPI |
| `native/guest/raven-xaudio2/` | XAudio2 and X3DAudio |
| `native/guest/raven-dsound/` | DirectSound |
| `native/guest/raven-winmm/` | WinMM |

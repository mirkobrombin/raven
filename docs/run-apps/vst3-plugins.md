---
title: "VST 3 plugins"
order: 4
description: "Use Windows VST 3 plugins in Linux music software: add a plugin, what the bridge does, how its editor appears in the host, and what is not supported yet."
covers: ["native/vst", "native/guest/raven-vsthost", "native/main.cpp", "scripts/provision-vst3.py"]
---
Raven runs Windows VST 3 plugins inside Linux hosts: digital audio workstations and other programs that load VST 3 plugins. The host sees an ordinary Linux plugin; behind it, the Windows plugin runs under Raven.

## Add a plugin

```sh
runtime/raven --add-vst /path/to/Plugin.vst3
```

This writes `~/.vst3/Plugin.vst3`, where Linux hosts look for plugins, and the host finds it on its next scan. A second argument names another folder. Run the command again if you move Raven.

A plugin that comes with an installer is installed with Raven first, like any program; the `.vst3` the installer put in the prefix's `drive_c` is the one to add, with the same `RAVEN_PREFIX` if you use one. The bridge remembers that prefix, and the plugin always runs in it.

The nightly bundle ships the bridge in `runtime/`. A build from source makes it when `-DRAVEN_VST3_SDK_DIRECTORY` names the output of `python3 scripts/provision-vst3.py --output components/vst3`.

## How it works

The bundle `--add-vst` writes holds a Linux plugin module (`Contents/x86_64-linux/Plugin.so`) and `Contents/Resources/raven-bridge.conf`, which names the Windows plugin, the `raven` command and the prefix.

When the host loads the module, it starts `raven-vsthost.exe` under Raven, which loads the Windows plugin. Every call the host makes, to the plugin's factory, its components, its controllers and its parameters, goes to the Windows side and waits for its answer; what the plugin tells the host in between comes back as notices.

**Audio does not travel as messages.** Each audio processor has a block of memory both sides share: the host's audio thread writes the input there and wakes the Windows side, which processes it in place and wakes it back. The host's audio thread watches for the block to come back for a short while before it sleeps, so most blocks are answered without waking a thread.

## The editor

A plugin's editor appears inside the host's own window, where the host asks for it:

- **X11 hosts** give a window, and Raven shows the editor inside it.
- **Wayland hosts** give a surface on a connection of their own. The bridge acts as a small Wayland compositor for Raven: the editor's window becomes a subsurface of the host's, showing Raven's pixels from the same shared memory, and the pointer and keyboard over it go back to the plugin.

## Not supported yet

- ARA, the extension some plugins use to read the host's tracks.
- VST 2 plugins (`.dll`): only VST 3 is bridged.

## Tests

The bridge is tested by a Linux test host that loads a bridged plugin, processes audio through it, and opens its editor on X11 and on Wayland (`native_vst_bridge`, `native_vst_editor`, `native_vst_wayland_editor`).

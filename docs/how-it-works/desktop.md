---
title: "Windows, input and drawing"
order: 6
description: "How a Windows program's windows become windows on your Wayland or X11 desktop: the window manager inside Raven, the frames it draws, GDI, visual styles, input, and windows shared between processes."
covers: ["native/desktop", "native/nt/desktop_lock.h"]
---
A Windows program does not draw a window on the screen. It asks `user32.dll` for windows, sends them messages, and paints into them with `gdi32.dll` or a graphics API. On Windows, the window manager inside the system does the rest. In Raven that window manager is part of the runtime (`native/desktop/`), and it shows the result on your Linux desktop.

## A window manager inside Raven

Raven keeps the whole Windows window model: every window with its class, styles, parent, owner and position; the message queues of each thread; focus, activation and capture; the Z order; timers, carets and hooks. A program asks `CreateWindowExW`, `SetWindowPos` or `GetMessageW`, and Raven answers from that model, as Windows would, including the order and the content of the messages it sends. A window is asked for the sizes it may take (`WM_GETMINMAXINFO`), and the compositor or window manager is told them, so dragging an edge stops where the program wants it to.

Only top-level windows reach your desktop:

- **A top-level window** becomes a Wayland toplevel surface (or an X11 window). Its title, icon and app ID go with it, so your desktop's taskbar shows it as it would any Linux program.
- **A menu, a tooltip or a drop-down list** becomes a popup placed on its owner, which the desktop keeps attached to it.
- **A child window**, a button, a list or a text field, is drawn into its top-level window, as on Windows. It is not a surface of its own.

## Frames

Windows programs expect a window to have a frame they can measure and, often, draw into: `AdjustWindowRect`, `WM_NCCALCSIZE` and `WM_NCPAINT` all assume one. So Raven draws the frame itself: the title bar, the caption buttons, the borders, as Windows 11 draws them, or the classic way with `RAVEN_THEME=classic`. A program that draws its own frame, as many modern ones do, gets exactly the area it asked for. Moving and resizing from the frame are handed to your desktop, so they behave as for any other window.

## Drawing

GDI, the drawing interface most Windows programs still use for their windows and controls, is implemented in the runtime: device contexts, pens, brushes, fonts and text, regions and clipping, bitmaps and DIB sections, and the raster operations of `BitBlt`. Pixels live in memory the program and the runtime both map, so a program that draws into a DIB section and blits it to a window never has its pixels copied between processes.

Lines, short texts and plain transfers on a window or a memory bitmap do not make a 64-bit program wait. The program leaves them in a small ring it shares with its host thread and goes on, and the host thread draws them in order, before the program's next call that reaches the runtime. Windows batches the same calls. `RAVEN_DIRECT_DRAWING` turns this off.

When a window is updated, only what changed is sent to the desktop, and the buffers a window shows are reused as it changes size.

### Visual styles

The common controls draw through `uxtheme.dll`. Raven answers it with the look of Windows 11: rounded controls, light fills, thin borders and your accent colour, drawn with antialiasing. A window whose program asks for dark mode, as programs do to follow the system's, gets the dark palette. `RAVEN_THEME=classic` turns visual styles off, as switching off the theme service does on Windows, and every control draws itself the classic way.

## Input

Raven translates what your desktop delivers into what Windows programs read: key events become virtual keys and scan codes through your keyboard layout, with the state of each key kept as Windows keeps it, left and right modifiers apart, and `TranslateMessage` turns them into the characters your layout types; pointer and touchpad events become mouse messages, with captures, double clicks and wheel steps. A thread that has just read the user's input is favoured by the scheduler for a moment, so typing and dragging stay responsive while other threads compute.

`SendInput` injects input as if it came from the desktop, which programs and test tools use to drive other windows.

## Windows of several processes

On Windows, every process of a session shares one window system: a process can find another's window, send it messages, or draw into it. Chromium's GPU process draws the browser's windows, for one. Raven gives the processes of a prefix the same: a process that creates a window publishes its handle and size, and another that draws into it gets a device context over pixels shared with the owner, which shows them in its window. Messages between processes go the same way.

## Wayland and X11

Wayland is the default. The X11 desktop (`--desktop=x11`) is experimental: windows, popups, input and the clipboard work, and windows of other programs can be embedded. Each X11 window names the `raven` process of its program (`_NET_WM_PID`), so window managers, taskbars and scripts can tell whose it is.

## Where to read

| Path | What it holds |
| --- | --- |
| `native/desktop/windows.cpp`, `window_manager.cpp` | The window model, messages, focus and activation |
| `native/desktop/wayland.cpp`, `xcb.cpp` | Wayland and X11 |
| `native/desktop/frame.cpp`, `nonclient.cpp` | Frames and caption buttons |
| `native/desktop/gdi.cpp`, `gdi_api.cpp`, `bitblt.cpp`, `gdi_text.cpp` | GDI |
| `native/desktop/theme.cpp` | Visual styles |
| `native/desktop/keyboard.cpp`, `send_input.cpp` | Keyboard translation and injected input |
| `native/desktop/foreign_surface.cpp` | Windows shared between processes |

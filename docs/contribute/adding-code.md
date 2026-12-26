---
title: "Adding a function or a library"
order: 3
description: "Where a missing Windows function goes, how a call handler in the runtime reads its arguments and answers, and how one of Raven's own Windows libraries is built."
covers: ["native/nt/api.h", "native/nt/providers.cpp", "native/nt/system_exports.inc", "native/nt/registry_words.inc", "scripts/generate-system-exports.py", "scripts/generate-registry-words.py", "scripts/generate-opengl-calls.py", "native/guest"]
---
When a program stops with `raven: unimplemented native API <FunctionName>`, the function is one Raven knows by name but does not answer yet. This page shows where its answer goes. [How calls are answered](/docs/how-it-works/system-calls/) explains the paths a call takes.

## Choose where it goes

| The function | Goes |
| --- | --- |
| Needs the system: files, processes, memory, the registry, windows, the desktop, the host's devices | A handler in the runtime, beside the functions of the same family (`native/nt/`, `native/desktop/`, `native/graphics/`) |
| Works on the program's own data: a COM interface, a codec, a parser, text and string functions | Raven's own Windows library for it, in `native/guest/`, which runs inside the program and costs no call to the runtime |
| Needs both | The library, calling the runtime through `ravenhost.dll` for the part only the runtime can do |

Look for a function of the same family first and follow it: most families already have their file, their tests and their way of reporting errors.

## A handler in the runtime

Handlers are registered by name with the number of argument words they read:

```cpp
registry.add("GetExampleValue", 2, [this](ApiCall &call) {
	const uint32_t index = call.u32(0);
	if (!call[1]) {
		call.fail(87);            // ERROR_INVALID_PARAMETER, and the call returns 0
		return;
	}
	call.store<uint32_t>(call[1], value_of(index));
	call.ret(1);
});
```

| `ApiCall` | Does |
| --- | --- |
| `call[i]`, `u32(i)`, `i32(i)` | The `i`-th argument |
| `ret(v)` | The value the program receives |
| `fail(error, v)` | Sets the last error and returns `v`, as Windows fails |
| `read`, `write`, `load<T>`, `store<T>` | The program's memory, bounds-checked: memory the program does not own fails the call with `ERROR_NOACCESS` (998) |
| `load_pointer`, `store_pointer` | A pointer of the program's width, 4 or 8 bytes |
| `wide`, `narrow` | Zero-terminated strings |

A handler deep in the window or drawing code may also throw a Windows error code (`throw uint32_t(1400)`): the call then fails with it.

The same handler serves 64-bit and 32-bit programs: for a 32-bit program the arguments arrive as words of the stack, and memory and pointers are read at its width.

Two generated tables go with a new name:

- `native/nt/system_exports.inc`, the export names of Windows' system libraries, from the MinGW-w64 import libraries (`scripts/generate-system-exports.py`). A name not in it is not exported to programs.
- `native/nt/registry_words.inc`, the argument words of every handler, which 32-bit export tables need before the registry exists (`scripts/generate-registry-words.py`).

OpenGL calls have a table of their own, `native/graphics/opengl_calls.inc`, from the OpenGL registry (`scripts/generate-opengl-calls.py`): it says what each pointer of a call names, so most calls need no code. One whose memory the registry cannot describe is written in `native/graphics/opengl_bridge.cpp` and named in the generator.

A new handler runs in the runtime's turn. Serving it beside the turn, so threads do not wait for one another, is a separate decision made in `native/nt/providers.cpp`, once the handler is known to keep its own lock; see [Threads and waits](/docs/how-it-works/threads-and-waits/).

## A library of Raven's own

Each of Raven's Windows libraries is a folder in `native/guest/`, such as `raven-xaudio2` or `raven-dsound`: C sources, a `.def` file naming the exports, and its rules in `native/CMakeLists.txt`, which build it with MinGW-w64 for both widths and add it to the runtime's components:

```cmake
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/example.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/example.dll
    COMMAND ${RAVEN_MINGW64} -Wl,--entry,DllMain,--no-insert-timestamp -o ${CMAKE_CURRENT_BINARY_DIR}/example.dll
        ${example_source}/example.def ${example_files} -lkernel32 -lgcc
    COMMAND ${RAVEN_MINGW32} -Wl,--entry,_DllMain@12,--kill-at,--enable-stdcall-fixup,--no-insert-timestamp
        -o ${CMAKE_CURRENT_BINARY_DIR}/x86/example.dll ${example_source}/example.def ${example_files} -lkernel32 -lgcc
    DEPENDS ${example_files} ${example_source}/example.def VERBATIM)
add_custom_target(example_component ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/example.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/example.dll)
set_property(GLOBAL APPEND PROPERTY RAVEN_RUNTIME_COMPONENTS ${CMAKE_CURRENT_BINARY_DIR}/example.dll ${CMAKE_CURRENT_BINARY_DIR}/x86/example.dll)
```

A library that needs the runtime imports from `ravenhost.dll`, a library the runtime itself answers: a `ravenhost64.def` and `ravenhost32.def` in the folder list the functions it calls, and `dlltool` makes its import libraries from them. DirectInput, for one, reads the keyboard and mouse with `RavenInputRead`, whose handler is in `native/desktop/user_api.cpp` and whose layout is described in `native/nt/raven_input.h`.

Raven's own libraries are under the MIT License, so code from them can be used anywhere; the runtime is under GPL-3.0-or-later. See [Development and licenses](/docs/contribute/).

## Then

Write the test before the fix and see it fail; see [Tests](/docs/contribute/tests/). Check what Windows really does from its public documentation and from behaviour you can observe, never from its code; [CONTRIBUTING.md](https://github.com/mirkobrombin/raven/blob/main/CONTRIBUTING.md) has the rules for materials and for other projects' code.

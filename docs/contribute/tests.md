---
title: "Tests"
order: 2
description: "Run Raven's tests, write one for a change, and know what the continuous integration checks on every push."
covers: ["native/CMakeLists.txt", "testdata/native_loader", ".github/workflows/ci.yml", "native/fuzz", "native/model"]
---
Raven is tested the way it is used: real Windows programs, run through the real launcher, with their results checked. A test of a Windows function is a small Windows program that calls it and returns an exit code; a test of a whole application installs it from its own installer and drives it on a display.

## Run the tests

```sh
ctest --test-dir build --output-on-failure -j1
ctest --test-dir build -N              # list the tests
ctest --test-dir build -R d2d1         # run the tests whose name matches
```

Which tests exist depends on what your build found: a test whose libraries, components or inputs are missing is not registered, or is skipped.

The tests that show windows start their own headless compositor (labwc) in a `raven-labwc-runtime` folder of your user's runtime directory, or `raven-labwc-gpu` for the variants on your graphics card, and never use your desktop. Set `RAVEN_TEST_RUNTIME` to another folder so two runs on one machine do not share a compositor.

Each test run gets `RAVEN_TIMEOUT_MS=5000` unless the test sets its own limit, so a test that hangs fails instead of holding the suite.

### Software supplied separately

Some tests use software Raven cannot redistribute. Point these variables at your own copies, or those tests are skipped:

| Variable | Software |
| --- | --- |
| `RAVEN_MINESWEEPER` | Windows Minesweeper |
| `RAVEN_NETFX_INSTALLER` | .NET Framework 4.8 offline installer |
| `RAVEN_NETFX35_PACKAGE` | `dotnetfx35.exe`, the .NET Framework 3.5 SP1 full package |
| `RAVEN_XNA_INSTALLER` | `xnafx40_redist.msi`, the XNA Framework 4.0 redistributable |
| `RAVEN_REDIST_DIRECTORY` | The Visual C++ redistributables |

## Kinds of tests

| Kind | Where | What it checks |
| --- | --- | --- |
| Function tests | `testdata/native_loader/*.c` | A Windows program, built with MinGW-w64 for 64-bit and 32-bit, calls the functions under test and returns 0 when every result is right, or a distinct code for each check that fails |
| Runtime tests | `native/**/*_test.cpp` | Parts of the runtime tested from C++, such as the registry, the keyboard or the window manager |
| Application tests | `scripts/native-*.py` | A real program installed from its installer and used on a headless display, with screenshots and its saved files checked |
| Rust tests | `native/peparse`, `native/waits` | The PE reader and the waits, with `cargo test`; the waits also under loom, which runs every interleaving of their threads |
| Model checks | `native/model` | The TLA+ specification of the waits, checked with TLC |
| Fuzzers | `native/fuzz` | Cabinet, image and compound-file decoders, fed with mutated input under the sanitizers |

### Write a function test

A function test is a C file in `testdata/native_loader/` and a few lines in `native/CMakeLists.txt` that build it for each width and register it:

```cmake
add_test(NAME native_example_x64 COMMAND raven --run-process --execution=native ${example_client})
set_tests_properties(native_example_x64 PROPERTIES TIMEOUT 30 PASS_REGULAR_EXPRESSION "Native entry returned 0 ")
```

The program returns a different code for each check, so a failure says which one. Write the test first and see it fail for the right reason, then fix Raven. Test both widths when the function exists in both, and the error cases as well as the success.

## Continuous integration

Every push and pull request runs `.github/workflows/ci.yml`:

| Job | What it does |
| --- | --- |
| Commits | Checks the commit messages |
| Files, Licenses | Checks the tracked files, and `LICENSES.json` against the tree |
| Scripts | Compiles the Python tools, tests the pinned downloads, parses the shell tools |
| Kernel waits | Runs the tests of the waits on a machine where `/dev/ntsync` opens, as the shards run where it does not |
| Models | TLC, the Rust tests, loom, the PE reader, and the fuzzers |
| Provision, XAML | Builds the components |
| Compliance, Portable | Checks the provenance rules and the portable build |
| Build, Test | Builds Raven and runs the whole suite in six shards side by side |
| Report | Gathers the test results of every shard |

Each shard uploads its JUnit results and the full ctest log as artifacts of the run, whether it passed or not.

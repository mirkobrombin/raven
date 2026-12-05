---
title: "Development and licenses"
description: "Build Raven, run and write its tests, add what a program is missing, and know the rules and licenses a contribution follows."
---
Raven is written mostly in C++20, with its PE reader and its waits in Rust, its Windows libraries in C, and its tools in Python. Everything lives in one repository: [github.com/mirkobrombin/raven](https://github.com/mirkobrombin/raven).

## In this section

| Page | What it covers |
| --- | --- |
| [Building Raven](/docs/contribute/building/) | What a build needs, the minimal build, the components, the options and the source tree |
| [Tests](/docs/contribute/tests/) | Running the suite, the kinds of tests, writing one, and what the continuous integration checks |
| [Adding a function or a library](/docs/contribute/adding-code/) | Where a missing function goes, call handlers in the runtime, and Raven's own Windows libraries |

## Contributing

The most useful contribution is one program that does not work, the command that shows it, and what you expected. A small test program that reproduces the same behaviour is even better. For window and drawing changes, include a screenshot.

For code, [CONTRIBUTING.md](https://github.com/mirkobrombin/raven/blob/main/CONTRIBUTING.md) is the rule. In short:

- one problem per pull request, with the build options, the tests you ran and their results;
- commit messages as `type: describe the change`, with a lowercase type such as `feat`, `fix`, `docs` or `test`;
- a test that reproduces the bug, for both 32-bit and 64-bit callers where the function exists in both;
- for performance, measurements before and after with the same workload;
- no proprietary Windows source, leaked material, or disassembly of Windows components; public documentation, specifications and observed behaviour are what a contribution is written from;
- code from Wine, ReactOS or other projects only where its license allows, with its origin and notices kept.

## Licenses

Raven's Linux runtime is licensed under GPL-3.0-or-later. Its own Windows libraries, the ones listed in [LICENSES.json](https://github.com/mirkobrombin/raven/blob/main/LICENSES.json), remain under the MIT License. The components in `native/upstream` and the files derived from them keep their own licenses and notices (GPL, LGPL, MIT, BSD, libpng, Unicode and Skia), and a build that includes them follows those terms too. Earlier MIT grants remain valid.

[LICENSES.md](https://github.com/mirkobrombin/raven/blob/main/LICENSES.md) records the boundaries between components and what distributing them requires; [packaging](https://github.com/mirkobrombin/raven/blob/main/docs/packaging.md) describes how to ship the corresponding sources and notices with a build.

---
title: "Test your application in CI"
order: 4
description: "Run your Windows application's tests on Linux with Raven in continuous integration: console tests, exit codes, and windowed tests on a headless Wayland compositor."
covers: ["scripts/native-process-status.py", "scripts/labwc_session.py", ".github/workflows/nightly.yml"]
---
Raven runs on an ordinary Linux machine, so the Linux runners of a CI service can run your Windows executables: your unit tests, a smoke test of the installer, a check that the main window opens. This is how Raven tests itself, with real programs on every push.

## What the runner needs

- Linux on x86_64 with glibc 2.34 or later; GitHub's `ubuntu-latest` runner qualifies.
- The libraries listed in [Installation](/docs/get-started/installation/#the-nightly-build).
- For Direct3D or Vulkan, a Vulkan driver. Runners have no graphics card: Mesa's `mesa-vulkan-drivers` includes lavapipe, which runs Vulkan on the processor, slowly but correctly.
- A runner that allows `ptrace` and Syscall User Dispatch. A plain virtual machine does; some container profiles forbid them.

## Exit codes

`raven` exits with the exit code of the program it ran, as Windows would report it: a test executable that returns 3 makes the CI step fail with 3. The program's own output goes to the job log with `--stdio=inherit`.

Use a prefix of the job's own, and a time limit so a hung test fails instead of holding the job:

```sh
export RAVEN_PREFIX="$RUNNER_TEMP/raven-prefix"
mkdir -p results
raven --run-process --execution=native --timeout-ms=600000 --stdio=inherit \
  build/MyAppTests.exe -- "$PWD/results"
```

The program sees your workspace only where you hand it a path, as here the `results` folder on its command line. Raven grants an argument that is a whole absolute path, or a `Z:` path, to a file or folder that already exists; a path hidden inside a longer argument, such as `--output=PATH`, is not granted. See [Sandbox and layers](/docs/how-it-works/sandbox-and-layers/).

## A GitHub Actions job

```yaml
jobs:
  windows-on-linux:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - name: Install what Raven loads
        run: |
          sudo apt-get update
          sudo apt-get install -y libfreetype6 libvulkan1 mesa-vulkan-drivers libegl1 libgl1 libglu1-mesa \
            libwayland-client0 libwayland-egl1 libpixman-1-0 libxkbcommon0 libxkbcommon-x11-0 \
            libxcb1 libxcb-xkb1 libxcb-xfixes0 libxcb-xinput0 libopengl0 libpulse0
      - name: Get Raven
        run: |
          mkdir -p "$RUNNER_TEMP/raven" && cd "$RUNNER_TEMP/raven"
          curl -LO https://github.com/mirkobrombin/raven/releases/download/nightly/raven-nightly-linux-x86_64.tar.gz
          tar xzf raven-nightly-linux-x86_64.tar.gz
          echo "$RUNNER_TEMP/raven/runtime" >> "$GITHUB_PATH"
      - name: Run the tests
        env:
          RAVEN_PREFIX: ${{ runner.temp }}/raven-prefix
        run: raven --run-process --execution=native --timeout-ms=600000 --stdio=inherit build/MyAppTests.exe
```

The nightly build changes every day. To keep your results reproducible, download one build, check it against its `SHA256SUMS`, keep it, and update it when you choose.

## Tests with windows

A program that opens windows needs a Wayland compositor, which a runner does not have. A headless one does: it shows nothing, but your program gets real windows, input and frames, and you can take screenshots. Raven's own tests use labwc, packaged from Ubuntu 24.04 on; on an older runner, build it or use another wlroots compositor with a headless backend:

```sh
sudo apt-get install -y labwc grim
export XDG_RUNTIME_DIR="$RUNNER_TEMP/xdg" WAYLAND_DISPLAY=wayland-0
mkdir -m 700 -p "$XDG_RUNTIME_DIR"
WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 labwc &
raven --run-process --execution=native --desktop=wayland --timeout-ms=60000 MyApp.exe -- --self-test &
sleep 10 && grim screenshot.png
```

Upload `screenshot.png` as an artifact of the job to see what your application showed. Tools such as `wlrctl` list the windows and send input, for tests that click through the interface.

## Installers

Run your installer silent in the job, then the program it installed, as a user would:

```sh
raven --run-process --execution=native --timeout-ms=600000 MyAppSetup.exe -- /S
raven --run-process --execution=native --stdio=inherit \
  "$RAVEN_PREFIX/drive_c/Program Files/MyApp/MyApp.exe" -- --version
```

The silent switch depends on your installer: `/S` for NSIS, `/VERYSILENT` for Inno Setup, `/qn` for a Windows Installer package run with `msiexec.exe`. See [Installers and runtimes](/docs/run-apps/installers/).

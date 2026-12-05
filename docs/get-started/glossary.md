---
title: "Glossary"
order: 9
description: "The words these pages use, in one place."
---
## Prefix

The Windows installation programs see, with its own `C:` drive and registry. Raven uses `$HOME/.local/share/raven/default` unless `RAVEN_PREFIX` names another one; a second prefix is optional.

## Snapshot

A saved state of a prefix. Raven takes one before every installer it recognises; `--restore-prefix` brings it back.

## Layer

The changes a program makes outside what it owns, kept where only that program sees them. `--discard-layer NAME` throws one away.

## Native execution

The program's own machine code runs directly on the CPU. It is Raven's default way of running programs.

## System libraries

Raven's own versions of the Windows DLLs, such as kernel32, user32 and riched20, built from its sources.

## Components

Parts built from pinned upstream sources or downloaded by the `scripts/provision-*.py` tools, such as DXVK, vkd3d-proton and the installer services.

## Sandbox

The boundary that keeps a program away from your Linux files except the ones you hand it.

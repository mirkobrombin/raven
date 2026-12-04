#!/usr/bin/env python3
"""Download the pinned Windows metadata (scripts/metadata_pins.py) that the build generates Windows.UI.Xaml.dll's faces from."""

import argparse
from pathlib import Path

import downloads
from metadata_pins import MICROSOFT_UI, WINDOWS


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for url, sha in (WINDOWS, MICROSOFT_UI):
        downloads.fetch(url, args.output / url.rsplit("/", 1)[1], sha, "Windows metadata")
    print(args.output)


if __name__ == "__main__":
    main()

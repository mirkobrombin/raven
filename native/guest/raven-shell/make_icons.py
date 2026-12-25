#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mirko Brombin
# See LICENSES/MIT.txt.
"""Draws the icons of the shell component, which programs take out of shell32.dll by the numbers they have on Windows."""
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "raven-user32"))
from make_resources import DARK, DIM, LIGHT, SHADE, write_icon

FINE = 3
YELLOW, AMBER = (252, 214, 104), (226, 176, 58)
METAL, METAL_TOP, METAL_LINE = (196, 198, 204), (226, 228, 232), (96, 98, 108)
BLUE, SKY, INK = (72, 140, 214), (146, 198, 244), (146, 168, 204)
GREEN, RED = (64, 176, 92), (208, 60, 52)


def inside(points, x, y):
    found = False
    for (x0, y0), (x1, y1) in zip(points, points[1:] + points[:1]):
        if (y0 > y) != (y1 > y) and x < (x1 - x0) * (y - y0) / (y1 - y0) + x0:
            found = not found
    return found


def polygon(pixels, size, color, *points):
    """Fills a shape given on a grid of 16 units over what is already there."""
    scale = size / 16
    left, right = min(x for x, _ in points), max(x for x, _ in points)
    top, bottom = min(y for _, y in points), max(y for _, y in points)
    for y in range(max(int(top * scale), 0), min(math.ceil(bottom * scale), size)):
        for x in range(max(int(left * scale), 0), min(math.ceil(right * scale), size)):
            hits = sum(inside(list(points), (x + (i + 0.5) / FINE) / scale, (y + (j + 0.5) / FINE) / scale) for i in range(FINE) for j in range(FINE))
            if hits:
                over = hits / FINE ** 2
                r, g, b, a = pixels[y][x]
                under = a / 255 * (1 - over)
                total = over + under
                pixels[y][x] = (*(round((new * over + old * under) / total) for new, old in zip(color, (r, g, b))), round(total * 255))


def box(pixels, size, color, x0, y0, x1, y1):
    polygon(pixels, size, color, (x0, y0), (x1, y0), (x1, y1), (x0, y1))


def round_shape(pixels, size, color, x, y, radius):
    polygon(pixels, size, color, *((x + radius * math.cos(turn * math.pi / 12), y + radius * math.sin(turn * math.pi / 12)) for turn in range(24)))


def page(pixels, size):
    polygon(pixels, size, SHADE, (3, 1), (10, 1), (13, 4), (13, 15), (3, 15))
    polygon(pixels, size, LIGHT, (3.5, 1.5), (9.8, 1.5), (12.5, 4.2), (12.5, 14.5), (3.5, 14.5))
    polygon(pixels, size, DIM, (9.8, 1.5), (9.8, 4.2), (12.5, 4.2))


def written(pixels, size):
    page(pixels, size)
    for line in (6, 8, 10, 12):
        box(pixels, size, INK, 5, line, 11, line + 0.8)


def program(pixels, size):
    box(pixels, size, SHADE, 1, 2, 15, 14)
    box(pixels, size, LIGHT, 1.6, 4.8, 14.4, 13.4)
    box(pixels, size, BLUE, 1.6, 2.6, 14.4, 4.6)


def folder(pixels, size):
    polygon(pixels, size, AMBER, (1, 3), (6, 3), (7, 4), (15, 4), (15, 14), (1, 14))
    box(pixels, size, YELLOW, 1, 6, 15, 14)


def open_folder(pixels, size):
    polygon(pixels, size, AMBER, (1, 3), (6, 3), (7, 4), (13, 4), (13, 14), (1, 14))
    polygon(pixels, size, YELLOW, (3.5, 7), (15.5, 7), (13, 14), (1, 14))


def drive(pixels, size):
    box(pixels, size, METAL_LINE, 1, 5, 15, 12)
    box(pixels, size, METAL, 1.5, 7, 14.5, 11.5)
    box(pixels, size, METAL_TOP, 1.5, 5.5, 14.5, 7)
    box(pixels, size, GREEN, 11, 9, 13, 10)


def floppy(pixels, size):
    box(pixels, size, (60, 80, 140), 2, 2, 14, 14)
    box(pixels, size, METAL_TOP, 5, 2, 11, 6)
    box(pixels, size, LIGHT, 4, 8, 12, 14)


def removable(pixels, size):
    drive(pixels, size)
    polygon(pixels, size, DARK, (8, 1), (11, 4), (5, 4))


def network_drive(pixels, size):
    drive(pixels, size)
    box(pixels, size, GREEN, 7.4, 12, 8.6, 15)
    box(pixels, size, GREEN, 3, 14, 13, 15)


def lost_drive(pixels, size):
    network_drive(pixels, size)
    polygon(pixels, size, RED, (5, 11), (6, 10), (11, 15), (10, 16))
    polygon(pixels, size, RED, (10, 10), (11, 11), (6, 16), (5, 15))


def disc_drive(pixels, size):
    drive(pixels, size)
    round_shape(pixels, size, SKY, 6, 6, 5)
    round_shape(pixels, size, LIGHT, 6, 6, 1.5)


def memory(pixels, size):
    box(pixels, size, GREEN, 1, 5, 15, 11)
    for place in (2.5, 6.5, 10.5):
        box(pixels, size, DARK, place, 6.5, place + 3, 9.5)


def world(pixels, size):
    round_shape(pixels, size, BLUE, 8, 8, 7)
    polygon(pixels, size, GREEN, (4, 4), (8, 3), (9, 6), (6, 9), (3, 8))
    polygon(pixels, size, GREEN, (9, 9), (13, 8), (12, 12), (9, 13))


def screen(pixels, size, left=1.0, top=2.0, scale=1.0):
    def part(color, x0, y0, x1, y1):
        box(pixels, size, color, left + x0 * scale, top + y0 * scale, left + x1 * scale, top + y1 * scale)
    part((50, 52, 60), 0, 0, 14, 9)
    part(BLUE, 1, 1, 13, 8)
    part((120, 122, 132), 5, 9, 9, 11)
    part((120, 122, 132), 3, 11, 11, 12)


def network(pixels, size):
    screen(pixels, size, 1, 1, 0.55)
    screen(pixels, size, 7, 7, 0.55)


def printer(pixels, size):
    box(pixels, size, LIGHT, 4, 1, 12, 6)
    box(pixels, size, METAL_LINE, 1, 6, 15, 12)
    box(pixels, size, METAL, 1.5, 6.5, 14.5, 9)
    box(pixels, size, LIGHT, 4, 10, 12, 15)
    box(pixels, size, INK, 5, 12, 11, 13)


def on_folder(mark):
    def draw(pixels, size):
        folder(pixels, size)
        mark(pixels, size)
    return draw


def small_program(pixels, size):
    box(pixels, size, SHADE, 5, 7, 14, 14)
    box(pixels, size, LIGHT, 5.5, 9, 13.5, 13.5)
    box(pixels, size, BLUE, 5.5, 7.5, 13.5, 9)


def clock(pixels, size):
    round_shape(pixels, size, SHADE, 10, 10, 4.5)
    round_shape(pixels, size, LIGHT, 10, 10, 3.8)
    box(pixels, size, DARK, 9.6, 7, 10.4, 10.4)
    box(pixels, size, DARK, 9.6, 9.6, 12.4, 10.4)


def gear(pixels, size):
    for turn in range(8):
        angle = turn * math.pi / 4
        c, s = math.cos(angle), math.sin(angle)
        polygon(pixels, size, SHADE, *((8 + x * c - y * s, 8 + x * s + y * c) for x, y in ((3, -1.3), (7, -1), (7, 1), (3, 1.3))))
    round_shape(pixels, size, SHADE, 8, 8, 5)
    round_shape(pixels, size, LIGHT, 8, 8, 2)


def glass(pixels, size):
    polygon(pixels, size, AMBER, (9, 10), (10, 9), (15, 14), (14, 15))
    round_shape(pixels, size, SHADE, 6.5, 6.5, 5.5)
    round_shape(pixels, size, SKY, 6.5, 6.5, 4.2)


def help_book(pixels, size):
    round_shape(pixels, size, BLUE, 8, 8, 7)
    box(pixels, size, LIGHT, 5.5, 3.6, 10.5, 5)
    box(pixels, size, LIGHT, 9.2, 3.6, 10.8, 8)
    box(pixels, size, LIGHT, 7.2, 6.8, 10.8, 8.2)
    box(pixels, size, LIGHT, 7.2, 6.8, 8.8, 10)
    box(pixels, size, LIGHT, 7.2, 11.2, 8.8, 12.8)


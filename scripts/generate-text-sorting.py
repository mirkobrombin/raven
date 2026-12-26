#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mirko Brombin
# See LICENSES/MIT.txt.
"""Writes native/nt/text_sorting.inc: the weights that Windows sorts every UTF-16 unit by, and what each language orders in its own way.

The input is what testdata/native_loader/text_weights_client.c prints on Windows when it is built with SHOW_LINES: the sort keys of every unit
alone, and in each language those of the units and joined units that differ. A key is the primary weights, the diacritics, the case, what only
Japanese has, and the punctuation set aside, each closed by a 1.
"""

import re
import sys

# The languages with an order of their own, by the longest name that covers them, and the one that was measured for each.
LANGUAGES = {
    "arn": "arn-CL", "az": "az-Cyrl", "ba": "ba-RU", "bg": "bg-BG", "br": "br-FR", "bs": "bs-Cyrl", "cs": "cs-CZ", "cy": "cy-GB", "da": "da-DK",
    "de-DE_phoneb": "de-DE_phoneb", "es": "es-419", "es-ES_tradnl": "es-ES_tradnl", "et": "et-EE", "fa": "fa-IR", "fa-AF": "fa-AF", "fi": "fi-FI",
    "fr": "fr-029", "fy": "fy-NL", "haw": "haw-US", "hr": "bs-Cyrl", "hsb": "hsb-DE", "hu": "hu-HU", "hu-HU_technl": "hu-HU_technl", "is": "is-IS",
    "ja": "ja-JP", "ka-GE_modern": "ka-GE_modern", "kk": "kk-KZ", "kl": "da-DK", "ko": "ko-KP", "ky": "bg-BG", "lt": "lt-LT", "lv": "lv-LV",
    "mi": "mi-NZ", "mk": "mk-MK", "mn": "bg-BG", "moh": "moh-CA", "mt": "mt-MT", "nb": "nb-NO", "nn": "nb-NO", "no": "nb-NO", "oc": "fr-029",
    "pa-Arab": "pa-Arab", "pl": "pl-PL", "ps": "fa-AF", "quc": "es-419", "rm": "rm-CH", "ro": "ro-MD", "ru": "bg-BG", "sah": "sah-RU", "sd": "pa-Arab",
    "se": "se-NO", "se-FI": "se-FI", "se-SE": "se-FI", "sk": "sk-SK", "sl": "sl-SI", "sma": "se-FI", "sma-NO": "se-NO", "smj": "se-FI",
    "smj-NO": "se-NO", "smn": "se-FI", "sms": "se-FI", "sq": "sq-AL", "sr": "bs-Cyrl", "sv": "fi-FI", "syr": "syr-SY", "tg": "bg-BG", "ti": "ti-ER",
    "tk": "tk-TM", "tr": "tr-CY", "tt": "tt-RU", "tzm": "tzm-Arab", "ug": "ug-CN", "uk": "uk-UA", "ur": "ur-IN", "uz-Cyrl": "bg-BG", "vi": "vi-VN",
    "wo": "fr-029"}
# The marks for sounds repeated or drawn out take the weight of what they follow.
REPEATS = {0x3005, 0x3031, 0x3032, 0x3033, 0x3034, 0x3035, 0x303b, 0x309d, 0x309e, 0x30a0, 0x30fc, 0x30fd, 0x30fe, 0xa015, 0xff70}
REPEAT_WEIGHTS = {0x3005: 6, 0x303b: 6, 0x3032: 5, 0x3034: 5, 0x309e: 5, 0x30fe: 5, 0xa015: 7}


class Weights:
    """A key taken apart: elements of primary weight, diacritic and case; what is kept for Japanese; what was set aside."""

    def __init__(self, key, backwards=False):
        at = 4 if key[:2] == b"\0\0" else 0
        # An element whose weight is 1 and 0 stands in the place of a letter that a mark was added to.
        while not at or key[0]:
            if key[at] > 1:
                at += 1
            elif key[at + 1:at + 2] == b"\0" and key[at + 2] != 0:
                at += 2
            else:
                break
        rest = key[at + 1:]
        levels = []
        for _ in range(2):
            end = rest.index(1)
            levels.append(rest[:end])
            rest = rest[end + 1:]
        primary = key[:at]
        self.pairs = [primary[each:each + 2] for each in range(0, len(primary), 2)]
        self.marks, self.cases = levels
        if backwards and self.pairs:
            self.marks = self.marks.ljust(len(self.pairs), b"\2")[::-1].rstrip(b"\2")
        end = rest.index(1) if rest[0] != 0xff and rest[0] != 0xc4 or 0xff not in rest else self.kana_end(rest)
        self.kana, self.aside = rest[:end], rest[end + 1:-1]
        self.elements = [(int.from_bytes(pair, "big"), self.weight(self.marks, each), self.weight(self.cases, each)) for each, pair in enumerate(self.pairs)]

    @staticmethod
    def weight(level, at):
        return level[at] if at < len(level) else 2

    @staticmethod
    def kana_end(rest):
        """Four lists, the second closed by a 2 and the others by ff."""
        at = rest.index(0xff)
        at = rest.index(2, at)
        at = rest.index(0xff, at)
        return rest.index(0xff, at + 1) + 1

    def kana_kind(self):
        """1 for a small letter, 2 for katakana, 4 for half width; 8 says that it is kana."""
        if not self.kana:
            return 0
        small, _, rest = self.kana.partition(b"\xff\x02")
        katakana, _, half = rest.partition(b"\xff")
        return 8 | bool(small) | bool(katakana) << 1 | (half[:1] == b"\xc4") << 2


def rank(primary):
    """Both bytes count from 2, so the weights that follow each other do so in 254s."""
    return (primary >> 8) * 254 + (primary & 0xff)


def runs(units, value_of, step_of=lambda now, before: now - before):
    """Runs of neighbouring units whose value grows by the same amount each: the first unit, how many, its value, the step and the rest."""
    found = []
    last = None
    for unit in units:
        value, *others = value_of[unit]
        if found and unit == found[-1][0] + found[-1][1] and others == found[-1][4]:
            step = step_of(value, last)
            if step == found[-1][3] or (found[-1][1] == 1 and -0x8000 <= step < 0x8000):
                found[-1][1] += 1
                found[-1][3] = step
                last = value
                continue
        found.append([unit, 1, value, 0, others])
        last = value
    return [(first, count, value, step & 0xffff, *others) for first, count, value, step, others in found]


def rows(entries, per_line):
    for at in range(0, len(entries), per_line):
        yield "\t" + " ".join("{" + ", ".join(f"{value:#x}" if value > 9 else str(value) for value in entry) + "}," for entry in entries[at:at + per_line])


class Elements:
    """The elements of what has more than one, each list kept once."""

    def __init__(self):
        self.all = []
        self.places = {}

    def place(self, elements):
        elements = tuple(elements)
        if elements not in self.places:
            self.places[elements] = len(self.all)
            self.all += elements
        return self.places[elements]


def blocks(lines, flags):
    at = lines.index(f"flags {flags:x}")
    keys = []
    for block in range(256):
        name, _, values = lines[at + 1 + block].partition(": ")
        assert int(name, 16) == block * 256
        keys += [bytes.fromhex(value) for value in values.split(" ")]
    return keys


def aside(key):
    """What a unit set aside weighs where punctuation is sorted as any other character."""
    weights = Weights(key)
    (primary, mark, case), = weights.elements
    assert primary >> 8 == 6
    return primary & 0xff, mark, case


def units_of(keys, strings, numbers, elements):
    plain, compound, marks, punctuation, digits = {}, [], {}, [], {}
    for unit in range(1, 65536):
        if unit in REPEATS or 0xe000 <= unit <= 0xf8ff:
            continue
        weights = Weights(keys[unit])
        if weights.aside:
            punctuation.append((unit, *aside(strings[unit])))
        elif len(weights.elements) == 1 or len(weights.elements) == 2 and weights.elements[0][0] == 0xfdff:
            # An ideograph's weight has four bytes that count as one element, of which the first two are always the same.
            primary = weights.elements[-1][0]
            mark, case = weights.elements[0][1:]
            plain[unit] = (rank(primary), len(weights.elements) - 1, mark, case, weights.kana_kind())
        elif weights.elements:
            compound.append((unit, elements.place(weights.elements), len(weights.elements), weights.kana_kind()))
        elif weights.marks:
            marks[unit] = (weights.marks[0],)
        if numbers[unit] != keys[unit]:
            digits[unit] = (0 if numbers[unit][2] == 2 else numbers[unit][3] - 0x22,)
    return plain, compound, marks, punctuation, digits


def rules_of(lines, keys, elements):
    """What each measured language has of its own: the units, how many of them, the elements and how many of these."""
    measured = sorted(set(LANGUAGES.values()))
    common = [Weights(key) for key in keys]
    rules = []
    for number, name in enumerate(measured):
        at = lines.index(f"language {name}") + 1
        own = {}
        # French compares the diacritics from the end.
        backwards = name == "fr-029"
        while at < len(lines) and re.match(r"\w+( joined)?:", lines[at]):
            for units, key in re.findall(r" ([\w,]+):(\w+)", lines[at]):
                own[tuple(int(unit, 16) for unit in units.split(","))] = Weights(bytes.fromhex(key), backwards)
            at += 1
        if name.startswith("hu-"):
            own.update(doubled(lines, name))
        own.update(own_marks(own, common))
        for units in sorted(own, key=lambda units: (units[0], len(units), units)):
            weights = own[units]
            made = [part for unit in units for part in ([own[(unit,)]] if (unit,) in own else [common[unit]])]
            # A mark joins only what stands before it.
            if len(units) > 1 and (not made[0].elements or same_as_apart(weights, made)):
                continue
            if weights.aside:
                first = weights.aside
                entry = [(0x600 | first[2], first[3] >> 3 or 2, first[3] & 7 | first[3] & 0x10)]
                kind = 1
            elif weights.elements:
                entry, kind = weights.elements, 0
            else:
                entry, kind = ([(0, weights.marks[0], 2)], 2) if weights.marks else ([(0, 2, 2)], 3)
            rules.append((number, kind, len(units), *(units + (0, 0, 0))[:4], elements.place(entry), len(entry)))
    return measured, rules


def own_marks(own, common):
    """The marks that a language weighs differently, seen after the letters that it leaves alone."""
    said = {}
    for units, weights in own.items():
        if len(units) == 2 and common[units[1]].marks and not common[units[1]].elements:
            base = common[units[0]] if (units[0],) not in own else own[(units[0],)]
            if len(base.elements) == 1 and len(weights.elements) == 1 and base.elements[0][0] == weights.elements[0][0]:
                said.setdefault(units[1], []).append((weights.elements[0][1] - base.elements[0][1]) & 0xff)
    # What most letters say; the others are rules of their own.
    return {(mark,): Weights(b"\1" + bytes([max(set(amounts), key=amounts.count)]) + b"\1\1\1\0") for mark, amounts in said.items() if len(amounts) > 20}


def doubled(lines, name):
    """Hungarian: the lines after the language's own texts, first those of the plain order and then those of the technical one."""
    pattern = re.compile(r"((?:[4-7]\w ){3,4})flags 0: (\w+)$")
    found = [pattern.match(line) for line in lines]
    found = [match for match in found if match]
    size = 8 * 9 + 16
    part = found[-2 * size:-size] if name == "hu-HU" else found[-size:]
    return {tuple(int(unit, 16) for unit in match[1].split()): Weights(bytes.fromhex(match[2])) for match in part}


def same_as_apart(weights, made):
    elements = []
    for part in made:
        if part.aside:
            return False
        if part.elements:
            elements += [list(element) for element in part.elements]
        elif part.marks:
            elements[-1][1] = (elements[-1][1] + part.marks[0]) & 0xff
    return [tuple(element) for element in elements] == weights.elements


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: generate-text-sorting.py PRINTED OUTPUT")
    with open(sys.argv[1], encoding="ascii") as printed:
        lines = printed.read().split("\n")
    keys, strings, numbers = blocks(lines, 0), blocks(lines, 0x1000), blocks(lines, 8)
    elements = Elements()
    plain, compound, marks, punctuation, digits = units_of(keys, strings, numbers, elements)
    measured, rules = rules_of(lines, keys, elements)
    out = ["// Written by scripts/generate-text-sorting.py. The first unit of a run, how many follow each other, the rank of its primary weight and how much",
           "// it grows; whether it is an ideograph's, the diacritic, the case and the kind of kana.",
           "static constexpr PlainRun plain_runs[]{", *rows(runs(sorted(plain), plain), 6), "};",
           "// Units of several elements: where these begin, how many they are and the kind of kana.",
           "static constexpr CompoundUnit compound_units[]{", *rows(compound, 10), "};",
           "// Marks, which add to the diacritic of what they follow.",
           "static constexpr MarkRun mark_runs[]{", *rows(runs(sorted(marks), marks), 10), "};",
           "// Punctuation that sorting by words sets aside: its weight, diacritic and case.",
           "static constexpr Punctuation punctuation[]{", *rows(punctuation, 10), "};",
           "static constexpr MarkRun digit_runs[]{", *rows(runs(sorted(digits), digits), 10), "};",
           "// Marks that repeat what they follow, and the diacritic each gives it.",
           "static constexpr std::array<uint16_t, 2> repeats[]{", *rows([(unit, REPEAT_WEIGHTS.get(unit, 2)) for unit in sorted(REPEATS)], 10), "};",
           "// What languages order in their own way: the language, whether it is letters, punctuation, a mark or nothing, how many units, these, and",
           "// where the elements begin and how many they are.",
           "static constexpr LanguageRule language_rules[]{", *rows(rules, 5), "};",
           "// The primary weight, the diacritic and the case.",
           "static constexpr Element elements[]{", *rows(elements.all, 10), "};",
           "static constexpr LanguageName language_names[]{",
           *(f"\t{{u\"{name.lower()}\", {measured.index(LANGUAGES[name])}, {str(LANGUAGES[name] == 'fr-029').lower()}}}," for name in sorted(LANGUAGES, key=str.lower)),
           "};"]
    with open(sys.argv[2], "w", encoding="ascii") as output:
        output.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()

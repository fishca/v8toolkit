#!/usr/bin/env python3
"""Generate the ICU 4.6 collation table used by the 1CD string index key.

The platform's string index key is the ICU 4.6 sort key (UCA 6.0, locale "ru",
strength secondary, normalization off, alternate non-ignorable) — see
docs/adr/0027-icu-collation-reference.md.  This script dumps the collation data
for the supported repertoire (Latin, Cyrillic, their combining marks and the
punctuation/typography used with them) from the ICU DLLs shipped with
1C:Enterprise and writes a C++ include file:

    python tools/icu-sort-key/generate.py \
        --icu-bin "C:\\Program Files\\1cv8\\8.3.27.1989\\bin" \
        --output libs/storage/src/index_key_icu46.inc

Normalization is off: the platform's collator compares the string exactly as
stored, so a precomposed letter and its decomposition only compare equal when
their elements add up to the same key.  That is why the table stores the
collation elements of every code point as the collator returns them, plus the
combining classes needed to resolve discontiguous contractions.

The data is a derived work of the Unicode Character Database / ICU collation
data: Copyright (c) 1991-2011 Unicode, Inc., used under the Unicode License
(https://www.unicode.org/license.txt).

The script needs no ICU headers: it loads the DLLs with ctypes and uses the
public C API (ucol_open, ucol_openElements/ucol_next, u_getCombiningClass,
ucol_getContractionsAndExpansions).
"""

import argparse
import ctypes
import os
import sys
from ctypes import (POINTER, byref, c_char_p, c_int32, c_uint8, c_uint16,
                    c_void_p)

# Blocks covered by the table.  Anything outside them is refused by the
# encoder: the repertoire is deliberately limited to the scripts the project
# verifies against the platform.
RANGES = [
    (0x0000, 0x00FF),  # Basic Latin, Latin-1 Supplement
    (0x0100, 0x02FF),  # Latin Extended-A/B, IPA, Spacing Modifier Letters
    (0x0300, 0x036F),  # Combining Diacritical Marks
    (0x0400, 0x052F),  # Cyrillic, Cyrillic Supplement
    (0x1AB0, 0x1AFF),  # Combining Diacritical Marks Extended
    (0x1C80, 0x1C8F),  # Cyrillic Extended-C
    (0x1D00, 0x1D7F),  # Phonetic Extensions
    (0x1DC0, 0x1DFF),  # Combining Diacritical Marks Supplement
    (0x1E00, 0x1EFF),  # Latin Extended Additional
    (0x2000, 0x206F),  # General Punctuation
    (0x2070, 0x209F),  # Superscripts and Subscripts
    (0x20A0, 0x20BF),  # Currency Symbols
    (0x2100, 0x214F),  # Letterlike Symbols
    (0x2150, 0x218F),  # Number Forms
    (0x2C60, 0x2C7F),  # Latin Extended-C
    (0x2DE0, 0x2DFF),  # Cyrillic Extended-A
    (0xA640, 0xA69F),  # Cyrillic Extended-B
    (0xA720, 0xA7FF),  # Latin Extended-D
    (0xFB00, 0xFB06),  # Latin ligatures
]

# The platform collator settings (ADR-0027).
UCOL_ALTERNATE_HANDLING = 1
UCOL_NORMALIZATION_MODE = 4
UCOL_STRENGTH = 5
UCOL_ON = 17
UCOL_OFF = 16
UCOL_SECONDARY = 1
UCOL_NON_IGNORABLE = 21


class Icu46:
    """Minimal ctypes wrapper around the ICU 4.6 C API."""

    def __init__(self, bin_dir):
        os.add_dll_directory(bin_dir)
        self.icuin = ctypes.WinDLL(os.path.join(bin_dir, "icuin46.dll"))
        self.icuuc = ctypes.WinDLL(os.path.join(bin_dir, "icuuc46.dll"))
        i, u = self.icuin, self.icuuc

        u.u_getCombiningClass_46.argtypes = [c_uint16]
        u.u_getCombiningClass_46.restype = c_uint8
        u.uset_openEmpty_46.argtypes = []
        u.uset_openEmpty_46.restype = c_void_p
        u.uset_close_46.argtypes = [c_void_p]
        u.uset_getItemCount_46.argtypes = [c_void_p]
        u.uset_getItemCount_46.restype = c_int32
        u.uset_getItem_46.argtypes = [
            c_void_p, c_int32, POINTER(c_int32), POINTER(c_int32),
            POINTER(c_uint16), c_int32, POINTER(c_int32)]
        u.uset_getItem_46.restype = c_int32

        i.ucol_open_46.argtypes = [c_char_p, POINTER(c_int32)]
        i.ucol_open_46.restype = c_void_p
        i.ucol_setAttribute_46.argtypes = [
            c_void_p, c_int32, c_int32, POINTER(c_int32)]
        i.ucol_close_46.argtypes = [c_void_p]
        i.ucol_openElements_46.argtypes = [
            c_void_p, POINTER(c_uint16), c_int32, POINTER(c_int32)]
        i.ucol_openElements_46.restype = c_void_p
        i.ucol_next_46.argtypes = [c_void_p, POINTER(c_int32)]
        i.ucol_next_46.restype = c_int32
        i.ucol_closeElements_46.argtypes = [c_void_p]
        i.ucol_getContractionsAndExpansions_46.argtypes = [
            c_void_p, c_void_p, c_void_p, c_int32, POINTER(c_int32)]

        status = c_int32(0)
        self.coll = i.ucol_open_46(b"ru", byref(status))
        if status.value > 0 or not self.coll:
            raise RuntimeError("ucol_open(ru) failed: %d" % status.value)
        for attribute, value in (
                (UCOL_ALTERNATE_HANDLING, UCOL_NON_IGNORABLE),
                (UCOL_NORMALIZATION_MODE, UCOL_OFF),
                (UCOL_STRENGTH, UCOL_SECONDARY)):
            i.ucol_setAttribute_46(self.coll, attribute, value, byref(status))
            if status.value > 0:
                raise RuntimeError("ucol_setAttribute(%d, %d) failed: %d"
                                   % (attribute, value, status.value))

    def close(self):
        if self.coll:
            self.icuin.ucol_close_46(self.coll)
            self.coll = None

    @staticmethod
    def to_u16(text):
        if isinstance(text, str):
            text = text.encode("utf-16-le")
        data = bytes(text)
        count = len(data) // 2
        return ((c_uint16 * (count if count else 1))(
            *[data[2 * i] | (data[2 * i + 1] << 8) for i in range(count)]),
            count)

    def elements(self, text):
        """Raw collation elements for `text`, as ucol_next returns them."""
        u16, length = self.to_u16(text)
        status = c_int32(0)
        iterator = self.icuin.ucol_openElements_46(
            self.coll, u16, length, byref(status))
        if status.value > 0 or not iterator:
            raise RuntimeError("ucol_openElements failed: %d" % status.value)
        result = []
        try:
            while True:
                element = self.icuin.ucol_next_46(iterator, byref(status))
                if status.value > 0:
                    raise RuntimeError("ucol_next failed: %d" % status.value)
                if element == -1:
                    break
                result.append(element & 0xFFFFFFFF)
        finally:
            self.icuin.ucol_closeElements_46(iterator)
        return tuple(result)

    def combining_class(self, code_point):
        return self.icuuc.u_getCombiningClass_46(code_point)

    def contractions(self):
        status = c_int32(0)
        contractions = self.icuuc.uset_openEmpty_46()
        expansions = self.icuuc.uset_openEmpty_46()
        try:
            self.icuin.ucol_getContractionsAndExpansions_46(
                self.coll, contractions, expansions, 1, byref(status))
            if status.value > 0:
                raise RuntimeError(
                    "ucol_getContractionsAndExpansions failed: %d"
                    % status.value)
            result = []
            for item in range(self.icuuc.uset_getItemCount_46(contractions)):
                start = c_int32()
                end = c_int32()
                buffer = (c_uint16 * 64)()
                length = self.icuuc.uset_getItem_46(
                    contractions, item, byref(start), byref(end), buffer, 64,
                    byref(status))
                if status.value > 0:
                    raise RuntimeError("uset_getItem failed: %d"
                                       % status.value)
                if length > 0:
                    result.append(tuple(buffer[:length]))
            return result
        finally:
            self.icuuc.uset_close_46(contractions)
            self.icuuc.uset_close_46(expansions)


def build(icu):
    """Dump the table: collation elements and combining classes."""
    characters = {}
    combining_classes = {}
    for start, end in RANGES:
        for code_point in range(start, end + 1):
            characters[code_point] = icu.elements(chr(code_point))
            combining_classes[code_point] = icu.combining_class(code_point)

    contractions = {}
    for sequence in icu.contractions():
        if not all(component in characters for component in sequence):
            continue
        if len(sequence) != 2:
            raise SystemExit(
                "contraction longer than two code points: %r" % (sequence,))
        contractions[sequence] = icu.elements(
            "".join(chr(c) for c in sequence))

    return characters, combining_classes, contractions


def emit(icu, output):
    characters, combining_classes, contractions = build(icu)
    code_points = sorted(characters)

    elements = []
    character_rows = []
    for code_point in code_points:
        values = characters[code_point]
        character_rows.append((code_point, len(elements), len(values)))
        elements.extend(values)

    class_rows = [(code_point, combining_classes[code_point])
                  for code_point in code_points
                  if combining_classes[code_point] != 0]

    contraction_rows = []
    for sequence in sorted(contractions):
        values = contractions[sequence]
        contraction_rows.append((sequence[0], sequence[1], len(elements),
                                 len(values)))
        elements.extend(values)

    lines = []
    add = lines.append
    add("// Generated by tools/icu-sort-key/generate.py — do not edit.")
    add("//")
    add("// Collation data of ICU 4.6 (UCA 6.0.0), locale \"ru\", strength")
    add("// secondary, normalization off, alternate non-ignorable: the data the")
    add("// 1C:Enterprise platform uses for the string part of index keys.")
    add("// See docs/adr/0027-icu-collation-reference.md.")
    add("//")
    add("// Copyright (c) 1991-2011 Unicode, Inc.  Distributed under the")
    add("// Unicode License: https://www.unicode.org/license.txt")
    add("")
    add("namespace v8::storage::icu46 {")
    add("")
    add("/// One collation element: primary weight << 16, secondary weight << 8,")
    add("/// tertiary byte low.  Only the primary and secondary weights take part")
    add("/// in a secondary-strength key; the tertiary byte also carries ICU's")
    add("/// continuation marker (0xC0).")
    add("struct Element {")
    add("    std::uint32_t value;")
    add("};")
    add("")
    add("/// One supported code point and its collation elements.")
    add("struct Character {")
    add("    std::uint16_t codePoint;")
    add("    std::uint16_t elementOffset;")
    add("    std::uint8_t elementCount;")
    add("};")
    add("")
    add("/// Non-zero canonical combining class of one code point.")
    add("struct CombiningClass {")
    add("    std::uint16_t codePoint;")
    add("    std::uint8_t value;")
    add("};")
    add("")
    add("/// A two-code-point contraction and the elements of the whole sequence.")
    add("struct Contraction {")
    add("    std::uint16_t first;")
    add("    std::uint16_t second;")
    add("    std::uint16_t elementOffset;")
    add("    std::uint8_t elementCount;")
    add("};")
    add("")

    add("inline constexpr Element kElements[] = {")
    for index in range(0, len(elements), 10):
        chunk = elements[index:index + 10]
        add("    " + "".join("0x%08X," % value for value in chunk))
    add("};")
    add("")
    add("inline constexpr std::size_t kElementCount =")
    add("    sizeof(kElements) / sizeof(kElements[0]);")
    add("")
    add("inline constexpr Character kCharacters[] = {")
    for index in range(0, len(character_rows), 8):
        chunk = character_rows[index:index + 8]
        add("    " + "".join(
            "{0x%04X,%d,%d}," % row for row in chunk))
    add("};")
    add("")
    add("inline constexpr std::size_t kCharacterCount =")
    add("    sizeof(kCharacters) / sizeof(kCharacters[0]);")
    add("")
    add("inline constexpr CombiningClass kCombiningClasses[] = {")
    for index in range(0, len(class_rows), 8):
        chunk = class_rows[index:index + 8]
        add("    " + "".join(
            "{0x%04X,%d}," % row for row in chunk))
    add("};")
    add("")
    add("inline constexpr std::size_t kCombiningClassCount =")
    add("    sizeof(kCombiningClasses) / sizeof(kCombiningClasses[0]);")
    add("")
    add("inline constexpr Contraction kContractions[] = {")
    for row in contraction_rows:
        add("    {0x%04X,0x%04X,%d,%d}," % row)
    add("};")
    add("")
    add("inline constexpr std::size_t kContractionCount =")
    add("    sizeof(kContractions) / sizeof(kContractions[0]);")
    add("")
    add("} // namespace v8::storage::icu46")
    add("")

    text = "\n".join(lines)
    with open(output, "w", encoding="utf-8", newline="\n") as stream:
        stream.write(text)
    print("characters: %d, elements: %d, combining classes: %d, "
          "contractions: %d"
          % (len(character_rows), len(elements), len(class_rows),
             len(contraction_rows)))
    print("written", output, len(text), "bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--icu-bin", required=True,
                        help="directory with icuuc46.dll, icuin46.dll and "
                             "icudt46.dll (the 1C:Enterprise bin folder)")
    parser.add_argument("--output", required=True,
                        help="path of the generated .inc file")
    arguments = parser.parse_args()
    if not os.path.isdir(arguments.icu_bin):
        raise SystemExit("not a directory: %s" % arguments.icu_bin)
    icu = Icu46(arguments.icu_bin)
    try:
        emit(icu, arguments.output)
    finally:
        icu.close()


if __name__ == "__main__":
    main()

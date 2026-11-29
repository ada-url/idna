#!/usr/bin/env python3
"""Generate the normalization and label validity tables from UnicodeData.txt,
CompositionExclusions.txt, DerivedNormalizationProps.txt and
DerivedJoiningType.txt, and pack them into src/table_blob.inc.

Use the same Unicode version as the mapping table (scripts/idna_table.py).

  python3 scripts/unicode_data_table.py          # print a summary
  python3 scripts/unicode_data_table.py --write  # update src/table_blob.inc

Sections
--------
Normalization (src/normalization.cpp). Each table is indexed by cp >> 8 into
rows of 256 entries; blocks without data share one all-zero row.

  decomposition_index/block/data
      Row entry = (offset << 2) | flags. The decomposition of cp is
      data[entry(cp) >> 2 .. entry(cp + 1) >> 2), so rows have 257 columns.
      The data holds the full (recursive) canonical decomposition, or the full
      compatibility decomposition when only that exists. Flags: 1 = the
      decomposition is compatibility-only; 2 = canonical, but the full
      compatibility decomposition differs. data[0] is unused. Hangul syllables
      are decomposed algorithmically and have no entries.
  ccc_index/block
      Canonical_Combining_Class.
  composition_index/block/data
      Row entry = index into data, which holds (second, composite) pairs
      sorted by second for each first code point; [entry(cp), entry(cp + 1))
      are the pairs starting with cp. Only primary composites (canonical
      decompositions of length two, not Full_Composition_Exclusion) appear.
      data[0] is unused.
  nfc_qc_index/block
      NFC_Quick_Check (UAX #15): 0 = Yes, 1 = Maybe, 2 = No. Code points
      below NFC_QC_FIRST_NON_STARTER are all Yes with combining class 0.

Validity (src/validity.cpp).

  combining_flat
      General_Category Mn, Mc or Me ranges: a label must not begin with a mark.
  dir_index/block
      Bidi_Class of assigned code points for the RFC 5893 Bidi rule.
      Unassigned code points are rejected by the mapping table first and look
      up as NONE. No code point below FIRST_RTL_CODE_POINT is R, AL or AN,
      and the UTF-8 encoding of every one starts with a byte in
      RTL_UTF8_LEAD_BYTES.
  joining_start/joining_final/joining_value
      Joining_Type ranges for the RFC 5892 ContextJ rule for U+200C. Code
      points without a range are U (Non_Joining). The rule's Virama test
      uses Canonical_Combining_Class 9 from the ccc tables.
"""
from __future__ import annotations

import os
import re
import sys
import urllib.request
from collections import defaultdict

UNICODE_VERSION = "18.0.0"
UCD_URL = "https://www.unicode.org/Public/{version}/ucd/{name}"

MAX_CODE_POINT = 0x10FFFF
BLOCK_COUNT = (MAX_CODE_POINT + 1) >> 8

HANGUL_SBASE = 0xAC00
HANGUL_SCOUNT = 11172

COMBINING_CATEGORIES = {"Mn", "Mc", "Me"}

# Must match `enum direction` in src/validity.cpp (0 is NONE).
BIDI_CLASSES = [
    "NONE", "BN", "CS", "ES", "ON", "EN", "L", "R", "NSM", "AL", "AN", "ET",
    "WS", "RLO", "LRO", "PDF", "RLE", "RLI", "FSI", "PDI", "LRI", "B", "S",
    "LRE",
]

# Must match `enum class joining_type` in src/validity.cpp (0 is U).
JOINING_TYPES = ["U", "C", "D", "L", "R", "T"]

# Must match `enum class nfc_quick_check` in src/normalization.cpp.
NFC_QUICK_CHECK = ["Y", "M", "N"]

# Fast-path bounds hard-coded in the C++ sources; build_sections() checks them
# against the data. Must match the constants of the same name in
# src/normalization.cpp, src/validity.cpp and src/to_unicode.cpp.
NFC_QC_FIRST_NON_STARTER = 0x0300
FIRST_RTL_CODE_POINT = 0x0590
RTL_UTF8_LEAD_BYTES = set(range(0xD6, 0xE1)) | {0xE2, 0xEF, 0xF0}


def get_ucd_file(name: str, version: str = UNICODE_VERSION) -> str:
    """Return a UCD file, downloading it once into the working directory."""
    stem, ext = os.path.splitext(os.path.basename(name))
    cached = f"{stem}-{version}{ext}"
    if not os.path.exists(cached):
        url = UCD_URL.format(version=version, name=name)
        with urllib.request.urlopen(url) as response:
            data = response.read()
        with open(cached, "wb") as f:
            f.write(data)
    with open(cached, encoding="utf-8") as f:
        return f.read()


class UnicodeData:
    """The UnicodeData.txt fields used here, keyed by code point."""

    def __init__(self, text: str):
        self.category: dict[int, str] = {}
        self.ccc: dict[int, int] = {}
        self.bidi: dict[int, str] = {}
        self.canonical: dict[int, list[int]] = {}
        self.compatibility: dict[int, list[int]] = {}
        range_first = None
        for line in text.splitlines():
            if not line:
                continue
            fields = line.split(";")
            cp = int(fields[0], 16)
            name = fields[1]
            if name.endswith(", First>"):
                range_first = cp
                continue
            first = cp
            if name.endswith(", Last>"):
                first, range_first = range_first, None
            for c in range(first, cp + 1):
                self.category[c] = fields[2]
                self.ccc[c] = int(fields[3])
                self.bidi[c] = fields[4]
            decomposition = fields[5].split()
            if decomposition and decomposition[0].startswith("<"):
                mapping = [int(x, 16) for x in decomposition[1:]]
                self.compatibility[cp] = mapping
            elif decomposition:
                self.canonical[cp] = [int(x, 16) for x in decomposition]

    def full_decomposition(self, cp: int, compatibility: bool) -> list[int]:
        mapping = self.canonical.get(cp)
        if mapping is None and compatibility:
            mapping = self.compatibility.get(cp)
        if mapping is None:
            return [cp]
        return [
            x
            for c in mapping
            for x in self.full_decomposition(c, compatibility)
        ]


def parse_composition_exclusions(text: str) -> set[int]:
    excluded: set[int] = set()
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        first, _, last = line.partition("..")
        excluded.update(range(int(first, 16), int(last or first, 16) + 1))
    return excluded


def parse_joining_types(text: str) -> dict[int, int]:
    """Map code points to JOINING_TYPES indexes; U is left out."""
    types: dict[int, int] = {}
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        code_points, _, value = (x.strip() for x in line.partition(";"))
        if value not in JOINING_TYPES:
            raise SystemExit(f"unknown Joining_Type value {value}")
        if value == "U":
            continue
        first, _, last = code_points.partition("..")
        for cp in range(int(first, 16), int(last or first, 16) + 1):
            types[cp] = JOINING_TYPES.index(value)
    return types


def parse_nfc_quick_check(text: str) -> dict[int, int]:
    """Map code points to NFC_QUICK_CHECK indexes; Yes is left out."""
    values: dict[int, int] = {}
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        fields = [x.strip() for x in line.split(";")]
        if fields[1] != "NFC_QC":
            continue
        if fields[2] not in NFC_QUICK_CHECK[1:]:
            raise SystemExit(f"unknown NFC_Quick_Check value {fields[2]}")
        first, _, last = fields[0].partition("..")
        for cp in range(int(first, 16), int(last or first, 16) + 1):
            values[cp] = NFC_QUICK_CHECK.index(fields[2])
    if not values:
        raise SystemExit("no NFC_QC entries in DerivedNormalizationProps.txt")
    return values


def build_multistage(
    entries: list[int], cols: int, block_is_empty: list[bool]
) -> tuple[list[int], list[int]]:
    """Split per-code-point entries into an index and deduplicated rows.

    Row b covers entries[b * 256 : b * 256 + cols]. Empty blocks get a zero
    row.
    """
    index: list[int] = []
    rows: list[int] = []
    row_ids: dict[tuple[int, ...], int] = {}
    for block in range(BLOCK_COUNT):
        if block_is_empty[block]:
            row = (0,) * cols
        else:
            row = tuple(entries[block << 8 : (block << 8) + cols])
        if row not in row_ids:
            row_ids[row] = len(row_ids)
            rows.extend(row)
        index.append(row_ids[row])
    if len(row_ids) > 256:
        raise SystemExit(f"{len(row_ids)} rows do not fit a uint8_t index")
    return index, rows


def build_decomposition(ucd: UnicodeData) -> dict[str, list[int]]:
    data = [0]
    entries = [0] * (MAX_CODE_POINT + 2)
    has_data = [False] * BLOCK_COUNT
    for cp in range(MAX_CODE_POINT + 1):
        flags = 0
        decomposition: list[int] = []
        if HANGUL_SBASE <= cp < HANGUL_SBASE + HANGUL_SCOUNT:
            pass
        elif cp in ucd.canonical:
            decomposition = ucd.full_decomposition(cp, compatibility=False)
            if ucd.full_decomposition(cp, compatibility=True) != decomposition:
                flags = 2
        elif cp in ucd.compatibility:
            decomposition = ucd.full_decomposition(cp, compatibility=True)
            flags = 1
        entries[cp] = (len(data) << 2) | flags
        if decomposition:
            data.extend(decomposition)
            has_data[cp >> 8] = True
    entries[MAX_CODE_POINT + 1] = len(data) << 2
    if len(data) >= 1 << 14:
        raise SystemExit("decomposition data does not fit 14-bit offsets")
    index, block = build_multistage(entries, 257, [not x for x in has_data])
    return {
        "decomposition_index": index,
        "decomposition_block": block,
        "decomposition_data": data,
    }


def build_ccc(ucd: UnicodeData) -> dict[str, list[int]]:
    return build_code_point_table(ucd.ccc, "ccc")


def build_composition(
    ucd: UnicodeData, exclusions: set[int]
) -> dict[str, list[int]]:
    pairs: dict[int, list[tuple[int, int]]] = defaultdict(list)
    for cp, mapping in ucd.canonical.items():
        if (
            len(mapping) != 2
            or cp in exclusions
            or ucd.ccc.get(cp, 0) != 0
            or ucd.ccc.get(mapping[0], 0) != 0
        ):
            continue
        pairs[mapping[0]].append((mapping[1], cp))
    data = [0]
    entries = [0] * (MAX_CODE_POINT + 2)
    has_data = [False] * BLOCK_COUNT
    for cp in range(MAX_CODE_POINT + 1):
        entries[cp] = len(data)
        for second, composite in sorted(pairs.get(cp, ())):
            data.extend((second, composite))
            has_data[cp >> 8] = True
    entries[MAX_CODE_POINT + 1] = len(data)
    if len(data) > 0xFFFF:
        raise SystemExit("composition data does not fit 16-bit indexes")
    index, block = build_multistage(entries, 257, [not x for x in has_data])
    return {
        "composition_index": index,
        "composition_block": block,
        "composition_data": data,
    }


def build_code_point_table(
    values: dict[int, int], prefix: str
) -> dict[str, list[int]]:
    """Index rows of 256 per-code-point values; missing code points are 0."""
    entries = [values.get(cp, 0) for cp in range(MAX_CODE_POINT + 1)]
    is_empty = [
        not any(entries[block << 8 : (block + 1) << 8])
        for block in range(BLOCK_COUNT)
    ]
    index, block = build_multistage(entries, 256, is_empty)
    return {f"{prefix}_index": index, f"{prefix}_block": block}


def build_nfc_quick_check(
    ucd: UnicodeData, quick_check: dict[int, int]
) -> dict[str, list[int]]:
    for cp in range(NFC_QC_FIRST_NON_STARTER):
        if cp in quick_check or ucd.ccc.get(cp, 0) != 0:
            raise SystemExit(
                f"U+{cp:04X} is below NFC_QC_FIRST_NON_STARTER but is not "
                "NFC_QC=Yes with combining class 0"
            )
    return build_code_point_table(quick_check, "nfc_qc")


def build_ranges(values: dict[int, int]) -> list[tuple[int, int, int]]:
    """Merge code points with equal values into (first, last, value) ranges."""
    ranges: list[tuple[int, int, int]] = []
    for cp in sorted(values):
        value = values[cp]
        if ranges and ranges[-1][2] == value and ranges[-1][1] + 1 == cp:
            ranges[-1] = (ranges[-1][0], cp, value)
        else:
            ranges.append((cp, cp, value))
    return ranges


def build_validity(
    ucd: UnicodeData, joining_types: dict[int, int]
) -> dict[str, list[int]]:
    marks = {
        cp: 1 for cp, gc in ucd.category.items() if gc in COMBINING_CATEGORIES
    }
    combining = build_ranges(marks)
    unknown = set(ucd.bidi.values()) - set(BIDI_CLASSES[1:])
    if unknown:
        raise SystemExit(f"unknown Bidi_Class values {sorted(unknown)}")
    rtl = [cp for cp, bidi in ucd.bidi.items() if bidi in ("R", "AL", "AN")]
    if min(rtl) < FIRST_RTL_CODE_POINT:
        raise SystemExit(
            f"U+{min(rtl):04X} is R, AL or AN but is below FIRST_RTL_CODE_POINT"
        )
    for cp in rtl:
        if chr(cp).encode("utf-8")[0] not in RTL_UTF8_LEAD_BYTES:
            raise SystemExit(
                f"U+{cp:04X} is R, AL or AN but its UTF-8 lead byte is not in "
                "RTL_UTF8_LEAD_BYTES"
            )
    joining = build_ranges(joining_types)
    sections = {
        "combining_flat": [cp for r in combining for cp in r[:2]],
        "joining_start": [first for first, _, _ in joining],
        "joining_final": [last for _, last, _ in joining],
        "joining_value": [value for _, _, value in joining],
    }
    sections.update(
        build_code_point_table(
            {cp: BIDI_CLASSES.index(bidi) for cp, bidi in ucd.bidi.items()},
            "dir",
        )
    )
    return sections


def build_sections(
    unicode_data_text: str,
    composition_exclusions_text: str,
    normalization_props_text: str,
    joining_type_text: str,
) -> dict[str, list[int]]:
    ucd = UnicodeData(unicode_data_text)
    exclusions = parse_composition_exclusions(composition_exclusions_text)
    quick_check = parse_nfc_quick_check(normalization_props_text)
    joining_types = parse_joining_types(joining_type_text)
    sections: dict[str, list[int]] = {}
    sections.update(build_decomposition(ucd))
    sections.update(build_ccc(ucd))
    sections.update(build_composition(ucd, exclusions))
    sections.update(build_nfc_quick_check(ucd, quick_check))
    sections.update(build_validity(ucd, joining_types))
    return sections


def get_versioned_ucd_file(name: str, version: str) -> str:
    """Return a UCD file whose '# Name-version.txt' header matches version."""
    text = get_ucd_file(name, version)
    stem = os.path.splitext(os.path.basename(name))[0]
    m = re.search(rf"# {stem}-(\S+)\.txt", text)
    if not m or m.group(1) != version:
        raise SystemExit(f"{name} is not version {version}")
    return text


def generate(version: str = UNICODE_VERSION) -> dict[str, list[int]]:
    return build_sections(
        get_ucd_file("UnicodeData.txt", version),
        get_versioned_ucd_file("CompositionExclusions.txt", version),
        get_versioned_ucd_file("DerivedNormalizationProps.txt", version),
        get_versioned_ucd_file("extracted/DerivedJoiningType.txt", version),
    )


def update_in_blob(generated: dict[str, list[int]]) -> None:
    script_dir = os.path.dirname(os.path.abspath(__file__))
    if script_dir not in sys.path:
        sys.path.insert(0, script_dir)
    import pack_tables

    sections = pack_tables.load_blob_sections()
    sections.update(generated)
    pack_tables.write_blob(sections)


def main(argv: list[str]) -> int:
    if argv in (["-h"], ["--help"]):
        print(__doc__)
        return 0
    if argv not in ([], ["--write"], ["-w"]):
        print(__doc__)
        return 1
    generated = generate()
    g = generated
    print(f"Unicode {UNICODE_VERSION}")
    print(f"  decomposition: {len(g['decomposition_block']) // 257} rows, "
          f"{len(g['decomposition_data'])} code points")
    print(f"  ccc:           {len(g['ccc_block']) // 256} rows")
    print(f"  composition:   {len(g['composition_block']) // 257} rows, "
          f"{(len(g['composition_data']) - 1) // 2} pairs")
    print(f"  NFC_QC:        {len(g['nfc_qc_block']) // 256} rows")
    print(f"  combining:     {len(g['combining_flat']) // 2} ranges")
    print(f"  directions:    {len(g['dir_block']) // 256} rows")
    print(f"  joining types: {len(g['joining_start'])} ranges")
    if argv:
        update_in_blob(generated)
        print("Normalization and validity tables packed into table_blob.inc")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))

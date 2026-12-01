#!/usr/bin/env python3
"""Build a deterministic native Traditional Chinese Zhuyin SQLite dictionary (`msime-zhuyin.db`).

Faithfully mirrors upstream `work/msime/crates/dict-builder/src/zhuyin.rs`,
`language_writer.rs`, and `sqlite.rs`:
  - Inputs:
      * libchewing-data `dict/chewing/tsi.csv` & `dict/chewing/word.csv` (LGPL-2.1-or-later)
      * McBopomofo `Source/Data/BPMFMappings.txt` (or `mcbopomofo-supplement.txt`) & `phrase.occ`
        (BSD-3-Clause + MIT)
  - Schema (`format_version = "1"`):
      CREATE TABLE metadata(name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
      CREATE TABLE syllables(syllable TEXT PRIMARY KEY) WITHOUT ROWID;
      CREATE TABLE entries(key TEXT NOT NULL, text TEXT NOT NULL, weight INTEGER NOT NULL,
                           PRIMARY KEY(key, text)) WITHOUT ROWID;
      CREATE INDEX entries_by_key_weight ON entries(key, weight DESC);
  - Ships `msime-libchewing_data_LICENSE.txt` beside `msime-zhuyin.db`.
"""

from __future__ import annotations

import argparse
import csv
import io
import os
import shutil
import sqlite3
import sys
import tempfile
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

LIBCHEWING_COMMIT = "c44e81aef24b06f1509f19e1be54c99812d0c43f"
MCBOPOMOFO_COMMIT = "be6564acad6c4d3265c34a2e1a872d80f9db6068"

LIBCHEWING_RAW_BASE = f"https://raw.githubusercontent.com/chewing/libchewing-data/{LIBCHEWING_COMMIT}"
MCBOPOMOFO_RAW_BASE = f"https://raw.githubusercontent.com/openvanilla/McBopomofo/{MCBOPOMOFO_COMMIT}"

DATABASE_NAME = "msime-zhuyin.db"
LICENSE_NAME = "msime-libchewing_data_LICENSE.txt"
LICENSE_SPDX = "LGPL-2.1-or-later AND BSD-3-Clause AND MIT"
FORMAT_VERSION = "1"

SCHEMA_SQL = """
CREATE TABLE metadata(name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE syllables(syllable TEXT PRIMARY KEY) WITHOUT ROWID;
CREATE TABLE entries(key TEXT NOT NULL, text TEXT NOT NULL, weight INTEGER NOT NULL, PRIMARY KEY(key, text)) WITHOUT ROWID;
CREATE INDEX entries_by_key_weight ON entries(key, weight DESC);
"""

# Dachen 37 phonetic symbols mapped to slot order: Initial(0) < Medial(1) < Rime(2).
SLOT_BY_SYMBOL: Dict[str, int] = {
    # 21 initials
    "ㄅ": 0, "ㄆ": 0, "ㄇ": 0, "ㄈ": 0,
    "ㄉ": 0, "ㄊ": 0, "ㄋ": 0, "ㄌ": 0,
    "ㄍ": 0, "ㄎ": 0, "ㄏ": 0,
    "ㄐ": 0, "ㄑ": 0, "ㄒ": 0,
    "ㄓ": 0, "ㄔ": 0, "ㄕ": 0, "ㄖ": 0,
    "ㄗ": 0, "ㄘ": 0, "ㄙ": 0,
    # 3 medials
    "ㄧ": 1, "ㄨ": 1, "ㄩ": 1,
    # 13 rimes
    "ㄚ": 2, "ㄛ": 2, "ㄜ": 2, "ㄝ": 2,
    "ㄞ": 2, "ㄟ": 2, "ㄠ": 2, "ㄡ": 2,
    "ㄢ": 2, "ㄣ": 2, "ㄤ": 2, "ㄥ": 2, "ㄦ": 2,
}

TONE_MARKS: Tuple[str, ...] = ("", "ˊ", "ˇ", "ˋ", "˙")
NON_EMPTY_TONE_MARKS: Tuple[str, ...] = TONE_MARKS[1:]

FLOORS = {
    "syllables": 1_300,
    "characters": 13_000,
    "phrases": 120_000,
}

EXPECTED: Tuple[Tuple[str, Tuple[str, ...], int], ...] = (
    ("ㄋㄧˇ ㄏㄠˇ", ("你好",), 1),
    ("ㄊㄞˊ ㄨㄢ", ("臺灣", "台灣"), 2),
    ("ㄒㄧㄢˋ", ("現",), 1),
    ("ㄉㄨㄥˋ", ("動",), 1),
    ("ㄓㄨˇ", ("主",), 1),
    ("ㄒㄧㄥˊ", ("型",), 3),
)


@dataclass(frozen=True)
class Row:
    text: str
    syllables: Tuple[str, ...]
    frequency: int


@dataclass
class DictionaryData:
    syllables: Set[str] = field(default_factory=set)
    entries: Dict[Tuple[str, str], int] = field(default_factory=dict)
    filled: int = 0
    capped: int = 0
    occurrence_scale: int = 1
    reordered: int = 0


def is_syllable(syllable: str) -> bool:
    """Validate that `syllable` has 1..3 bopomofo letters in Initial<Medial<Rime order + optional tone mark."""
    letters = syllable
    for mark in NON_EMPTY_TONE_MARKS:
        if letters.endswith(mark):
            letters = letters[: -len(mark)]
            break
    if not letters:
        return False
    previous: Optional[int] = None
    for symbol in letters:
        slot = SLOT_BY_SYMBOL.get(symbol)
        if slot is None:
            return False
        if previous is not None and slot <= previous:
            return False
        previous = slot
    return True


def parse_csv_rows(name: str, source: str) -> List[Row]:
    """Parse `text,frequency,reading` CSV rows, skipping `#` lines and self-referential tone marks."""
    rows: List[Row] = []
    reader = csv.reader(io.StringIO(source))
    for line_no, record in enumerate(reader, start=1):
        if not record:
            continue
        if record[0].startswith("#"):
            continue
        if len(record) != 3:
            raise ValueError(f"{name}: line {line_no} is not text,frequency,reading")
        text, freq_str, reading = record
        if text == reading and reading in NON_EMPTY_TONE_MARKS:
            continue
        try:
            frequency = int(freq_str)
        except ValueError as exc:
            raise ValueError(f"{name}: line {line_no}: {freq_str!r} is not a frequency") from exc
        if frequency < 0:
            raise ValueError(f"{name}: line {line_no}: {freq_str!r} is not a frequency")
        syllables = tuple(reading.split())
        for syl in syllables:
            if not is_syllable(syl):
                raise ValueError(f"{name}: line {line_no}: {syl!r} is not a bopomofo syllable")
        if not text or len(text) != len(syllables):
            raise ValueError(
                f"{name}: line {line_no}: {text!r} does not have one syllable per character in {reading!r}"
            )
        rows.append(Row(text=text, syllables=syllables, frequency=frequency))
    return rows


def parse_mcbopomofo_bpmf_mappings(name: str, source: str) -> List[Row]:
    """Parse McBopomofo `Source/Data/BPMFMappings.txt` (`text syl1 syl2 ...`) into frequency-0 rows."""
    rows: List[Row] = []
    for line_no, raw_line in enumerate(source.splitlines(), start=1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        text = parts[0]
        syllables = tuple(parts[1:])
        # Only multi-character phrases whose syllables are valid Dachen syllables enter the supplement.
        if len(text) < 2 or len(text) != len(syllables):
            continue
        if not all(is_syllable(syl) for syl in syllables):
            continue
        rows.append(Row(text=text, syllables=syllables, frequency=0))
    return rows


def parse_occurrences(source: str, name: str = "phrase.occ") -> Dict[str, int]:
    """Parse `phrase<ws>count` lines keeping the largest count per phrase."""
    counts: Dict[str, int] = {}
    for line_no, line in enumerate(source.splitlines(), start=1):
        sep_idx = -1
        for i, ch in enumerate(line):
            if ch in (" ", "\t"):
                sep_idx = i
                break
        if sep_idx <= 0:
            raise ValueError(f"{name}: line {line_no} is not phrase count")
        text = line[:sep_idx]
        count_str = line[sep_idx + 1 :]
        try:
            count = int(count_str)
        except ValueError as exc:
            raise ValueError(f"{name}: line {line_no} is not phrase count") from exc
        if count < 0:
            raise ValueError(f"{name}: line {line_no} is not phrase count")
        prev = counts.get(text)
        if prev is None or count > prev:
            counts[text] = count
    return counts


def compute_occurrence_scale(entries: Dict[Tuple[str, str], int], occurrences: Dict[str, int]) -> int:
    ratios: List[int] = []
    for (_, text), weight in entries.items():
        if weight > 0 and len(text) >= 2:
            count = occurrences.get(text)
            if count is not None and count > 0:
                ratios.append(weight // count)
    if not ratios:
        return 1
    ratios.sort()
    median = ratios[(len(ratios) - 1) // 2]
    return max(1, median)


def _renumber(
    characters: Sequence[Tuple[str, int]],
    groups: Sequence[Tuple[int, int, List[str]]],
) -> Optional[List[Tuple[str, int]]]:
    if not groups:
        return None
    order = [text for text, _ in characters]
    for start, end, texts in groups:
        order[start:end] = texts
    weights: List[Tuple[str, int]] = []
    for pos, text in enumerate(order):
        slot = characters[pos][1]
        if not weights:
            weight = slot
        else:
            prev_text, prev_weight = weights[-1]
            if prev_text < text:
                weight = min(slot, prev_weight)
            else:
                weight = min(slot, prev_weight - 1)
        weights.append((text, weight))
    return weights


def break_character_ties(entries: Dict[Tuple[str, str], int], occurrences: Dict[str, int]) -> int:
    """Port of `zhuyin.rs::break_character_ties` & `renumber`."""
    readings: Dict[str, int] = {}
    by_key: Dict[str, List[Tuple[str, int]]] = {}
    for (key, text), weight in entries.items():
        if len(text) == 1:
            readings[text] = readings.get(text, 0) + 1
            by_key.setdefault(key, []).append((text, weight))

    updates: List[Tuple[Tuple[str, str], int]] = []
    reordered = 0
    for key in sorted(by_key.keys()):
        characters = by_key[key]
        characters.sort(key=lambda pair: (-pair[1], pair[0]))

        groups: List[Tuple[int, int, List[str]]] = []
        start = 0
        while start < len(characters):
            top = characters[start][1]
            end = start
            while end < len(characters) and characters[end][1] >= top - 1:
                end += 1
            group = characters[start:end]
            movable = [
                idx
                for idx, (text, _) in enumerate(group)
                if readings.get(text, 0) == 1 and occurrences.get(text, 0) > 0
            ]
            sorted_movable = sorted(movable, key=lambda idx: -occurrences.get(group[idx][0], 0))
            if sorted_movable != movable:
                order = [text for text, _ in group]
                for slot_idx, src_idx in zip(movable, sorted_movable):
                    order[slot_idx] = group[src_idx][0]
                groups.append((start, end, order))
            start = end

        orig_map = dict(characters)
        while groups:
            weights = _renumber(characters, groups)
            if weights is not None and all(w >= 0 for _, w in weights):
                for text, weight in weights:
                    if orig_map[text] != weight:
                        updates.append(((key, text), weight))
                reordered += 1
                break
            groups.pop()

    for entry_key, weight in updates:
        entries[entry_key] = weight
    return reordered


def build_dictionary(rows: Sequence[Row], occurrences: Dict[str, int]) -> DictionaryData:
    data = DictionaryData()
    for row in rows:
        data.syllables.update(row.syllables)
        pair = (" ".join(row.syllables), row.text)
        prev = data.entries.get(pair)
        if prev is None or row.frequency > prev:
            data.entries[pair] = row.frequency

    data.occurrence_scale = compute_occurrence_scale(data.entries, occurrences)
    counted: Set[str] = {row.text for row in rows if row.frequency > 0}
    top_by_key: Dict[str, int] = {}
    for (key, _), weight in data.entries.items():
        if weight > 0:
            prev = top_by_key.get(key, 0)
            if weight > prev:
                top_by_key[key] = weight

    fills: List[Tuple[Tuple[str, str], int, bool]] = []
    for (key, text), weight in data.entries.items():
        if weight != 0 or len(text) < 2 or text in counted:
            continue
        count = occurrences.get(text, 0)
        if count <= 0:
            continue
        wanted = count * data.occurrence_scale
        top = top_by_key.get(key)
        filled = wanted if top is None else min(wanted, top - 1)
        if filled > 0:
            fills.append(((key, text), filled, filled < wanted))

    for pair, weight, capped in fills:
        data.entries[pair] = weight
        data.filled += 1
        if capped:
            data.capped += 1

    data.reordered = break_character_ties(data.entries, occurrences)
    return data


def write_database(data: DictionaryData, out_path: Path, source_commit: str) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if out_path.exists():
        out_path.unlink()

    conn = sqlite3.connect(str(out_path))
    try:
        conn.executescript(SCHEMA_SQL)
        with conn:
            conn.executemany(
                "INSERT INTO metadata(name, value) VALUES (?, ?)",
                [
                    ("format_version", FORMAT_VERSION),
                    ("source_commit", source_commit),
                    ("license", LICENSE_SPDX),
                ],
            )
            conn.executemany(
                "INSERT INTO syllables(syllable) VALUES (?)",
                [(syl,) for syl in sorted(data.syllables)],
            )
            conn.executemany(
                "INSERT INTO entries(key, text, weight) VALUES (?, ?, ?)",
                [(key, text, weight) for (key, text), weight in sorted(data.entries.items())],
            )
        conn.executescript("ANALYZE; DROP TABLE IF EXISTS sqlite_stat4;")
        integrity = conn.execute("PRAGMA integrity_check").fetchone()
        if not integrity or integrity[0] != "ok":
            raise RuntimeError(f"SQLite integrity check failed: {integrity}")
        conn.executescript("VACUUM; PRAGMA journal_mode=DELETE;")
    finally:
        conn.close()


def verify_database(path: Path, check_floors: bool = True) -> Dict[str, int]:
    conn = sqlite3.connect(f"file:{path.as_posix()}?mode=ro", uri=True)
    try:
        version_row = conn.execute("SELECT value FROM metadata WHERE name = 'format_version'").fetchone()
        if not version_row or version_row[0] != FORMAT_VERSION:
            raise RuntimeError(f"{path}: unexpected format_version {version_row!r}")

        counts = {
            "syllables": conn.execute("SELECT count(*) FROM syllables").fetchone()[0],
            "characters": conn.execute("SELECT count(*) FROM entries WHERE length(text) = 1").fetchone()[0],
            "phrases": conn.execute("SELECT count(*) FROM entries WHERE length(text) > 1").fetchone()[0],
        }
        if check_floors:
            for label, floor in FLOORS.items():
                if counts[label] < floor:
                    raise RuntimeError(f"{path}: {label} count {counts[label]} is below floor {floor}")
            for key, expected_texts, within in EXPECTED:
                rows = conn.execute(
                    "SELECT text FROM entries WHERE key = ? ORDER BY weight DESC, text ASC LIMIT ?",
                    (key, within),
                ).fetchall()
                found = [r[0] for r in rows]
                if not any(t in expected_texts for t in found):
                    raise RuntimeError(
                        f"{path}: {key!r} offers {found!r} in top {within}, missing any of {expected_texts!r}"
                    )
        return counts
    finally:
        conn.close()


def copy_license_file(out_dir: Path) -> Path:
    repo_root = Path(__file__).resolve().parent.parent
    src = repo_root / "engine" / "zhuyin" / LICENSE_NAME
    if not src.is_file():
        raise FileNotFoundError(f"Missing bundled license notice: {src}")
    dst = out_dir / LICENSE_NAME
    if src.resolve() != dst.resolve():
        shutil.copyfile(src, dst)
    return dst


def download_text(url: str) -> str:
    req = urllib.request.Request(url, headers={"User-Agent": "msime-windows-zhuyin-builder/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        return resp.read().decode("utf-8")


def load_sources(sources_dir: Optional[Path], download: bool) -> Tuple[str, str, str, bool, str]:
    """Return (tsi_csv, word_csv, supplement_text, supplement_is_csv, phrase_occ)."""
    if sources_dir is not None:
        tsi = (sources_dir / "tsi.csv").read_text(encoding="utf-8")
        word = (sources_dir / "word.csv").read_text(encoding="utf-8")
        occ = (sources_dir / "phrase.occ").read_text(encoding="utf-8")
        csv_supp = sources_dir / "mcbopomofo-supplement.txt"
        raw_supp = sources_dir / "BPMFMappings.txt"
        if csv_supp.is_file():
            return tsi, word, csv_supp.read_text(encoding="utf-8"), True, occ
        if raw_supp.is_file():
            return tsi, word, raw_supp.read_text(encoding="utf-8"), False, occ
        raise FileNotFoundError(f"Neither mcbopomofo-supplement.txt nor BPMFMappings.txt found in {sources_dir}")

    if not download:
        raise ValueError("Provide either --sources-dir or --download.")

    tsi = download_text(f"{LIBCHEWING_RAW_BASE}/dict/chewing/tsi.csv")
    word = download_text(f"{LIBCHEWING_RAW_BASE}/dict/chewing/word.csv")
    mappings = download_text(f"{MCBOPOMOFO_RAW_BASE}/Source/Data/BPMFMappings.txt")
    occ = download_text(f"{MCBOPOMOFO_RAW_BASE}/Source/Data/phrase.occ")
    return tsi, word, mappings, False, occ


def run_self_test() -> None:
    header = (
        "# dc:title,內建詞庫,\n"
        "# dc:rights,Copyright (c) 2025 libchewing Core Team,\n"
        "# dc:license,LGPL-2.1-or-later,\n"
        "# dc:identifier,2025.11.17,\n"
    )
    # 1. Syllable validator
    for good in ("ㄅ", "ㄧ", "ㄚ", "ㄓ", "ㄋㄧˇ", "ㄓㄨㄤ", "ㄌㄩㄝˋ", "ㄇㄚ˙", "ㄦˊ"):
        assert is_syllable(good), good
    for bad in ("", "ˇ", "ㄧㄋ", "ㄋㄏ", "ㄚㄛ", "ㄋㄧˇˇ", "ˇㄋㄧ", "ㄋㄧˉ", "ㄋa"):
        assert not is_syllable(bad), bad

    # 2. Phrase.occ fill + capping
    rows = parse_csv_rows(
        "tsi.csv",
        header
        + "你好,1227,ㄋㄧˇ ㄏㄠˇ\n台灣,124258,ㄊㄞˊ ㄨㄢ\n曉得,480,ㄒㄧㄠˇ ㄉㄜ˙\n"
        + "黃埔江,8,ㄏㄨㄤˊ ㄆㄨˇ ㄐㄧㄤ\n鬱卒,0,ㄩˋ ㄗㄨˊ\n一一,0,ㄧ ㄧ\n一一,2095,ㄧˊ ㄧˊ\n好,30909,ㄏㄠˇ\n",
    )
    rows.extend(
        parse_csv_rows(
            "mcbopomofo-supplement.txt",
            "# supplement\n小的,0,ㄒㄧㄠˇ ㄉㄜ˙\n黃浦江,0,ㄏㄨㄤˊ ㄆㄨˇ ㄐㄧㄤ\n冷僻詞,0,ㄌㄥˇ ㄆㄧˋ ㄘˊ\n",
        )
    )
    rows.extend(parse_csv_rows("word.csv", header + "好,0,ㄏㄠˋ\n"))
    occ = parse_occurrences(
        "你好 300\n台灣 24111\n小的 673\n黃浦江 21\n鬱卒 7\n一一 762\n好 99999\n冷僻詞 0\n"
    )
    d = build_dictionary(rows, occ)
    assert d.occurrence_scale == 4, d.occurrence_scale
    assert d.entries[("ㄩˋ ㄗㄨˊ", "鬱卒")] == 28
    assert d.entries[("ㄏㄨㄤˊ ㄆㄨˇ ㄐㄧㄤ", "黃浦江")] == 7
    assert d.entries[("ㄒㄧㄠˇ ㄉㄜ˙", "小的")] == 479
    assert d.entries[("ㄧ ㄧ", "一一")] == 0
    assert d.entries[("ㄏㄠˋ", "好")] == 0
    assert d.entries[("ㄌㄥˇ ㄆㄧˋ ㄘˊ", "冷僻詞")] == 0
    assert (d.filled, d.capped) == (3, 2)

    # 3. Single-character tie breaking (`break_character_ties` & `renumber`)
    rows2 = parse_csv_rows(
        "tsi.csv",
        header
        + "獻,15437,ㄒㄧㄢˋ\n限,15437,ㄒㄧㄢˋ\n現,15436,ㄒㄧㄢˋ\n線,15436,ㄒㄧㄢˋ\n憲,15000,ㄒㄧㄢˋ\n"
        + "型,34993,ㄒㄧㄥˊ\n行,34993,ㄒㄧㄥˊ\n刑,34992,ㄒㄧㄥˊ\n形,34992,ㄒㄧㄥˊ\n邢,34990,ㄒㄧㄥˊ\n"
        + "主,5413,ㄓㄨˇ\n煮,5412,ㄓㄨˇ\n拄,5412,ㄓㄨˇ\n",
    )
    rows2.extend(parse_csv_rows("word.csv", header + "行,0,ㄏㄤˊ\n"))
    occ2 = parse_occurrences(
        "現 40718\n限 6209\n線 8770\n獻 2141\n憲 3000\n型 8593\n形 10460\n刑 1631\n邢 300\n行 43589\n主 35453\n煮 607\n"
    )
    d2 = build_dictionary(rows2, occ2)

    def ordered(key: str) -> List[Tuple[str, int]]:
        items = [(t, w) for (k, t), w in d2.entries.items() if k == key]
        items.sort(key=lambda p: (-p[1], p[0]))
        return items

    assert ordered("ㄒㄧㄢˋ") == [("現", 15437), ("線", 15437), ("限", 15436), ("獻", 15435), ("憲", 15000)]
    assert ordered("ㄒㄧㄥˊ") == [("形", 34993), ("行", 34993), ("型", 34992), ("刑", 34991), ("邢", 34990)]
    assert ordered("ㄓㄨˇ") == [("主", 5413), ("拄", 5412), ("煮", 5412)]
    assert d2.reordered == 2

    # 4. Deterministic SQLite round-trip
    with tempfile.TemporaryDirectory() as tmp:
        p1 = Path(tmp) / "a.db"
        p2 = Path(tmp) / "b.db"
        write_database(d2, p1, LIBCHEWING_COMMIT)
        write_database(d2, p2, LIBCHEWING_COMMIT)
        assert p1.read_bytes() == p2.read_bytes(), "Database output must be byte-identical"
        counts = verify_database(p1, check_floors=False)
        assert counts["syllables"] == 4
        assert counts["characters"] == 14

    print("build_zhuyin_dict.py self-test OK")


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Build msime-zhuyin.db from libchewing-data and McBopomofo.")
    parser.add_argument("--sources-dir", type=Path, help="Local directory containing tsi.csv, word.csv, phrase.occ, and supplement")
    parser.add_argument("--download", action="store_true", help="Download pinned sources from GitHub")
    parser.add_argument("--output", type=Path, default=Path(DATABASE_NAME), help="Output SQLite database path")
    parser.add_argument("--source-commit", default=LIBCHEWING_COMMIT, help="libchewing-data commit recorded in metadata")
    parser.add_argument("--skip-floors", action="store_true", help="Skip release floor checks during verification")
    parser.add_argument("--self-test", action="store_true", help="Run internal unit tests and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        run_self_test()
        return 0

    tsi_csv, word_csv, supp_text, supp_is_csv, occ_text = load_sources(args.sources_dir, args.download)
    rows = parse_csv_rows("tsi.csv", tsi_csv)
    rows.extend(parse_csv_rows("word.csv", word_csv))
    if supp_is_csv:
        rows.extend(parse_csv_rows("mcbopomofo-supplement.txt", supp_text))
    else:
        rows.extend(parse_mcbopomofo_bpmf_mappings("BPMFMappings.txt", supp_text))
    occurrences = parse_occurrences(occ_text)

    data = build_dictionary(rows, occurrences)
    write_database(data, args.output, args.source_commit)
    counts = verify_database(args.output, check_floors=not args.skip_floors)
    license_out = copy_license_file(args.output.parent)
    print(
        f"{args.output}: {counts['syllables']} syllables, {counts['characters']} character and "
        f"{counts['phrases']} phrase entries ({data.filled} phrases weighed by phrase.occ at "
        f"{data.occurrence_scale} each, {data.capped} capped; {data.reordered} tied single-char keys reordered); "
        f"license copied to {license_out}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

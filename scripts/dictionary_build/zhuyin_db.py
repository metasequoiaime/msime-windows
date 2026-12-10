"""msime-zhuyin.db：注音方案的原生繁体注音词库，对应上游 msime 的 crates/dict-builder/src/zhuyin.rs。

输入都在 msime-dictionary checkout 的 sources/zhuyin/ 下，由它的 upstream.lock.json 按大小和 SHA-256 记录：
libchewing-data 的 tsi.csv 与 word.csv（LGPL-2.1-or-later），由 McBopomofo BPMFMappings.txt 转成同样
`text,frequency,reading` 格式的 mcbopomofo-supplement.txt（libtabe BSD-3-Clause + McBopomofo MIT），
以及 McBopomofo 的 phrase.occ（MIT，用来给 chewing 没计数的词补权重、打破单字并列）。

这个库不在 dictionary-manifest.json 的 DESKTOP_FILES 里：产品锁的 dict-* Release 还不带它，
本地构建把它和许可声明一起放进 out/，由 local-dictionary.json 的摘要覆盖，安装包有就带上。
"""

from __future__ import annotations

import csv
import io
import json
import sqlite3
from contextlib import closing
from dataclasses import dataclass, field
from pathlib import Path

DATABASE_NAME = "msime-zhuyin.db"
# 随库分发的许可声明：LGPL-2.1 全文，加上补充表要求附带的 libtabe BSD 条款和 McBopomofo MIT 声明。
LICENSE_NAME = "msime-libchewing_data_LICENSE.txt"
LICENSE_SOURCE = Path(__file__).with_name(LICENSE_NAME)
LICENSE_SPDX = "LGPL-2.1-or-later AND BSD-3-Clause AND MIT"
FORMAT_VERSION = "1"
# upstream.lock.json 里记入 source_commit 的引用。
SOURCE_REFERENCE = "libchewing-data"

PHRASES = "sources/zhuyin/tsi.csv"
CHARACTERS = "sources/zhuyin/word.csv"
SUPPLEMENT = "sources/zhuyin/mcbopomofo-supplement.txt"
OCCURRENCES = "sources/zhuyin/phrase.occ"

SCHEMA_SQL = """
CREATE TABLE metadata(name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE syllables(syllable TEXT PRIMARY KEY) WITHOUT ROWID;
CREATE TABLE entries(key TEXT NOT NULL, text TEXT NOT NULL, weight INTEGER NOT NULL, PRIMARY KEY(key, text)) WITHOUT ROWID;
CREATE INDEX entries_by_key_weight ON entries(key, weight DESC);
"""

# 注音符号按位置分三类：声母 0 < 介音 1 < 韵母 2，一个音节里按这个次序各至多一个。
SLOT_BY_SYMBOL: dict[str, int] = {
    **dict.fromkeys("ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙ", 0),
    **dict.fromkeys("ㄧㄨㄩ", 1),
    **dict.fromkeys("ㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦ", 2),
}
TONE_MARKS = ("ˊ", "ˇ", "ˋ", "˙")

# 发布前的最低检查：规模下限，以及几个键的首选必须落在前几位。
FLOORS = {"syllables": 1_300, "characters": 13_000, "phrases": 120_000}
EXPECTED: tuple[tuple[str, tuple[str, ...], int], ...] = (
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
    syllables: tuple[str, ...]
    frequency: int


@dataclass
class Dictionary:
    syllables: set[str] = field(default_factory=set)
    entries: dict[tuple[str, str], int] = field(default_factory=dict)
    filled: int = 0
    capped: int = 0
    occurrence_scale: int = 1
    reordered: int = 0


def is_syllable(syllable: str) -> bool:
    """1 到 3 个注音符号，按声母、介音、韵母的次序，后面可带一个声调符号（一声不标）。"""
    letters = syllable[:-1] if syllable.endswith(TONE_MARKS) else syllable
    if not letters:
        return False
    previous = -1
    for symbol in letters:
        slot = SLOT_BY_SYMBOL.get(symbol)
        if slot is None or slot <= previous:
            return False
        previous = slot
    return True


def parse_rows(source: str, name: str) -> list[Row]:
    """`text,frequency,reading` 的 CSV，跳过 # 开头的行，以及声调符号自己读自己的那几行。"""
    rows = []
    for line_no, record in enumerate(csv.reader(io.StringIO(source)), start=1):
        if not record or record[0].startswith("#"):
            continue
        if len(record) != 3:
            raise ValueError(f"{name}: line {line_no} is not text,frequency,reading")
        text, frequency_text, reading = record
        if text == reading and reading in TONE_MARKS:
            continue
        try:
            frequency = int(frequency_text)
        except ValueError:
            frequency = -1
        if frequency < 0:
            raise ValueError(f"{name}: line {line_no}: {frequency_text!r} is not a frequency")
        # tsi.csv 有两行（博客來、新媒體）读音以空格开头，所以按任意空白切分。
        syllables = tuple(reading.split())
        for syllable in syllables:
            if not is_syllable(syllable):
                raise ValueError(f"{name}: line {line_no}: {syllable!r} is not a bopomofo syllable")
        if not text or len(text) != len(syllables):
            raise ValueError(f"{name}: line {line_no}: {text!r} does not have one syllable per character in {reading!r}")
        rows.append(Row(text, syllables, frequency))
    return rows


def parse_occurrences(source: str, name: str = "phrase.occ") -> dict[str, int]:
    """每行 `phrase count`，空格或制表符分隔；同一个词出现多次取最大的次数。"""
    counts: dict[str, int] = {}
    for line_no, line in enumerate(source.splitlines(), start=1):
        separator = next((i for i, ch in enumerate(line) if ch in " \t"), -1)
        try:
            count = int(line[separator + 1:]) if separator > 0 else -1
        except ValueError:
            count = -1
        if count < 0:
            raise ValueError(f"{name}: line {line_no} is not phrase count")
        text = line[:separator]
        counts[text] = max(count, counts.get(text, 0))
    return counts


def occurrence_scale(entries: dict[tuple[str, str], int], occurrences: dict[str, int]) -> int:
    """两边都计数的多字词上 `chewing 权重 // phrase.occ 次数` 的下中位数，把 phrase.occ 的次数换算到 chewing 的量级。"""
    ratios = sorted(weight // occurrences[text] for (_, text), weight in entries.items()
                    if weight > 0 and len(text) >= 2 and occurrences.get(text, 0) > 0)
    return max(1, ratios[(len(ratios) - 1) // 2]) if ratios else 1


def _renumber(characters: list[tuple[str, int]], groups: list[tuple[int, int, list[str]]]) -> list[tuple[str, int]]:
    """按重排后的次序给整个键上的单字重新定权重：每一位不超过这一位原来的权重，也不超过上一位的新权重，
    引擎按码位排并列会把次序排反时再减 1。"""
    order = [text for text, _ in characters]
    for start, end, texts in groups:
        order[start:end] = texts
    weights: list[tuple[str, int]] = []
    for position, text in enumerate(order):
        slot = characters[position][1]
        if weights:
            previous_text, previous_weight = weights[-1]
            slot = min(slot, previous_weight if previous_text < text else previous_weight - 1)
        weights.append((text, slot))
    return weights


def break_character_ties(entries: dict[tuple[str, str], int], occurrences: dict[str, int]) -> int:
    """按 phrase.occ 打破单字在同一个键上的并列和差 1；多音字不动，因为 phrase.occ 把它所有读音算在一起。
    返回重排了次序的键数。"""
    readings: dict[str, int] = {}
    by_key: dict[str, list[tuple[str, int]]] = {}
    for (key, text), weight in entries.items():
        if len(text) == 1:
            readings[text] = readings.get(text, 0) + 1
            by_key.setdefault(key, []).append((text, weight))

    reordered = 0
    for key in sorted(by_key):
        characters = sorted(by_key[key], key=lambda pair: (-pair[1], pair[0]))
        groups: list[tuple[int, int, list[str]]] = []
        start = 0
        while start < len(characters):
            top = characters[start][1]
            end = start
            while end < len(characters) and characters[end][1] >= top - 1:
                end += 1
            group = characters[start:end]
            movable = [i for i, (text, _) in enumerate(group) if readings[text] == 1 and occurrences.get(text, 0) > 0]
            ranked = sorted(movable, key=lambda i: -occurrences[group[i][0]])
            if ranked != movable:
                order = [text for text, _ in group]
                for slot, source in zip(movable, ranked):
                    order[slot] = group[source][0]
                groups.append((start, end, order))
            start = end

        # 往下推可能把冷僻字推到 0 以下，这时从最下面的组起放弃重排。
        while groups:
            weights = _renumber(characters, groups)
            if all(weight >= 0 for _, weight in weights):
                for text, weight in weights:
                    entries[(key, text)] = weight
                reordered += 1
                break
            groups.pop()
    return reordered


def build_dictionary(rows: list[Row], occurrences: dict[str, int]) -> Dictionary:
    data = Dictionary()
    for row in rows:
        data.syllables.update(row.syllables)
        pair = (" ".join(row.syllables), row.text)
        data.entries[pair] = max(row.frequency, data.entries.get(pair, -1))

    # 没有任何行计数的多字词用 phrase.occ 的次数乘换算系数补权重，但不越过同一个键上 chewing 计数的首位。
    data.occurrence_scale = occurrence_scale(data.entries, occurrences)
    counted = {row.text for row in rows if row.frequency > 0}
    top_by_key: dict[str, int] = {}
    for (key, _), weight in data.entries.items():
        if weight > 0:
            top_by_key[key] = max(weight, top_by_key.get(key, 0))
    fills = []
    for (key, text), weight in data.entries.items():
        if weight != 0 or len(text) < 2 or text in counted or occurrences.get(text, 0) <= 0:
            continue
        wanted = occurrences[text] * data.occurrence_scale
        top = top_by_key.get(key)
        filled = wanted if top is None else min(wanted, top - 1)
        if filled > 0:
            fills.append(((key, text), filled, filled < wanted))
    for pair, weight, capped in fills:
        data.entries[pair] = weight
        data.filled += 1
        data.capped += capped

    data.reordered = break_character_ties(data.entries, occurrences)
    return data


def write(data: Dictionary, path: Path, source_commit: str) -> None:
    path.unlink(missing_ok=True)
    with closing(sqlite3.connect(path)) as connection:
        connection.executescript(SCHEMA_SQL)
        with connection:
            connection.executemany("INSERT INTO metadata(name, value) VALUES (?, ?)", [
                ("format_version", FORMAT_VERSION), ("source_commit", source_commit), ("license", LICENSE_SPDX)])
            connection.executemany("INSERT INTO syllables(syllable) VALUES (?)",
                                   [(syllable,) for syllable in sorted(data.syllables)])
            connection.executemany("INSERT INTO entries(key, text, weight) VALUES (?, ?, ?)",
                                   [(key, text, weight) for (key, text), weight in sorted(data.entries.items())])
        connection.executescript("ANALYZE; DROP TABLE IF EXISTS sqlite_stat4;")
        integrity = connection.execute("PRAGMA integrity_check").fetchone()
        if not integrity or integrity[0] != "ok":
            raise ValueError(f"{path}: integrity check failed: {integrity}")


def verify(path: Path, check_floors: bool = True) -> dict[str, int]:
    with closing(sqlite3.connect(f"{path.resolve().as_uri()}?mode=ro", uri=True)) as connection:
        version = connection.execute("SELECT value FROM metadata WHERE name = 'format_version'").fetchone()
        if not version or version[0] != FORMAT_VERSION:
            raise ValueError(f"{path}: unexpected format_version {version!r}")
        counts = {
            "syllables": connection.execute("SELECT count(*) FROM syllables").fetchone()[0],
            "characters": connection.execute("SELECT count(*) FROM entries WHERE length(text) = 1").fetchone()[0],
            "phrases": connection.execute("SELECT count(*) FROM entries WHERE length(text) > 1").fetchone()[0],
        }
        if check_floors:
            for label, floor in FLOORS.items():
                if counts[label] < floor:
                    raise ValueError(f"{path}: {label} count {counts[label]} is below floor {floor}")
            for key, expected, within in EXPECTED:
                found = [row[0] for row in connection.execute(
                    "SELECT text FROM entries WHERE key = ? ORDER BY weight DESC, text ASC LIMIT ?", (key, within))]
                if not any(text in expected for text in found):
                    raise ValueError(f"{path}: {key!r} offers {found!r} in top {within}, missing any of {expected!r}")
        return counts


def source_commit(checkout: Path) -> str:
    lock = json.loads((checkout / "upstream.lock.json").read_text(encoding="utf-8"))
    commit = lock["upstreams"][SOURCE_REFERENCE]["commit"]
    if len(commit) != 40:
        raise ValueError(f"upstream.lock.json 的 {SOURCE_REFERENCE} 不是完整提交：{commit!r}")
    return commit

"""scripts/dictionary_build/zhuyin_db.py 的构建规则：音节校验、phrase.occ 补权重与封顶、单字并列重排、确定性输出。"""

from __future__ import annotations

import sqlite3
import sys
import tempfile
import unittest
from contextlib import closing
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))

from dictionary_build import textutil, zhuyin_db  # noqa: E402

HEADER = ("# dc:title,內建詞庫,\n# dc:rights,Copyright (c) 2025 libchewing Core Team,\n"
          "# dc:license,LGPL-2.1-or-later,\n# dc:identifier,2025.11.17,\n")


class SyllableTest(unittest.TestCase):
    def test_accepts_ordered_letters_with_optional_tone(self):
        for syllable in ("ㄅ", "ㄧ", "ㄚ", "ㄓ", "ㄋㄧˇ", "ㄓㄨㄤ", "ㄌㄩㄝˋ", "ㄇㄚ˙", "ㄦˊ"):
            self.assertTrue(zhuyin_db.is_syllable(syllable), syllable)

    def test_rejects_disordered_or_foreign_symbols(self):
        for syllable in ("", "ˇ", "ㄧㄋ", "ㄋㄏ", "ㄚㄛ", "ㄋㄧˇˇ", "ˇㄋㄧ", "ㄋㄧˉ", "ㄋa"):
            self.assertFalse(zhuyin_db.is_syllable(syllable), syllable)

    def test_rows_need_one_syllable_per_character(self):
        with self.assertRaisesRegex(ValueError, "tsi.csv: line 5"):
            zhuyin_db.parse_rows(HEADER + "你好,1,ㄋㄧˇ\n", "tsi.csv")

    def test_occurrences_reject_lines_without_count(self):
        with self.assertRaisesRegex(ValueError, "phrase.occ: line 1 is not phrase count"):
            zhuyin_db.parse_occurrences("你好\n")


class BuildTest(unittest.TestCase):
    def test_phrase_occ_fills_uncounted_phrases_below_the_counted_top(self):
        rows = zhuyin_db.parse_rows(
            HEADER + "你好,1227,ㄋㄧˇ ㄏㄠˇ\n台灣,124258,ㄊㄞˊ ㄨㄢ\n曉得,480,ㄒㄧㄠˇ ㄉㄜ˙\n"
            "黃埔江,8,ㄏㄨㄤˊ ㄆㄨˇ ㄐㄧㄤ\n鬱卒,0,ㄩˋ ㄗㄨˊ\n一一,0,ㄧ ㄧ\n一一,2095,ㄧˊ ㄧˊ\n好,30909,ㄏㄠˇ\n", "tsi.csv")
        rows += zhuyin_db.parse_rows(
            "# supplement\n小的,0,ㄒㄧㄠˇ ㄉㄜ˙\n黃浦江,0,ㄏㄨㄤˊ ㄆㄨˇ ㄐㄧㄤ\n冷僻詞,0,ㄌㄥˇ ㄆㄧˋ ㄘˊ\n", "supplement")
        rows += zhuyin_db.parse_rows(HEADER + "好,0,ㄏㄠˋ\n", "word.csv")
        occurrences = zhuyin_db.parse_occurrences("你好 300\n台灣 24111\n小的 673\n黃浦江 21\n鬱卒 7\n一一 762\n好 99999\n冷僻詞 0\n")
        data = zhuyin_db.build_dictionary(rows, occurrences)
        self.assertEqual(data.occurrence_scale, 4)
        self.assertEqual(data.entries[("ㄩˋ ㄗㄨˊ", "鬱卒")], 28)
        self.assertEqual(data.entries[("ㄏㄨㄤˊ ㄆㄨˇ ㄐㄧㄤ", "黃浦江")], 7)
        self.assertEqual(data.entries[("ㄒㄧㄠˇ ㄉㄜ˙", "小的")], 479)
        self.assertEqual(data.entries[("ㄧ ㄧ", "一一")], 0)
        self.assertEqual(data.entries[("ㄏㄠˋ", "好")], 0)
        self.assertEqual(data.entries[("ㄌㄥˇ ㄆㄧˋ ㄘˊ", "冷僻詞")], 0)
        self.assertEqual((data.filled, data.capped), (3, 2))

    def test_character_ties_follow_phrase_occ_and_skip_polyphones(self):
        rows = zhuyin_db.parse_rows(
            HEADER + "獻,15437,ㄒㄧㄢˋ\n限,15437,ㄒㄧㄢˋ\n現,15436,ㄒㄧㄢˋ\n線,15436,ㄒㄧㄢˋ\n憲,15000,ㄒㄧㄢˋ\n"
            "型,34993,ㄒㄧㄥˊ\n行,34993,ㄒㄧㄥˊ\n刑,34992,ㄒㄧㄥˊ\n形,34992,ㄒㄧㄥˊ\n邢,34990,ㄒㄧㄥˊ\n"
            "主,5413,ㄓㄨˇ\n煮,5412,ㄓㄨˇ\n拄,5412,ㄓㄨˇ\n", "tsi.csv")
        rows += zhuyin_db.parse_rows(HEADER + "行,0,ㄏㄤˊ\n", "word.csv")
        occurrences = zhuyin_db.parse_occurrences(
            "現 40718\n限 6209\n線 8770\n獻 2141\n憲 3000\n型 8593\n形 10460\n刑 1631\n邢 300\n行 43589\n主 35453\n煮 607\n")
        data = zhuyin_db.build_dictionary(rows, occurrences)

        def ordered(key):
            return sorted(((t, w) for (k, t), w in data.entries.items() if k == key), key=lambda p: (-p[1], p[0]))

        self.assertEqual(ordered("ㄒㄧㄢˋ"), [("現", 15437), ("線", 15437), ("限", 15436), ("獻", 15435), ("憲", 15000)])
        self.assertEqual(ordered("ㄒㄧㄥˊ"), [("形", 34993), ("行", 34993), ("型", 34992), ("刑", 34991), ("邢", 34990)])
        self.assertEqual(ordered("ㄓㄨˇ"), [("主", 5413), ("拄", 5412), ("煮", 5412)])
        self.assertEqual(data.reordered, 2)

    def test_output_is_byte_identical_and_readable(self):
        data = zhuyin_db.build_dictionary(
            zhuyin_db.parse_rows(HEADER + "你好,1227,ㄋㄧˇ ㄏㄠˇ\n你,500,ㄋㄧˇ\n好,400,ㄏㄠˇ\n", "tsi.csv"), {})
        with tempfile.TemporaryDirectory() as temporary:
            paths = [Path(temporary) / "a" / zhuyin_db.DATABASE_NAME, Path(temporary) / "b" / zhuyin_db.DATABASE_NAME]
            for path in paths:
                path.parent.mkdir()
                zhuyin_db.write(data, path, "0" * 40)
                textutil.freeze(path)
            self.assertEqual(paths[0].read_bytes(), paths[1].read_bytes())
            self.assertEqual(zhuyin_db.verify(paths[0], check_floors=False),
                             {"syllables": 2, "characters": 2, "phrases": 1})
            with self.assertRaisesRegex(ValueError, "below floor"):
                zhuyin_db.verify(paths[0])
            with closing(sqlite3.connect(paths[0])) as connection:
                metadata = dict(connection.execute("SELECT name, value FROM metadata"))
            self.assertEqual(metadata, {"format_version": "1", "source_commit": "0" * 40,
                                        "license": zhuyin_db.LICENSE_SPDX})

    def test_license_notice_ships_with_the_builder(self):
        text = zhuyin_db.LICENSE_SOURCE.read_text(encoding="utf-8")
        for needle in ("libchewing-data", "McBopomofo", "libtabe", "GNU LESSER GENERAL PUBLIC LICENSE"):
            self.assertIn(needle, text)


if __name__ == "__main__":
    unittest.main()

"""Build productive inflection statistics from the independent Tatoeba Japanese export.

Usage: python japanese_predicate_completion.py CORPUS.tsv.bz2 dict_japanese.dat id.def OUTPUT.inc
Use the same release dictionary, POS definitions, fugashi and UniDic as japanese_morphology.py
and japanese_context_ranking.py. Evaluation passages are never input to this generator.
"""
import argparse
import bz2
from collections import Counter
from functools import lru_cache
import hashlib
import json
import math
from pathlib import Path
import struct

from fugashi import Tagger
from japanese_corpus import hiragana
from japanese_morphology import edits, kana


def generate(source, dictionary, ids, output):
    data = dictionary.read_bytes()
    magic, _, count, matrix, _, tokens, _, strings, _ = struct.unpack_from("<8s4I4Q", data)
    pos = [line.split(" ", 1)[1].split(",") for line in ids.read_text(encoding="utf-8").splitlines()]
    if magic != b"MSJPDT1\0" or matrix != len(pos):
        raise ValueError("词典与词性表不匹配")
    classes = {}
    groups = [classes.setdefault(tuple(row[:6]), len(classes)) for row in pos]

    def token(i):
        a, al, b, bl, _, right, cost = struct.unpack_from("<IHIHHHi", data, tokens + 20*i)
        return data[strings+a:strings+a+al], data[strings+b:strings+b+bl], right, cost

    @lru_cache(None)
    def base_group(reading, surface, coarse):
        wanted, written = reading.encode(), surface.encode()
        lo, hi = 0, count
        while lo < hi:
            mid = (lo + hi) // 2
            if token(mid)[0] < wanted:
                lo = mid + 1
            else:
                hi = mid
        matches = []
        while lo < count:
            key, spelling, right, cost = token(lo)
            if key != wanted:
                break
            if spelling == written and pos[right][0] == coarse and (
                    coarse not in {"動詞", "形容詞"} or pos[right][5] == "基本形"):
                matches.append((cost, groups[right]))
            lo += 1
        return min(matches)[1] if matches else None

    tagger = Tagger()
    evidence = Counter()
    seen = set()
    with bz2.open(source, "rt", encoding="utf-8") as sentences:
        for line in sentences:
            _, language, text, *_ = line.rstrip("\r\n").split("\t")
            if language != "jpn" or text in seen:
                continue
            seen.add(text)
            words = list(tagger(text))
            for i, word in enumerate(words):
                f = word.feature
                coarse = f.pos1
                if coarse not in {"動詞", "形容詞", "形状詞", "名詞"} or i+1 >= len(words):
                    continue
                if words[i+1].feature.pos1 != "助動詞":
                    continue
                base, br, ar = f.orthBase, hiragana(f.kanaBase or ""), hiragana(f.kana or "")
                if not base or not br or not ar:
                    continue
                group = base_group(br, base, "名詞" if coarse == "形状詞" else coarse)
                if group is None:
                    continue
                inflects = coarse in {"動詞", "形容詞"}
                dr, ir = edits(br, ar, inflects)
                dw, iw = edits(base, word.surface, inflects)
                if not kana(dr + ir + dw + iw):
                    continue
                suffix = ""
                for following in words[i+1:i+6]:
                    if following.feature.pos1 != "助動詞" or not kana(following.surface):
                        break
                    suffix += following.surface
                    if (following.feature.cForm or "").split("-")[0] in {"終止形", "連体形", "意志推量形", "命令形"}:
                        evidence[group, dr, ir+suffix, dw, iw+suffix, len(ir+suffix)-len(following.surface)] += 1

    with output.open("w", encoding="utf-8", newline="\n") as out:
        print("// Generated from Tatoeba by japanese_predicate_completion.py; see THIRD_PARTY_NOTICES.txt.", file=out)
        print("// Source SHA-256:", hashlib.sha256(source.read_bytes()).hexdigest(), file=out)
        terminal_ids = [str(i) for i, row in enumerate(pos) if row[0] == "助動詞" and
                        (row[5] in {"基本形", "文語基本形"} or row[5].startswith("命令"))]
        print("constexpr unsigned short kTerminalAuxiliaryIds[] = {", file=out)
        for i in range(0, len(terminal_ids), 16):
            print("    " + ", ".join(terminal_ids[i:i+16]) + ",", file=out)
        print("};", file=out)
        print("constexpr MorphRule kPredicateRules[] = {", file=out)
        for (group, dr, ir, dw, iw, terminal_start), n in sorted(evidence.items()):
            if n >= 6 and 1 <= len(ir) <= 9:
                fields = ", ".join(json.dumps(s, ensure_ascii=False) for s in (dr, ir, dw, iw))
                print(f"    {{{group}, {fields}, {round(300 * math.log1p(n))}, {terminal_start}}},", file=out)
        print("};", file=out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("source", "dictionary", "ids", "output"):
        parser.add_argument(arg, type=Path)
    generate(**vars(parser.parse_args()))

"""Recover documented alternative readings missing from the shipped Mozc lexicon.

Input: jmdict-eng-3.6.2+20261201004531.json.zip (jmdict-simplified), model, output.
Reuse the known dictionary word's costs and POS. Skip restricted spellings and
readings flagged as irregular, obsolete or search-only.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import struct
import zipfile


def generate(archive, model, output):
    with zipfile.ZipFile(archive) as z:
        doc = json.loads(z.read(z.namelist()[0]))
    alternates = []
    wanted = set()
    for e in doc["words"]:
        if len(e["kana"]) < 2:
            continue
        for spelling in e["kanji"]:
            surface = spelling["text"]
            if spelling["tags"] or not re.fullmatch("[一-龯々ぁ-ゖ]{2,}", surface):
                continue
            readings = [r["text"] for r in e["kana"] if not r["tags"]
                        and re.fullmatch("[ぁ-ゖー]{2,}", r["text"])
                        and ("*" in r["appliesToKanji"] or surface in r["appliesToKanji"])]
            if len(readings) >= 2:
                alternates.append((surface, readings))
                wanted.update(readings)
    data = model.read_bytes()
    magic, _, count, _, _, tokens, _, strings, _ = struct.unpack_from("<8s4I4Q", data)
    if magic != b"MSJPDT1\0":
        raise ValueError("Unrecognized dictionary")
    wanted = {k.encode() for k in wanted}
    known = defaultdict(dict)
    for i in range(count):
        a,b,h,j,_,_,cost = struct.unpack_from("<IHIHHHi", data, tokens+i*20)
        reading = data[strings+a:strings+a+b]
        if reading in wanted:
            surface = data[strings+h:strings+h+j]
            row = known[reading]
            row[surface] = min(cost, row.get(surface, cost))
    aliases = set()
    for surface, readings in alternates:
        choices = [(known[r.encode()][surface.encode()], r) for r in readings if surface.encode() in known[r.encode()]]
        if not choices:
            continue
        _, base = min(choices)
        for r in readings:
            if surface.encode() not in known[r.encode()]:
                aliases.add((r, surface, base))
    header = "// Generated from JMdict (EDRDG). See THIRD_PARTY_NOTICES.txt.\n"
    with output.open("w", encoding="utf-8", newline="\n") as f:
        f.write(header)
        for row in sorted(aliases):
            f.write("{" + ", ".join(json.dumps(s, ensure_ascii=False) for s in row) + "},\n")
    print(len(aliases), "alternate readings")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("archive", "model", "output"):
        parser.add_argument(arg, type=Path)
    generate(**vars(parser.parse_args()))

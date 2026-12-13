"""Make deterministic keystroke replays from the annotated texts of Aozora Bunko.

Pass the original ruby ZIP, evaluation label, and output TSV. The text before
《》 supplies the reference spelling and the editor's ruby supplies its reading.
For both engines query each successive prefix, including unfinished consonants.
"""
import argparse
import hashlib
from pathlib import Path
import re
import zipfile

from japanese_eval_cases import romanize, spellings


def samples(archive, table, count):
    with zipfile.ZipFile(archive) as book:
        name, = [n for n in book.namelist() if n.lower().endswith(".txt")]
        text = book.read(name).decode("cp932")
    body = re.split(r"^-{20,}\s*$", text, flags=re.M)[-1].split("底本：")[0]
    body = re.sub(r"［＃[^］]*］", " ", body)
    groups = {"word": set(), "phrase": set()}
    for m in re.finditer(r"(?:｜)?([一-龯々]+)《([ぁ-ゖー]+)》([ぁ-ゖー]*)", body):
        base, ruby, tail = m.groups()
        for kind, ending in (("word", ""), ("phrase", tail)):
            if (kind == "phrase" and not ending) or not 2 <= len(ruby + ending) <= 12:
                continue
            raw = romanize(ruby + ending, table)
            if raw:
                groups[kind].add((raw, base + ending))
    for kind, group in groups.items():
        ordered = sorted(group, key=lambda pair: hashlib.sha256(repr(pair).encode()).digest())
        for raw, surface in ordered[:count]:
            yield kind, raw, surface


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("label")
    parser.add_argument("output", type=Path)
    parser.add_argument("--count", type=int, default=100, help="references per category")
    args = parser.parse_args()
    converter = Path(__file__).resolve().parents[2] / "engine/japanese/romaji_converter.cpp"
    table = spellings(converter)
    table["ん"] = "nn"
    old_kanji = set()
    variants = Path(__file__).resolve().parents[2] / "vendor/opencc/data/dictionary/JPShinjitaiCharacters.txt"
    for line in variants.read_text(encoding="utf-8").splitlines():
        if line.startswith("#") or "\t" not in line:
            continue
        modern, forms = line.split("\t", 1)
        old_kanji.update(ch for ch in forms.split() if ch != modern)
    with args.output.open("w", encoding="utf-8", newline="\n") as output:
        for kind, raw, surface in samples(args.archive, table, args.count):
            raw = re.sub(r"xtsu(?=([kstpbgdzj]))", lambda m: m.group(1), raw)
            variant = "/historical" if any(ch in old_kanji or ch in "ゐゑヰヱ" for ch in surface) else ""
            print(f"{args.label}{variant}/{kind}", raw, surface, sep="\t", file=output)

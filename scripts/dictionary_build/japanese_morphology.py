"""Learn kana ending changes and attached function words from Japanese-GSD and Mozc.

Usage: python japanese_morphology.py TRAIN.conllu dict_japanese.dat id.def OUTPUT.inc
The input split must be the training split. The binary model and POS definitions
must describe the same connection matrix. POS definitions used for the release:
https://github.com/google/mozc/blob/26a0f5ee9fafebf8524598194390d5510a51000c/src/data/dictionary_oss/id.def
SHA-256: 07a05a268c3783b7e02b36e4aa591555a2dd19a1f3c93891576740761c154f2d.
"""
import argparse
from collections import Counter, defaultdict
from functools import lru_cache
import json
import math
from pathlib import Path
import struct

from japanese_corpus import hiragana
from japanese_eval_cases import spellings, romanize


def kana(s):
    return all("ぁ" <= c <= "ゖ" or c == "ー" for c in s)


def sentences(path):
    sent = []
    for row in path.read_text(encoding="utf-8").splitlines() + [""]:
        if not row:
            if sent:
                yield sent
            sent = []
        elif row.split("\t", 1)[0].isdigit():
            sent.append(row.split("\t"))


def edits(base, surface, keep_final):
    shared = 0
    while shared < min(len(base), len(surface)) and base[shared] == surface[shared]:
        shared += 1
    if keep_final and base and kana(base[-1]):
        shared = min(shared, len(base) - 1)
    return base[shared:], surface[shared:]


def generate(train, model, ids, output):
    pos = [line.strip().split(" ", 1)[1].split(",") for line in ids.read_text(encoding="utf-8").splitlines()]
    data = model.read_bytes()
    magic, _, count, matrix, _, tokens, _, strings, _ = struct.unpack_from("<8s4I4Q", data)
    if magic != b"MSJPDT1\0" or matrix != len(pos):
        raise ValueError("词典与词性表不匹配")

    def token(i):
        a,b,h,j,left,right,cost = struct.unpack_from("<IHIHHHi", data, tokens + i * 20)
        return data[strings+a:strings+a+b], data[strings+h:strings+h+j], right, cost

    @lru_cache(None)
    def tags(reading, surface, coarse):
        key, written = reading.encode(), surface.encode()
        lo, hi = 0, count
        while lo < hi:
            mid = (lo + hi) // 2
            if token(mid)[0] < key:
                lo = mid + 1
            else:
                hi = mid
        candidates = []
        while lo < count:
            r, w, tag, cost = token(lo)
            if r != key:
                break
            if w == written and pos[tag][0] == coarse:
                candidates.append((cost, tag))
            lo += 1
        return [tag for _, tag in sorted(candidates)]

    table = spellings(Path(__file__).resolve().parents[2] / "engine/japanese/romaji_converter.cpp")
    classes = {}
    class_of = [classes.setdefault(tuple(p[:6]), len(classes)) for p in pos]
    rules = Counter()
    inflected = set()
    stem_slots = defaultdict(set)
    suffix_evidence = defaultdict(Counter)
    terminal_evidence = defaultdict(set)
    for sent in sentences(train):
        for index, head in enumerate(sent):
            if "UnidicInfo=" not in head[9]:
                continue
            info = head[9].split("UnidicInfo=", 1)[1].split("|")[0].split(",")
            if len(info) < 5:
                continue
            coarse = head[4].split("-")[0]
            if coarse == "形状詞":
                coarse = "名詞"
            if head[3] in {"AUX","ADP","PART","PUNCT","SCONJ","SYM"}:
                continue
            base, actual = info[3], head[1]
            br = hiragana(base) if kana(hiragana(base)) else hiragana(info[0])
            ar = hiragana(actual) if kana(hiragana(actual)) else (br if base == actual else hiragana(info[4]))
            if "ー" in ar and "ー" not in br:
                continue
            if not br or not ar or not kana(br + ar):
                continue
            inflects = coarse in {"動詞","形容詞"}
            bases = [t for t in tags(br, base, coarse) if not inflects or pos[t][5] == "基本形"]
            if not bases:
                continue
            base_id = bases[0]
            dr, ir = edits(br, ar, inflects)
            dw, iw = edits(base, actual, inflects)
            if not kana(dr + ir + dw + iw):
                continue
            template = (class_of[base_id], dr, ir, dw, iw)
            stems = tags(ar, actual, coarse)
            # The regular continuative stem accepts the same auxiliaries
            # across verb families. Euphonic stems have family-specific voicing.
            vowel = romanize(ar[-1], table)[-1:]
            slot = next(((coarse, pos[base_id][4], pos[t][5], vowel) for t in stems
                         if pos[t][5] == "連用形" and ar != br), None)
            if slot:
                stem_slots[template].add(slot)
            ending = ""
            grammatical = ar != br
            for following in [None] + sent[index+1:index+6]:
                if following:
                    dependent = inflects and not ending and "非自立可能" in following[4] and (
                        head[6] == following[0] or following[6] == head[0])
                    if (("BunsetuBILabel=B" in following[9] and not dependent)
                        or (following[3] not in {"AUX","ADP","SCONJ","PART"} and not dependent)
                        or not kana(following[1])):
                        break
                    grammatical |= not ending and (dependent or following[3] == "AUX")
                    # An inflected dependent also attests its own dictionary form.
                    # E.g. an adjective followed by なく supplies a negative paradigm.
                    if dependent or following[3] == "AUX":
                        u = following[9].partition("UnidicInfo=")[2].split("|")[0].split(",")
                        if len(u) > 3 and u[3] and kana(u[3]) and u[3] != following[1]:
                            rules[template, ending + u[3]] += 1
                            inflected.add((template, ending + u[3]))
                    ending += following[1]
                if not ending and ar == br:
                    continue
                rules[(template, ending)] += 1
                if grammatical:
                    inflected.add((template, ending))
                if ending and inflects and slot is not None:
                    stem_slots[template].add(slot)
                    suffix_evidence[slot][ending] += 1
                    terminal_evidence[slot, ending].add(br[-1])

    # Transfer endings between stems only when observed across several different
    # dictionary endings in the same inflectional slot. This keeps voiced sound
    # changes specific to the stems for which the corpus supplies evidence.
    for template, slots in stem_slots.items():
        for slot in slots:
            for ending, freq in suffix_evidence[slot].items():
                if len(terminal_evidence[slot, ending]) >= 2 and rules[template, ending] < 2:
                    rules[template, ending] = min(6, max(2, freq // 4))
    unique = Counter()
    for (template, ending), freq in rules.items():
        group, dr, ir, dw, iw = template
        r, w = ir + ending, iw + ending
        if freq >= 2 and r and len(r) <= 9:
            unique[group,dr,r,dw,w, bool(dr) or (template, ending) in inflected] += freq
    lines = ["// Generated by japanese_morphology.py from UD Japanese-GSD training data.",
             "// CC BY-SA 4.0; see THIRD_PARTY_NOTICES.txt.",
             "constexpr unsigned short kMorphClass[] = {"]
    for j in range(0,len(class_of),24):
        lines.append("    "+", ".join(map(str,class_of[j:j+24]))+",")
    lines += ["};", "constexpr MorphRule kMorphRules[] = {"]
    for (group,dr,r,dw,w,grammatical),freq in sorted(unique.items()):
        parts = ", ".join(json.dumps(s, ensure_ascii=False) for s in (dr,r,dw,w))
        lines.append(f"    {{{group}, {parts}, {round(180 * math.log1p(freq)) + 1800 * grammatical}}},")
    lines.append("};")
    output.write_text("\n".join(lines)+"\n",encoding="utf-8")
    print(len(unique), "rules")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("train","model","ids","output"):
        parser.add_argument(arg, type=Path)
    generate(**vars(parser.parse_args()))

"""Turn held-out Japanese-GSD sentences into repeatable romaji, reference text and category TSV."""
import argparse
import re
from pathlib import Path
from japanese_corpus import annotated_sentences


def spellings(converter):
    table = {}
    for spelling, kana in re.findall(r'\{"([a-z-]+)",\s*"([^"]+)"\}', converter.read_text(encoding="utf-8")):
        table.setdefault(kana, spelling)
    table["ん"] = "n'"
    table["っ"] = "xtsu"
    return table


def romanize(reading, table):
    result = []
    while reading:
        chunk = reading[:2] if reading[:2] in table else reading[:1]
        if chunk not in table:
            return ""
        result.append(table[chunk])
        reading = reading[len(chunk):]
    return "".join(result)


def cases(path, table):
    result = set()

    def add(kind, tokens):
        if not tokens or any(not token[1] for token in tokens):
            return
        word = "".join(token[0] for token in tokens)
        kana = "".join(token[1] for token in tokens)
        if not 2 <= len(kana) <= 24:
            return
        raw = romanize(kana, table)
        if raw:
            result.add((kind, raw, word))

    for sentence in annotated_sentences(path):
        phrases = []
        for token in sentence:
            if token[2] or not phrases:
                phrases.append([])
            phrases[-1].append(token)
            katakana = re.fullmatch("[ァ-ヶー]+", token[0])
            add("katakana" if katakana else "word", [token])
            if katakana and len(token[1]) >= 4 and token[1][-1] not in "ゃゅょぁぃぅぇぉっ":
                prefix = romanize(token[1][:-1], table)
                if prefix:
                    result.add(("completion", prefix, token[0]))
        for i, phrase in enumerate(phrases):
            if i + 1 < len(phrases):
                add("clause", phrase + phrases[i + 1])
    return sorted(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("corpus", type=Path)
    parser.add_argument("converter", type=Path, help="Use the baseline romaji table for both builds")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    rows = cases(args.corpus, spellings(args.converter))
    args.output.write_text("".join("\t".join(row) + "\n" for row in rows), encoding="utf-8")

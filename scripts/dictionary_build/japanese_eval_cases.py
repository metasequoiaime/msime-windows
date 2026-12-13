"""Turn held-out Japanese-GSD sentences into repeatable romaji, reference text and category TSV."""
import argparse
import hashlib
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


def passages(path, table):
    """Replay one contiguous passage per sentence, bounded at phrase boundaries."""
    result = set()
    for sentence in annotated_sentences(path):
        spans = []
        run = []
        for surface, kana, starts_phrase in sentence + [("", "", True)]:
            if not kana or (starts_phrase and sum(len(k) for _, k in run) >= 32):
                if run:
                    spans.append(run)
                    run = []
            if kana:
                run.append((surface, kana))
        span = max(spans, key=lambda s: sum(len(k) for _, k in s), default=[])
        reading = "".join(k for _, k in span)
        if not 12 <= len(reading) <= 56:
            continue
        raw = romanize(reading, table)
        if raw:
            result.add(("passage", raw, "".join(s for s, _ in span)))
    return sorted(result, key=lambda row: hashlib.sha256(row[1].encode()).digest())


def constructions(path, table):
    """Group held-out lexical compounds and inflections by the corpus POS annotations."""
    annotations = []
    tokens = []
    for line in path.read_text(encoding="utf-8").splitlines() + [""]:
        if not line:
            if tokens:
                annotations.append(tokens)
                tokens = []
            continue
        fields = line.split("\t")
        if fields[0].isdigit():
            tokens.append(fields)
    result = set()
    for sentence, tags in zip(annotated_sentences(path), annotations, strict=True):
        for i, head in enumerate(tags):
            if head[3] not in {"VERB", "ADJ", "NOUN", "PROPN"} or i + 1 >= len(tags):
                continue
            end = i + 1
            if head[7] == "compound" and head[6] == tags[end][0]:
                category = "compound"
                end += 1
            else:
                while end < len(tags) and tags[end][3] == "AUX":
                    end += 1
                if end == i + 1:
                    continue
                category = head[3] + "/" + "+".join(row[4] for row in tags[i+1:end])
            span = sentence[i:end]
            if all(kana for _, kana, _ in span):
                raw = romanize("".join(kana for _, kana, _ in span), table)
                if len(raw) >= 3:
                    result.add((category, raw, "".join(surface for surface, _, _ in span)))
    return sorted(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("corpus", type=Path)
    parser.add_argument("converter", type=Path, help="Use the baseline romaji table for both builds")
    parser.add_argument("output", type=Path)
    parser.add_argument("--passages", type=int, metavar="COUNT",
                        help="sample multi-phrase passages for per-keystroke replay")
    parser.add_argument("--constructions", action="store_true", help="replay compounds and auxiliary chains by POS")
    args = parser.parse_args()
    table = spellings(args.converter)
    if args.constructions:
        rows = constructions(args.corpus, table)
    elif args.passages is not None:
        rows = passages(args.corpus, table)[:args.passages]
    else:
        rows = cases(args.corpus, table)
    args.output.write_text("".join("\t".join(row) + "\n" for row in rows), encoding="utf-8")

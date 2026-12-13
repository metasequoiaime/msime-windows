"""Generate Japanese next-token statistics from a UD Japanese-GSD CoNLL-U training split."""
import argparse
import json
import math
import re
from japanese_corpus import annotated_sentences
from collections import Counter, defaultdict
from pathlib import Path


def build(path):
    transitions = defaultdict(Counter)

    def count(tokens):
        for pos, token in enumerate(tokens):
            if not token or any(ch.isascii() for ch in token):
                continue
            for size in range(1, min(4, pos) + 1):
                context = "".join(tokens[pos - size:pos])
                if len(context) <= 10 and all(not ch.isascii() for ch in context):
                    transitions[context][token] += 1

    for sentence in annotated_sentences(path):
        count([word for word, _, _ in sentence])

    for context, histogram in sorted(transitions.items()):
        token, frequency = min(histogram.items(), key=lambda item: (-item[1], item[0]))
        if frequency >= 2 and frequency / sum(histogram.values()) >= 0.25:
            yield context, token


def loanword_prefixes(path):
    counts = defaultdict(Counter)
    for sentence in annotated_sentences(path):
        for surface, _, _ in sentence:
            if re.fullmatch("[ァ-ヶー]{2,}", surface):
                for end in range(2, len(surface) + 1):
                    counts[surface[:end]][surface[end:]] += 1
    for prefix, options in sorted(counts.items()):
        ending, support = min(options.items(), key=lambda item: (-item[1], item[0]))
        if ending and len(ending) <= 4 and support >= 2 and support / sum(options.values()) >= 0.8:
            yield prefix, ending


def loanword_endings(path):
    # Count distinct spellings, including STOP. Repetition of one popular
    # brand must not create a supposedly productive spelling rule.
    words = {surface for sentence in annotated_sentences(path) for surface, _, _ in sentence
             if re.fullmatch("[ァ-ヶー]{3,}", surface)}
    histograms = defaultdict(Counter)
    for word in words:
        for end in range(2, len(word) + 1):
            for length in range(2, min(5, end) + 1):
                histograms[word[end - length:end]][word[end:]] += 1
    for context, counts in sorted(histograms.items()):
        ending, support = min(counts.items(), key=lambda item: (-item[1], item[0]))
        if sum(counts.values()) >= 4:
            # Store abstentions too: a more specific ambiguous or terminal
            # context must veto a general suffix rule.
            confident = support >= 4 and support / sum(counts.values()) >= 0.75
            yield context, ending if confident and len(ending) <= 4 else ""


def ranking(path):
    readings = defaultdict(Counter)
    pairs = defaultdict(Counter)
    for sentence in annotated_sentences(path):
        previous = ""
        for surface, reading, _ in sentence:
            if reading and len(reading) >= 2:
                readings[reading][surface] += 1
            if previous and reading:
                pairs[previous][surface] += 1
            previous = surface if reading else ""

    weights = {}
    for tag, counts, scale in [("r", readings, 350), ("p", pairs, 230)]:
        for context, entries in counts.items():
            total = sum(entries.values())
            for surface, count in entries.items():
                if count >= 2:
                    # Shrink sparse observations; cap the discount so the
                    # production lexicon and POS matrix still carry most weight.
                    confidence = count / (total + 2)
                    weights[tag, context, surface] = round(scale * confidence * min(4, math.log2(1 + count)))
    return sorted(weights.items())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("training", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    loan_file = args.output.with_name("japanese_loanword_model.inc")
    with loan_file.open("w", encoding="utf-8", newline="\n") as out:
        out.write("// Derived from UD Japanese-GSD r2.16, CC BY-SA 4.0. See THIRD_PARTY_NOTICES.txt.\n")
        for name, rows in [("kLoanwordPrefixes", loanword_prefixes(args.training)), ("kLoanwordEndings", loanword_endings(args.training))]:
            out.write("constexpr Transition " + name + "[] = {\n")
            for context, ending in rows:
                out.write("{%s, %s},\n" % (json.dumps(context, ensure_ascii=False), json.dumps(ending, ensure_ascii=False)))
            out.write("};\n")
    rank_file = args.output.with_name("japanese_ranking_model.inc")
    with rank_file.open("w", encoding="utf-8", newline="\n") as out:
        out.write("// Derived from UD Japanese-GSD r2.16, CC BY-SA 4.0. See THIRD_PARTY_NOTICES.txt.\n")
        weights = ranking(args.training)
        for tag, name in [("r", "kReadings"), ("p", "kPairs")]:
            out.write("constexpr Weight " + name + "[] = {\n")
            for (kind, context, word), bonus in weights:
                if kind == tag:
                    out.write("{%s, %s, %d},\n" % (json.dumps(context, ensure_ascii=False),
                                                   json.dumps(word, ensure_ascii=False), bonus))
            out.write("};\n")
    with args.output.open("w", encoding="utf-8", newline="\n") as out:
        out.write("// Generated from UD Japanese-GSD r2.16 (CC BY-SA 4.0).\n"
                  "// See THIRD_PARTY_NOTICES.txt and scripts/dictionary_build/japanese_completion.py.\n")
        for context, token in build(args.training):
            out.write("{%s, %s},\n" % (json.dumps(context, ensure_ascii=False),
                                        json.dumps(token, ensure_ascii=False)))

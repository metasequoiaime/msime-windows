"""Read surface tokens and orthographic kana from the Japanese-GSD CoNLL-U format."""
import re
from pathlib import Path


def hiragana(text):
    return "".join(chr(ord(ch) - 0x60) if "ァ" <= ch <= "ヶ" else ch for ch in text)


def annotated_sentences(path: Path):
    sentence = []
    for line in path.read_text(encoding="utf-8").splitlines() + [""]:
        if not line:
            if sentence:
                yield sentence
                sentence = []
            continue
        fields = line.split("\t")
        if not fields[0].isdigit():
            continue
        surface, misc = fields[1], fields[-1]
        match = re.search(r"(?:^|\|)UnidicInfo=([^|]+)", misc)
        info = match.group(1).split(",") if match else []
        kana = hiragana(surface)
        if not re.fullmatch(r"[ぁ-ゖー]+", kana):
            if len(info) < 5:
                kana = ""
            elif info[2] == info[3]:
                kana = hiragana(info[0])
            else:
                kana = hiragana(info[4])
                # Long vowels in a pronunciation can have several spellings.
                if "ー" in kana:
                    kana = ""
        if not re.fullmatch(r"[ぁ-ゖー]+", kana):
            kana = ""
        sentence.append((surface, kana, "BunsetuBILabel=B" in misc))

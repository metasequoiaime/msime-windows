#!/usr/bin/env python3
"""从 zh-CN.json 生成 zh-TW.json：OpenCC s2twp，再套台湾用语对照表，最后套逐键覆盖。

zh-TW.json 是生成物，不要手改。改界面文字只改 zh-CN.json，然后运行：

    pip install opencc==1.4.2          # 与 vendor/opencc 同一版本
    python i18n/sync_zh_tw.py          # 重新生成 zh-TW.json
    python i18n/sync_zh_tw.py --check  # 只检查是否最新（CI 用）

OpenCC 的 s2twp 只管字形和一部分台湾词汇，软件界面的惯用词（配置→設定、本地→本機、地址→位址……）
由 zh-TW-glossary.txt 补上；个别整句需要不同说法的键写进 zh-TW-overrides.json。
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOCALES = HERE / "locales"
SOURCE = LOCALES / "zh-CN.json"
TARGET = LOCALES / "zh-TW.json"
GLOSSARY = HERE / "zh-TW-glossary.txt"
OVERRIDES = HERE / "zh-TW-overrides.json"
OPENCC_VERSION = "1.4.2"
OPENCC_CONFIG = "s2twp"


def load_glossary(path: Path) -> dict[str, str]:
    """每行 `OpenCC 输出<Tab>台湾用词`，# 开头是注释。"""
    glossary: dict[str, str] = {}
    for line_no, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = raw.split("\t")
        if len(parts) != 2 or not parts[0]:
            raise ValueError(f"{path.name}: line {line_no} is not 'term<TAB>replacement'")
        term, replacement = parts[0].strip(), parts[1].strip()
        if term in glossary:
            raise ValueError(f"{path.name}: line {line_no}: {term!r} is listed twice")
        glossary[term] = replacement
    return glossary


def apply_glossary(text: str, glossary: dict[str, str], longest: int) -> str:
    """从左到右最长匹配替换；替换结果不再参与匹配。"""
    out: list[str] = []
    i = 0
    while i < len(text):
        for length in range(min(longest, len(text) - i), 0, -1):
            replacement = glossary.get(text[i:i + length])
            if replacement is not None:
                out.append(replacement)
                i += length
                break
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def make_converter():
    try:
        import opencc
    except ImportError:
        raise SystemExit(f"需要 OpenCC 的 Python 包：pip install opencc=={OPENCC_VERSION}")
    from importlib.metadata import version

    installed = version("opencc")
    if installed != OPENCC_VERSION:
        raise SystemExit(f"OpenCC 版本是 {installed}，生成 zh-TW.json 要求 {OPENCC_VERSION}（与 vendor/opencc 一致）")
    return opencc.OpenCC(OPENCC_CONFIG)


def build(source: dict[str, str], glossary: dict[str, str], overrides: dict[str, str], convert) -> dict[str, str]:
    unknown = sorted(set(overrides) - set(source))
    if unknown:
        raise ValueError(f"{OVERRIDES.name} has keys missing from zh-CN.json: {', '.join(unknown)}")
    longest = max((len(term) for term in glossary), default=0)
    result = {}
    for key, value in source.items():
        result[key] = overrides[key] if key in overrides else apply_glossary(convert(value), glossary, longest)
    return result


def render(catalog: dict[str, str]) -> str:
    return json.dumps(catalog, ensure_ascii=False, indent=2) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="不写文件，zh-TW.json 不是最新就失败")
    args = parser.parse_args()

    source = json.loads(SOURCE.read_text(encoding="utf-8"))
    glossary = load_glossary(GLOSSARY)
    overrides = json.loads(OVERRIDES.read_text(encoding="utf-8"))
    converter = make_converter()
    content = render(build(source, glossary, overrides, converter.convert))

    current = TARGET.read_text(encoding="utf-8") if TARGET.is_file() else ""
    if args.check:
        if current != content:
            print("i18n/locales/zh-TW.json 不是由 zh-CN.json 生成的最新版本；"
                  "运行 python i18n/sync_zh_tw.py 重新生成（不要手改 zh-TW.json）", file=sys.stderr)
            return 1
        print(f"zh-TW.json is up to date ({len(source)} keys, OpenCC {OPENCC_VERSION} {OPENCC_CONFIG})")
        return 0
    if current != content:
        TARGET.write_text(content, encoding="utf-8", newline="\n")
        print(f"wrote {TARGET.relative_to(HERE.parent)}")
    else:
        print("zh-TW.json already up to date")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Generate C++ compile-time i18n tables from i18n/locales/*.json.

Produces:
  - <out_dir>/msime_i18n/strings.h
  - <out_dir>/strings_table.cpp

Also validates key parity, key syntax, and placeholder parity across all locales.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

LOCALES = ("zh-CN", "zh-TW", "en-US")
KEY_RE = re.compile(r"^[a-z][a-z0-9_]*(?:\.[a-z0-9_]+)*$")
PLACEHOLDER_RE = re.compile(r"(?<!\{)\{([a-zA-Z0-9_.:+-]*)\}(?!\})")


def extract_placeholders(text: str) -> list[str]:
    # Ignore escaped braces {{ and }} by stripping pairs first.
    stripped = text.replace("{{", "").replace("}}", "")
    return sorted(PLACEHOLDER_RE.findall(stripped))


def load_and_validate(locales_dir: Path) -> tuple[list[str], dict[str, dict[str, str]]]:
    catalogs: dict[str, dict[str, str]] = {}
    errors: list[str] = []

    for locale in LOCALES:
        path = locales_dir / f"{locale}.json"
        if not path.is_file():
            errors.append(f"Missing locale file: {path}")
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except Exception as exc:  # noqa: BLE001
            errors.append(f"Invalid JSON in {path}: {exc}")
            continue
        if not isinstance(data, dict):
            errors.append(f"Top-level JSON must be an object in {path}")
            continue
        cleaned: dict[str, str] = {}
        for key, value in data.items():
            if not isinstance(key, str) or not KEY_RE.match(key):
                errors.append(f"Invalid key '{key}' in {path}")
                continue
            if not isinstance(value, str):
                errors.append(f"Value for '{key}' in {path} must be a string")
                continue
            cleaned[key] = value
        catalogs[locale] = cleaned

    if errors:
        raise ValueError("\n".join(errors))

    base_locale = LOCALES[0]
    base_keys = set(catalogs[base_locale].keys())
    for locale in LOCALES[1:]:
        other_keys = set(catalogs[locale].keys())
        missing = sorted(base_keys - other_keys)
        extra = sorted(other_keys - base_keys)
        if missing:
            errors.append(f"{locale}.json is missing {len(missing)} key(s): {missing[:10]}")
        if extra:
            errors.append(f"{locale}.json has {len(extra)} extra key(s): {extra[:10]}")

    if errors:
        raise ValueError("\n".join(errors))

    sorted_keys = sorted(base_keys)
    seen_enum_names: dict[str, str] = {}
    for key in sorted_keys:
        enum_name = key_to_enum(key)
        if enum_name in seen_enum_names:
            errors.append(f"Enum collision '{enum_name}' between '{seen_enum_names[enum_name]}' and '{key}'")
        seen_enum_names[enum_name] = key

        base_ph = extract_placeholders(catalogs[base_locale][key])
        for locale in LOCALES[1:]:
            other_ph = extract_placeholders(catalogs[locale][key])
            if other_ph != base_ph:
                errors.append(
                    f"Placeholder mismatch for '{key}' in {locale}.json: "
                    f"expected {base_ph}, got {other_ph}"
                )

    if errors:
        raise ValueError("\n".join(errors))

    return sorted_keys, catalogs


def key_to_enum(key: str) -> str:
    return key.replace(".", "_")


def escape_utf8_c_literal(text: str) -> str:
    # Emit pure-ASCII C string literal representing exact UTF-8 bytes so MSVC / GCC / Clang
    # produce identical UTF-8 bytes regardless of host codepage.
    out: list[str] = ['"']
    raw = text.encode("utf-8")
    prev_hex = False
    for b in raw:
        if b == 0x22:  # "
            out.append('\\"')
            prev_hex = False
        elif b == 0x5C:  # \
            out.append("\\\\")
            prev_hex = False
        elif b == 0x0A:
            out.append("\\n")
            prev_hex = False
        elif b == 0x0D:
            out.append("\\r")
            prev_hex = False
        elif b == 0x09:
            out.append("\\t")
            prev_hex = False
        elif 0x20 <= b <= 0x7E:
            ch = chr(b)
            if prev_hex and ch in "0123456789abcdefABCDEF":
                out.append('""')
            out.append(ch)
            prev_hex = False
        else:
            out.append(f"\\x{b:02x}")
            prev_hex = True
    out.append('"')
    return "".join(out)


def escape_utf16_c_literal(text: str) -> str:
    # Emit pure-ASCII wide string literal using exact UTF-16 code units.
    # For code units >= 0x80 we use \xNNNN with string splitting if followed by hex digit.
    out: list[str] = ['L"']
    raw = text.encode("utf-16-le")
    prev_hex = False
    for i in range(0, len(raw), 2):
        cu = raw[i] | (raw[i + 1] << 8)
        if cu == 0x22:
            out.append('\\"')
            prev_hex = False
        elif cu == 0x5C:
            out.append("\\\\")
            prev_hex = False
        elif cu == 0x0A:
            out.append("\\n")
            prev_hex = False
        elif cu == 0x0D:
            out.append("\\r")
            prev_hex = False
        elif cu == 0x09:
            out.append("\\t")
            prev_hex = False
        elif 0x20 <= cu <= 0x7E:
            ch = chr(cu)
            if prev_hex and ch in "0123456789abcdefABCDEF":
                out.append('" L"')
            out.append(ch)
            prev_hex = False
        else:
            out.append(f"\\x{cu:04x}")
            prev_hex = True
    out.append('"')
    return "".join(out)


def render_header(keys: list[str]) -> str:
    lines = [
        "#pragma once",
        "// Generated by i18n/generate.py from i18n/locales/*.json. Do not edit manually.",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace msime::i18n",
        "{",
        "enum class StringId : std::uint32_t",
        "{",
    ]
    for idx, key in enumerate(keys):
        lines.append(f"    {key_to_enum(key)} = {idx},")
    lines.extend(
        [
            f"    kCount = {len(keys)},",
            "};",
            "",
            "inline constexpr std::size_t kStringCount = static_cast<std::size_t>(StringId::kCount);",
            "} // namespace msime::i18n",
            "",
        ]
    )
    return "\n".join(lines)


def render_table_cpp(keys: list[str], catalogs: dict[str, dict[str, str]]) -> str:
    lines = [
        "// Generated by i18n/generate.py from i18n/locales/*.json. Do not edit manually.",
        '#include "msime_i18n/strings.h"',
        "",
        "#include <cstddef>",
        "",
        "namespace msime::i18n::detail",
        "{",
        "extern const char *const kStringKeys[] = {",
    ]
    for key in keys:
        lines.append(f"    {escape_utf8_c_literal(key)},")
    if not keys:
        lines.append('    "",')
    lines.append("};")
    lines.append("")

    for loc_idx, locale in enumerate(LOCALES):
        lines.append(f"static const char *const kUtf8_{loc_idx}[] = {{")
        for key in keys:
            lines.append(f"    {escape_utf8_c_literal(catalogs[locale][key])},")
        if not keys:
            lines.append('    "",')
        lines.append("};")
        lines.append("")

    lines.append("extern const char *const *const kUtf8Tables[3] = {")
    lines.append("    kUtf8_0,")
    lines.append("    kUtf8_1,")
    lines.append("    kUtf8_2,")
    lines.append("};")
    lines.append("")

    for loc_idx, locale in enumerate(LOCALES):
        lines.append(f"static const wchar_t *const kUtf16_{loc_idx}[] = {{")
        for key in keys:
            lines.append(f"    {escape_utf16_c_literal(catalogs[locale][key])},")
        if not keys:
            lines.append('    L"",')
        lines.append("};")
        lines.append("")

    lines.append("extern const wchar_t *const *const kUtf16Tables[3] = {")
    lines.append("    kUtf16_0,")
    lines.append("    kUtf16_1,")
    lines.append("    kUtf16_2,")
    lines.append("};")
    lines.append("} // namespace msime::i18n::detail")
    lines.append("")
    return "\n".join(lines)


def write_if_changed(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    encoded = content.encode("utf-8")
    if path.exists() and path.read_bytes() == encoded:
        return
    path.write_bytes(encoded)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--locales-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    args = parser.parse_args()

    try:
        keys, catalogs = load_and_validate(args.locales_dir)
    except ValueError as exc:
        print(f"i18n validation failed:\n{exc}", file=sys.stderr)
        return 1

    header = render_header(keys)
    source = render_table_cpp(keys, catalogs)

    write_if_changed(args.out_dir / "msime_i18n" / "strings.h", header)
    write_if_changed(args.out_dir / "strings_table.cpp", source)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

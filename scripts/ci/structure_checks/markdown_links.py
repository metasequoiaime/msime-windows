import posixpath
import re
import subprocess
from collections import namedtuple
from pathlib import Path
from urllib.parse import unquote

THIRD_PARTY = {"third_party", "vendor", "node_modules", "kenlm", "utfcpp", "googlepinyinime-rev"}
UNTOUCHED = ("CHANGELOG.md",)

Link = namedtuple("Link", "start end target")

_DESTINATION = r"<[^<>\n]*>|(?:[^()\s]|\([^()\s]*\))+"
_LINKS = (
    re.compile(rf"""\]\(\s*(?P<target>{_DESTINATION})(?:\s+(?:"[^"\n]*"|'[^'\n]*'))?\s*\)"""),
    re.compile(r"^ {0,3}\[(?!\^)[^\]\n]+\]:[ \t]*(?P<target><[^<>\n]*>|\S+)", re.M),
    re.compile(r"""<(?:a|img|source)\b[^<>]*?\s(?:href|src)\s*=\s*(?:"(?P<target>[^"\n]*)"|'(?P<single>[^'\n]*)')""", re.I),
)
_FENCE = re.compile(r"^[ \t]*(?:>[ \t]*)*(?:(?:[-*+]|\d+\.)[ \t]+)?(?P<fence>`{3,}(?=[^`]*$)|~{3,})")
_COMMENT = re.compile(r"<!--.*?-->", re.S)
_CODE_SPAN = re.compile(r"(?<!`)(`+)(?!`)(?:(?!\n[ \t]*\n).)+?(?<!`)\1(?!`)", re.S)
_EXTERNAL = re.compile(r"[A-Za-z][A-Za-z0-9+.-]*:|//")
_HEADING = re.compile(r"^ {0,3}#{1,6}[ \t]+(.*?)(?:[ \t]+#+)?[ \t]*$", re.M)
_EXPLICIT_ANCHOR = re.compile(r"""<[A-Za-z][^<>]*?\s(?:id|name)\s*=\s*["']([^"']+)["']""")


def listed_files(root):
    done = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
        capture_output=True,
    )
    if done.returncode == 0:
        names = done.stdout.decode("utf-8").split("\0")
    else:
        names = [path.relative_to(root).as_posix() for path in Path(root).rglob("*")]
    return sorted(
        name
        for name in set(names)
        if name and not THIRD_PARTY.intersection(name.split("/")) and (Path(root) / name).is_file()
    )


def is_checked_markdown(relative):
    return relative.endswith(".md") and relative not in UNTOUCHED


def _blank(text):
    return re.sub(r"[^\n]", " ", text)


def _without_blocks(text):
    lines, fence = text.split("\n"), ""
    for number, line in enumerate(lines):
        if fence:
            if re.fullmatch(rf"[ \t>]*{fence[0]}{{{len(fence)},}}\s*", line):
                fence = ""
        elif opening := _FENCE.match(line):
            fence = opening["fence"]
        else:
            continue
        lines[number] = _blank(line)
    return _COMMENT.sub(lambda match: _blank(match.group()), "\n".join(lines))


def links(text):
    prose = _CODE_SPAN.sub(lambda match: _blank(match.group()), _without_blocks(text))
    found = []
    for pattern in _LINKS:
        for match in pattern.finditer(prose):
            group = "target" if match["target"] is not None else "single"
            start, end = match.span(group)
            if text[start:end].startswith("<") and text[start:end].endswith(">"):
                start, end = start + 1, end - 1
            found.append(Link(start, end, text[start:end]))
    return sorted(found)


def split_target(target):
    path = re.split(r"[?#]", target, maxsplit=1)[0]
    return path, target[len(path) :]


def resolve(source, target):
    if _EXTERNAL.match(target):
        return None
    path = unquote(split_target(target)[0])
    if not path:
        return source
    if path.startswith("/"):
        return posixpath.normpath(path.lstrip("/") or ".")
    return posixpath.normpath(posixpath.join(posixpath.dirname(source), path))


def anchor_of(target):
    fragment = split_target(target)[1].partition("#")[2]
    return unquote(fragment)


def _slug(heading):
    parts = re.split(r"(`[^`]*`)", heading)
    for index in range(0, len(parts), 2):
        parts[index] = re.sub(r"<[^<>]*>", "", re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", parts[index]))
    return re.sub(r"[^\w\- ]", "", "".join(parts).strip().lower()).replace(" ", "-")


def anchors(text):
    prose = _without_blocks(text)
    found = set(_EXPLICIT_ANCHOR.findall(prose))
    for heading in _HEADING.findall(prose):
        slug = _slug(heading)
        candidate, number = slug, 0
        while candidate in found:
            number += 1
            candidate = f"{slug}-{number}"
        found.add(candidate)
    return found

import re
from functools import cache
from pathlib import Path

CPP_SUFFIXES = (".cpp", ".h")
EXCLUDED_DIRECTORIES = ("tests", "third_party")

_TOKEN = re.compile(
    r"""(?P<line_comment>//[^\n]*)
      |(?P<block_comment>/\*.*?\*/)
      |(?P<raw>\b(?:u8|u|U|L)?R"(?P<delimiter>[^()\\\s]{0,16})\(.*?\)(?P=delimiter)")
      |(?P<string>"(?:\\.|[^"\\\n])*")
      |(?P<number>\b\d[\w']*)
      |(?P<char>'(?:\\.|[^'\\\n])*')""",
    re.S | re.X,
)

_STRUCTURE = re.compile(r""""(?:\\.|[^"\\\n])*"|\b\d[\w']*|'(?:\\.|[^'\\\n])*'|[{}()\[\],]""")


def _blank(text):
    return re.sub(r"[^\n]", " ", text)


@cache
def strip_comments(text):
    def replace(match):
        if match.group("line_comment") or match.group("block_comment"):
            return _blank(match.group())
        if match.group("raw"):
            return '""' + _blank(match.group()[2:])
        return match.group()

    return _TOKEN.sub(replace, text)


class MissingSource(OSError):
    def __init__(self, relative):
        super().__init__(f"找不到 {relative}")
        self.relative = relative


last_read = []


def read(root, relative):
    last_read[:] = [relative]
    path = Path(root) / relative
    if not path.is_file():
        raise MissingSource(relative)
    return path.read_text(encoding="utf-8-sig", errors="replace")


def read_code(root, relative):
    return strip_comments(read(root, relative))


def code_files(root, *directories):
    for directory in directories:
        if not (Path(root) / directory).is_dir():
            raise MissingSource(directory)
        for path in sorted((Path(root) / directory).rglob("*")):
            relative = path.relative_to(root)
            if path.suffix in CPP_SUFFIXES and not set(EXCLUDED_DIRECTORIES).intersection(relative.parts):
                yield relative.as_posix()


def line_of(text, offset):
    return text.count("\n", 0, offset) + 1


def closing_brace(code, opening):
    depth = 0
    for match in _STRUCTURE.finditer(code, opening):
        if match.group() == "{":
            depth += 1
        elif match.group() == "}":
            depth -= 1
            if depth == 0:
                return match.start()
    raise ValueError(f"第 {line_of(code, opening)} 行的花括号没有闭合")


def split_top_level(code):
    parts, depth, start = [], 0, 0
    for match in _STRUCTURE.finditer(code):
        token = match.group()
        if token in ("{", "(", "["):
            depth += 1
        elif token in ("}", ")", "]"):
            depth -= 1
        elif token == "," and depth == 0:
            parts.append((start, code[start : match.start()]))
            start = match.end()
    parts.append((start, code[start:]))
    return [(offset, part) for offset, part in parts if part.strip()]


def function_body(code, signature):
    for match in re.finditer(signature, code):
        opening = code.find("{", match.end())
        if opening >= 0 and ";" not in code[match.end() : opening]:
            return opening + 1, code[opening + 1 : closing_brace(code, opening)]
    return None

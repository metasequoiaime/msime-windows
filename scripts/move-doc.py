import argparse
import posixpath
import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import quote

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent / "ci"))

from structure_checks.markdown_links import UNTOUCHED, links, listed_files, resolve, split_target

REPOSITORY = "metasequoiaime/MSIME-Windows"
_OWN_URL = re.compile(
    rf"(?:github\.com/(?:{REPOSITORY}|%s|\$\{{?GH_REPO\}}?)/(?:blob|tree|raw)|raw\.githubusercontent\.com/{REPOSITORY})/[^/\s]+/$",
    re.I,
)
_RELATIVE_OR_VARIABLE = re.compile(r"(?:(?:^|[^A-Za-z0-9_./\\-])|[})][/\\]|\$\w+[/\\])(?:\.\.?[/\\])+$|(?:[})]|\$\w+)[/\\]$")
_ENCODINGS = ((b"\xff\xfe", "utf-16-le"), (b"\xfe\xff", "utf-16-be"))


class Refused(Exception):
    pass


def git(root, *arguments):
    return subprocess.run(["git", "-C", str(root), *arguments], capture_output=True, encoding="utf-8")


def repository_path(path):
    normalized = posixpath.normpath(path.replace("\\", "/"))
    if posixpath.isabs(normalized) or Path(normalized).drive or normalized.split("/")[0] in ("..", "."):
        raise Refused(f"{path} 在仓库之外；路径从仓根写起")
    return normalized


def validate(root, old, new):
    if git(root, "ls-files", "--error-unmatch", "--", f":(literal){old}").stdout.splitlines() != [old] or not (root / old).is_file():
        raise Refused(f"{old} 不是版本库里的一份文件")
    if (root / new).exists() or git(root, "ls-files", "--", f":(literal){new}").stdout:
        raise Refused(f"{new} 已经存在")
    for parent in (root / new).parents:
        if parent.exists() and not parent.is_dir():
            raise Refused(f"{parent} 不是目录，放不进去")


def decode(data):
    for mark, encoding in _ENCODINGS:
        if data.startswith(mark):
            return data.decode(encoding), encoding
    if b"\0" in data:
        return None, None
    try:
        return data.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        return None, None


def link_edits(text, source, old, new):
    moved_source = new if source == old else source
    for link in links(text):
        path = split_target(link.target)[0]
        target = resolve(source, link.target)
        if target is None or not path:
            continue
        moved_target = new if target == old else target
        if (source, target) == (moved_source, moved_target):
            continue
        if path.startswith("/"):
            replacement = f"/{moved_target}"
        else:
            replacement = posixpath.relpath(moved_target, posixpath.dirname(moved_source) or ".")
            if path.endswith("/"):
                replacement += "/"
        if resolve(moved_source, path) == moved_target:
            continue
        if "%" in path:
            replacement = quote(replacement, safe="/")
        yield link.start, link.start + len(path), replacement


def mention_edits(root, text, source, old, new):
    directories = source.split("/")[:-1]
    shadowed = any((root / "/".join(directories[:depth]) / old).is_file() for depth in range(1, len(directories) + 1))
    pattern = re.escape(old).replace("/", r"[/\\]")
    for match in re.finditer(rf"{pattern}(?![A-Za-z0-9_-]|\.[A-Za-z0-9_])", text):
        before = text[max(0, match.start() - 200) : match.start()]
        if re.search(r"[A-Za-z0-9_.\\/-]$", before):
            if not (_RELATIVE_OR_VARIABLE.search(before) or _OWN_URL.search(before)):
                continue
        elif shadowed:
            continue
        separator = "\\" if "\\" in match.group() else "/"
        yield match.start(), match.end(), new.replace("/", separator)


def rewritten(root, text, source, old, new):
    edits = []
    if source.endswith(".md"):
        edits = list(link_edits(text, source, old, new))
    taken = [(link.start, link.end) for link in links(text)] if source.endswith(".md") else []
    edits += [
        edit
        for edit in mention_edits(root, text, source, old, new)
        if not any(edit[0] < end and start < edit[1] for start, end in taken)
    ]
    for start, end, replacement in sorted(edits, reverse=True):
        text = text[:start] + replacement + text[end:]
    return text, len(edits)


def plan(root, old, new):
    changes, unreadable = {}, []
    for relative in listed_files(root):
        if relative in UNTOUCHED:
            continue
        data = (root / relative).read_bytes()
        text, encoding = decode(data)
        if text is None:
            if old.encode("utf-8") in data:
                unreadable.append(relative)
            continue
        changed, count = rewritten(root, text, relative, old, new)
        if count:
            changes[new if relative == old else relative] = (changed.encode(encoding), count)
    return changes, unreadable


def move(root, old, new):
    validate(root, old, new)
    changes, unreadable = plan(root, old, new)
    (root / new).parent.mkdir(parents=True, exist_ok=True)
    done = git(root, "mv", "--", old, new)
    if done.returncode:
        raise Refused(f"git mv 失败：{done.stderr.strip()}")
    for relative, (data, _) in changes.items():
        (root / relative).write_bytes(data)
    return changes, unreadable


def report(old, new, changes, unreadable):
    print(f"移动：{old} -> {new}")
    for relative, (_, count) in sorted(changes.items()):
        print(f"改了 {relative}（{count} 处）")
    for relative in unreadable:
        print(f"没改 {relative}：提到了 {old}，但不是 UTF-8 文本，手工处理")
    print("仓库之外指向旧地址的链接会断（带锚点的也一样），到别的仓库里改：")
    for branch in ("develop", "main"):
        print(f"  https://github.com/{REPOSITORY}/blob/{branch}/{old}")
    print(f"  https://raw.githubusercontent.com/{REPOSITORY}/<分支>/{old}")


def main(argv=None):
    parser = argparse.ArgumentParser(description="移动一份文档，同时改掉仓库里指向它的链接和路径")
    parser.add_argument("old", help="现在的路径，从仓根写起")
    parser.add_argument("new", help="新路径，从仓根写起")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    arguments = parser.parse_args(argv)
    try:
        old, new = repository_path(arguments.old), repository_path(arguments.new)
        report(old, new, *move(arguments.root.resolve(), old, new))
    except Refused as refusal:
        print(f"没有移动：{refusal}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    sys.exit(main())

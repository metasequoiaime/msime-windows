import os
import posixpath
from functools import cache

from .markdown_links import anchor_of, anchors, is_checked_markdown, links, listed_files, resolve
from .report import Violation
from .sources import line_of, read

BROKEN = "doc-link-broken"
UNINDEXED = "doc-not-indexed"
AT_ROOT = "doc-at-docs-root"
RULES = (BROKEN, UNINDEXED, AT_ROOT)
NO_BASELINE = RULES

DOCS = "docs"
INDEX = "README.md"
AT_DOCS_ROOT = (
    "README.md",
    "AGENTS.md",
    "spec.md",
    "glossary.md",
    "code-signing-policy.md",
    "custom-shuangpin.example.toml",
)


def check(root):
    files = listed_files(root)
    return [*_broken_links(root, files), *_unindexed(root, files), *_extra_at_root(files)], []


def _broken_links(root, files):
    @cache
    def names(directory):
        try:
            return frozenset(os.listdir(root / directory))
        except (FileNotFoundError, NotADirectoryError):
            return frozenset()

    def exists(relative):
        parts = [] if relative == "." else relative.split("/")
        return all(part in names("/".join(parts[:index])) for index, part in enumerate(parts))

    @cache
    def anchors_of(relative):
        return anchors(read(root, relative))

    for source in filter(is_checked_markdown, files):
        text = read(root, source)
        for link in links(text):
            target = resolve(source, link.target)
            if target is None:
                continue
            anchor = anchor_of(link.target)
            if not exists(target):
                problem = f"链接 {link.target} 指向的文件不存在（大小写也要一致）"
            elif anchor and target.endswith(".md") and anchor not in anchors_of(target):
                problem = f"链接 {link.target} 的锚点在目标文档里没有对应的标题"
            else:
                continue
            yield Violation(
                BROKEN,
                source,
                line_of(text, link.start),
                problem,
                "改成现在的相对路径和标题锚点；移动文档用 scripts/move-doc.py，它会把链接一起改掉",
            )


def _unindexed(root, files):
    @cache
    def listed_in(index):
        if index not in files:
            return frozenset()
        return frozenset(resolve(index, link.target) for link in links(read(root, index)))

    for relative in files:
        directory, name = posixpath.split(relative)
        if relative.startswith(f"{DOCS}/") and name.endswith(".md") and relative != f"{DOCS}/{INDEX}":
            index = posixpath.join(posixpath.dirname(directory) if name == INDEX else directory, INDEX)
            if relative not in listed_in(index):
                yield Violation(UNINDEXED, relative, 1, f"{index} 里没有指向这份文档的一行", f"在 {index} 加一行链到它")


def _extra_at_root(files):
    for relative in files:
        directory, name = posixpath.split(relative)
        if directory == DOCS and name not in AT_DOCS_ROOT:
            yield Violation(
                AT_ROOT,
                relative,
                1,
                "docs/ 第一层不放新文件",
                "给用户的放 docs/guide/，给改代码和发版的人的放 docs/development/，只和一个组件有关的放组件目录",
            )

import unittest

from . import docs_layout
from .sandbox import SandboxTest

BROKEN = "doc-link-broken"
UNINDEXED = "doc-not-indexed"
AT_ROOT = "doc-at-docs-root"

GUIDE = "docs/guide/a.md"
BODY = """# 甲

## 环境要求

## 在Windows中启用水杉

## 图片模式（mode = "image"）

## 词表外字符与 `<unk>`

## [链接标题](../README.md)

## 重复

## 重复

<a id="hand-made"></a>

```powershell
# 代码里的井号不是标题
```
"""


class DocsLayout(SandboxTest):
    check = docs_layout
    sample = {
        "README.md": "# 仓\n\n[甲](docs/guide/a.md#环境要求)\n![图](docs/images/p.png)\n",
        "docs/README.md": "# 索引\n\n[规则](AGENTS.md) [子目录](guide/README.md)\n",
        "docs/AGENTS.md": "# 放哪\n",
        "docs/images/p.png": "p",
        "docs/guide/README.md": "# 给用户\n\n| [a.md](a.md) | 甲 |\n",
        GUIDE: BODY,
    }

    def assert_link(self, addition, probe, message=()):
        with self.subTest(addition=addition), self.appended(GUIDE, addition):
            self.assert_red(BROKEN, GUIDE, probe, message=message)

    def assert_allowed(self, addition):
        with self.subTest(addition=addition), self.appended(GUIDE, addition):
            self.assert_green()

    def test_a_missing_target_is_red_in_every_link_syntax(self):
        for addition in (
            "[乙](gone.md)\n",
            "![图](../images/gone.png)\n",
            '<img src="../images/gone.png" width="3">\n',
            "<a href='gone.md'>乙</a>\n",
            "[乙]: gone.md\n",
            '[乙](<gone file.md> "标题")\n',
            "[乙](/docs/gone.md)\n",
            "[乙](../../../outside.md)\n",
            "[带 `代码` 的字](gone.md)\n",
        ):
            self.assert_link(addition, "gone" if "gone" in addition else "outside")

    def test_a_target_spelled_in_another_case_is_red(self):
        self.assert_link("[乙](A.md)\n", "A.md")

    def test_a_missing_anchor_is_red_here_and_across_files(self):
        self.assert_link("[乙](#没有这一节)\n", "没有这一节", message=("锚点",))
        self.assert_link("[乙](../README.md#没有这一节)\n", "没有这一节")
        self.assert_link("[乙](#代码里的井号不是标题)\n", "代码里的井号")
        self.assert_link("[乙](#重复-2)\n", "重复-2")

    def test_anchors_follow_github(self):
        for anchor in (
            "甲",
            "在windows中启用水杉",
            "图片模式mode--image",
            "词表外字符与-unk",
            "链接标题",
            "重复",
            "重复-1",
            "hand-made",
            "%E7%94%B2",
        ):
            self.assert_allowed(f"[乙](#{anchor})\n")

    def test_what_is_not_a_link_into_the_repository_is_allowed(self):
        for addition in (
            "[乙](https://example.com/gone.md) [丙](mailto:a@example.com) <https://example.com>\n",
            "`[乙](gone.md)` 和 `` `x` [丙](gone.md) ``\n",
            "~~~\n[乙](gone.md)\n~~~\n",
            "<!-- [乙](gone.md) -->\n",
            "[^1]: 脚注\n",
            "[目录](../guide/) [图](../images/p.png) [根](/README.md)\n",
        ):
            self.assert_allowed(addition)

    def test_third_party_copies_and_the_changelog_are_not_checked(self):
        for relative in (
            "engine/ngram/kenlm/README.md",
            "engine/utfcpp/README.md",
            "engine/googlepinyinime-rev/README.md",
            "engine/voice/third_party/x/README.md",
            "CHANGELOG.md",
        ):
            self.write(relative, "[乙](gone.md)\n")
        self.assert_green()

    def test_a_document_without_a_line_in_its_index_is_red(self):
        self.write("docs/guide/b.md", "# 乙\n")
        self.assert_red(UNINDEXED, "docs/guide/b.md", "乙")
        with self.edited("docs/guide/README.md", "甲 |\n", "甲 |\n[别处](../../README.md) `b.md`\n"):
            self.assert_red(UNINDEXED, "docs/guide/b.md", "乙")
        with self.edited("docs/guide/README.md", "甲 |\n", "甲 |\n| [b.md](b.md) | 乙 |\n"):
            self.assert_green()

    def test_a_subdirectory_without_an_index_is_red(self):
        self.write("docs/new/deeper/c.md", "# 丙\n")
        self.assert_red(UNINDEXED, "docs/new/deeper/c.md", "丙")

    def test_a_subdirectory_index_missing_from_the_index_above_is_red(self):
        self.write("docs/new/README.md", "# 新目录\n")
        self.assert_red(UNINDEXED, "docs/new/README.md", "新目录")
        with self.edited("docs/README.md", "[规则]", "[新](new/README.md) [规则]"):
            self.assert_green()

    def test_only_the_listed_files_may_sit_at_the_docs_root(self):
        for relative in ("docs/spec.md", "docs/glossary.md", "docs/code-signing-policy.md", "docs/custom-shuangpin.example.toml"):
            self.write(relative, "# 固定\n")
        with self.edited("docs/README.md", "[规则]", "[s](spec.md) [g](glossary.md) [c](code-signing-policy.md) [规则]"):
            self.assert_green()
        for relative in ("docs/extra.md", "docs/extra.toml"):
            self.write(relative, "# 多的\n")
            with self.edited("docs/README.md", "[规则]", "[多](extra.md) [规则]") if relative.endswith(".md") else self.appended("docs/README.md", "\n"):
                self.assert_red(AT_ROOT, relative, "多的")
            (self.root / relative).unlink()


if __name__ == "__main__":
    unittest.main()

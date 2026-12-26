import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from . import docs_layout
from .runner import main

SCRIPT = Path(__file__).resolve().parents[2] / "move-doc.py"
OLD = "docs/old.md"
NEW = "docs/guide/new.md"

SAMPLE = {
    "README.md": "[看 docs/old.md](docs/old.md#节) <a href=\"./docs/old.md\">x</a>\n\n[引]: docs/old.md\n",
    "CHANGELOG.md": "docs/old.md [x](docs/old.md)\n",
    "docs/README.md": "[旧](old.md) [子](guide/README.md)\n",
    "docs/guide/README.md": "# 给用户\n",
    OLD: (
        "# 旧\n\n## 节\n\n[自己](old.md#节) [本节](#节) [索引](README.md) [外](https://example.com/old.md)\n"
        "![图](images/p.png)\n<img src=\"images/p.png\">\n[根](../README.md) [目录](../server/) [根起](/README.md)\n"
        "[码]: ../tools/a.cpp\n\n```\n[示例](images/p.png)\n```\n"
    ),
    "docs/images/p.png": "p",
    "tools/a.cpp": (
        "// 见 docs/old.md。\n"
        "// https://github.com/metasequoiaime/MSIME-Windows/blob/develop/docs/old.md#节\n"
        "// https://github.com/other/project/blob/main/docs/old.md\n"
        "// app/docs/old.md msime-docs/old.md docs/old.md.bak docs/old.mdx old.md docs/older.md old\n"
        "auto a = \"${ROOT}/../docs/old.md\"; auto b = L\"docs\\old.md\";\r\n"
    ),
    "server/AGENTS.md": "[本组件](docs/old.md) `docs/old.md`\n",
    "server/docs/old.md": "# 同名\n",
    "server/note.txt": "docs/old.md https://github.com/metasequoiaime/MSIME-Windows/blob/main/docs/old.md ../docs/old.md\n",
}


class MoveDoc(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        for relative, text in SAMPLE.items():
            path = self.root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode("utf-8"))
        self.git("init", "-q")
        self.git("config", "core.autocrlf", "false")
        self.git("add", "-A")
        self.git("-c", "user.name=t", "-c", "user.email=t@example.com", "commit", "-qm", "init")

    def git(self, *arguments):
        done = subprocess.run(["git", "-C", str(self.root), *arguments], capture_output=True, encoding="utf-8", check=True)
        return done.stdout

    def move(self, old, new):
        return subprocess.run(
            [sys.executable, "-X", "utf8", str(SCRIPT), "--root", str(self.root), old, new],
            capture_output=True,
            encoding="utf-8",
        )

    def read(self, relative):
        return (self.root / relative).read_bytes().decode("utf-8")

    def snapshot(self):
        return {
            path.relative_to(self.root).as_posix(): path.read_bytes()
            for path in self.root.rglob("*")
            if path.is_file() and ".git" not in path.parts
        }

    def moved(self):
        done = self.move(OLD, NEW)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        return done.stdout

    def test_links_into_and_out_of_the_moved_document_follow_it(self):
        self.moved()
        self.assertEqual(
            self.read("README.md"),
            "[看 docs/guide/new.md](docs/guide/new.md#节) <a href=\"docs/guide/new.md\">x</a>\n\n[引]: docs/guide/new.md\n",
        )
        self.assertEqual(self.read("docs/README.md"), "[旧](guide/new.md) [子](guide/README.md)\n")
        self.assertEqual(
            self.read(NEW),
            "# 旧\n\n## 节\n\n[自己](new.md#节) [本节](#节) [索引](../README.md) [外](https://example.com/old.md)\n"
            "![图](../images/p.png)\n<img src=\"../images/p.png\">\n[根](../../README.md) [目录](../../server/) [根起](/README.md)\n"
            "[码]: ../../tools/a.cpp\n\n```\n[示例](images/p.png)\n```\n",
        )
        self.assertFalse((self.root / OLD).exists())

    def test_only_the_whole_path_from_the_repository_root_is_rewritten(self):
        self.moved()
        self.assertEqual(
            self.read("tools/a.cpp"),
            "// 见 docs/guide/new.md。\n"
            "// https://github.com/metasequoiaime/MSIME-Windows/blob/develop/docs/guide/new.md#节\n"
            "// https://github.com/other/project/blob/main/docs/old.md\n"
            "// app/docs/old.md msime-docs/old.md docs/old.md.bak docs/old.mdx old.md docs/older.md old\n"
            "auto a = \"${ROOT}/../docs/guide/new.md\"; auto b = L\"docs\\guide\\new.md\";\r\n",
        )
        self.assertEqual(
            self.read("server/note.txt"),
            "docs/old.md https://github.com/metasequoiaime/MSIME-Windows/blob/main/docs/guide/new.md ../docs/guide/new.md\n",
        )
        self.assertEqual(self.read("server/AGENTS.md"), SAMPLE["server/AGENTS.md"])
        self.assertEqual(self.read("CHANGELOG.md"), SAMPLE["CHANGELOG.md"])

    def test_history_follows_and_the_report_names_what_breaks_elsewhere(self):
        output = self.moved()
        self.assertRegex(self.git("diff", "--cached", "-M", "--name-status"), rf"(?m)^R\d+\t{OLD}\t{NEW}$")
        for fragment in ("tools/a.cpp", "docs/README.md", f"github.com/metasequoiaime/MSIME-Windows/blob/develop/{OLD}", f"/blob/main/{OLD}"):
            self.assertIn(fragment, output)

    def test_the_moved_tree_keeps_every_link(self):
        (self.root / "docs/guide/README.md").write_text("[新](new.md)\n", encoding="utf-8")
        (self.root / "server/AGENTS.md").write_text("[本组件](docs/old.md)\n", encoding="utf-8")
        self.moved()
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = main(["--root", str(self.root)], checks=(docs_layout,))
        broken = [line for line in output.getvalue().splitlines() if "[doc-link-broken]" in line]
        self.assertEqual((code, broken), (0, []), output.getvalue())

    def test_refusals_leave_the_tree_alone(self):
        (self.root / "docs/untracked.md").write_text("x\n", encoding="utf-8")
        (self.root / "docs/guide/taken.md").write_text("x\n", encoding="utf-8")
        before = self.snapshot()
        for old, new, reason in (
            (OLD, "docs/README.md", "已经存在"),
            (OLD, "docs/guide/taken.md", "已经存在"),
            ("docs/untracked.md", NEW, "版本库"),
            ("docs/gone.md", NEW, "版本库"),
            ("docs/images", "docs/pictures", "版本库"),
            (OLD, "../outside.md", "仓库之外"),
            (OLD, "README.md/new.md", "不是目录"),
        ):
            with self.subTest(old=old, new=new):
                done = self.move(old, new)
                self.assertEqual(done.returncode, 1, done.stdout + done.stderr)
                self.assertIn(reason, done.stderr)
                self.assertEqual(self.snapshot(), before)


if __name__ == "__main__":
    unittest.main()

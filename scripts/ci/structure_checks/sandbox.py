import contextlib
import io
import re
import tempfile
import unittest
from collections import namedtuple
from pathlib import Path

from .runner import BASELINE, main

Reported = namedtuple("Reported", "origin path line rule message fix")
_REPORTED = re.compile(r"^（(.+?)）([^:\n]+):(\d+): \[([\w-]+)\] (.*)\n    改法：(.*)$", re.M)
_MENTIONED_PATH = re.compile(r"(?<![\w./-])(?:server|windows|engine|installer|scripts|ui)/(?:[\w.-]+/)*[\w-]*(?:\.\w+)*")
REPOSITORY = Path(__file__).resolve().parents[3]
TO_BE_CREATED = ("engine/contracts/tip_identity.h",)


class SandboxTest(unittest.TestCase):
    check = None
    sample = {}

    def setUp(self):
        if self.check is None:
            self.skipTest("基类")
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        for relative, text in self.sample.items():
            self.write(relative, text)
        self.write(BASELINE, "{}")
        self.run_checks("--update-baseline")

    def write(self, relative, text):
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    def read(self, relative):
        return (self.root / relative).read_text(encoding="utf-8")

    def run_checks(self, *arguments):
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = main(["--root", str(self.root), *arguments], checks=(self.check,))
        return code, output.getvalue()

    @contextlib.contextmanager
    def edited(self, relative, old, new):
        original = self.read(relative)
        self.assertIn(old, original, f"{relative} 里找不到注入点")
        self.write(relative, original.replace(old, new, 1))
        try:
            yield
        finally:
            self.write(relative, original)

    def appended(self, relative, addition):
        text = self.read(relative)
        return self.edited(relative, text, text + addition)

    def assert_red(self, rule, relative, probe, fix=(), message=()):
        lines = self.read(relative).split("\n")
        line = max(number for number, text in enumerate(lines, 1) if probe in text)
        code, output = self.run_checks()
        self.assertEqual(code, 1, output)
        found = [Reported(*match.groups()) for match in _REPORTED.finditer(output)]
        at_line = [item for item in found if (item.rule, item.path, int(item.line)) == (rule, relative, line)]
        self.assertTrue(at_line, f"没有报出 {relative}:{line}: [{rule}]\n{output}")
        for item in found:
            for mentioned in _MENTIONED_PATH.findall(f"{item.message} {item.fix}"):
                self.assertTrue(mentioned in TO_BE_CREATED or (REPOSITORY / mentioned).exists(), f"[{item.rule}] 的报错提到不存在的路径 {mentioned}")
        for fragment in fix:
            self.assertIn(fragment, at_line[0].fix)
        for fragment in message:
            self.assertIn(fragment, at_line[0].message)
        return found

    def assert_green(self):
        code, output = self.run_checks()
        self.assertEqual(code, 0, output)
        return output

    def assert_cannot_run(self, *fragments):
        code, output = self.run_checks()
        self.assertEqual(code, 1, output)
        for fragment in ("结构检查无法运行", *fragments):
            self.assertIn(fragment, output)

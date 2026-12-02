"""Check the production uninstall wiring that the silent-uninstall probe cannot reach."""

from pathlib import Path
import re
import unittest


SCRIPT = (Path(__file__).resolve().parents[1] / "msime_setup.iss").read_text(encoding="utf-8")


def function_body(name: str, kind: str = "function") -> str:
    signature = f"{kind} {name}("
    if signature not in SCRIPT:
        raise AssertionError(f"msime_setup.iss has no `{signature}`")
    start = SCRIPT.index(signature)
    return SCRIPT[start : SCRIPT.index("\nend;", start)]


class UninstallKeepDataTests(unittest.TestCase):
    def setUp(self):
        self.body = function_body("CurUninstallStepChanged", "procedure")
        self.on_uninstall = self.body[
            self.body.index("if CurUninstallStep = usUninstall then") : self.body.index(
                "else if CurUninstallStep = usPostUninstall then"
            )
        ]

    def test_uninstall_step_decides_before_touching_anything(self):
        decision = "UninstallRemovesDataDir := UninstallShouldRemoveDataDir(ResolvePreviousDataDir);"
        self.assertIn("UninstallRemovesDataDir: Boolean;", SCRIPT)
        self.assertEqual(self.on_uninstall.count(decision), 1, "usUninstall must make the decision exactly once")
        before_decision = self.on_uninstall[: self.on_uninstall.index(decision)]
        self.assertEqual(
            before_decision[before_decision.index("begin") + len("begin") :].strip(),
            "",
            "the decision must be the first statement of the usUninstall branch",
        )
        self.assertLess(
            self.on_uninstall.index(decision),
            self.on_uninstall.index("ClearOurInputMethodOverride;"),
        )
        self.assertLess(
            self.on_uninstall.index(decision),
            self.on_uninstall.index("StopImeProcesses;"),
        )

    def test_kept_data_dir_still_loses_runtime_items(self):
        self.assertEqual(self.body.count("RemoveRuntimeAppDataItems("), 1)
        self.assertRegex(
            self.body,
            r"if UninstallRemovesDataDir then\s+RemoveDataDir\(ResolvePreviousDataDir\)\s+"
            r"else\s+RemoveRuntimeAppDataItems\(ResolvePreviousDataDir\);",
        )


if __name__ == "__main__":
    unittest.main()

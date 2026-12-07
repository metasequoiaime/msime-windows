"""Check the production uninstall wiring that the silent-uninstall probe cannot reach."""

from pathlib import Path
import re
import unittest


SCRIPT = (Path(__file__).resolve().parents[1] / "msime_setup.iss").read_text(encoding="utf-8")

DELETION_CALL = re.compile(r"\b(TryDeleteTree|DelTree|DeleteFile|RemoveDir|RemoveDataDir)\(")
REMOVE_DATA_DIR_CALL = re.compile(r"(?<!procedure )(?<![A-Za-z])RemoveDataDir\(")
GUARD = (
    r"if UninstallRemovesDataDir or \(not IsPathInside\(ResolvePreviousDataDir, "
    r"ExpandConstant\('\{commonappdata\}\\metasequoiaime'\)\)\) then\s+"
    r"TryDeleteTree\(ExpandConstant\('\{commonappdata\}\\metasequoiaime'\)\);"
)


def function_body(name: str, kind: str = "function") -> str:
    signature = f"{kind} {name}("
    if signature not in SCRIPT:
        raise AssertionError(f"msime_setup.iss has no `{signature}`")
    start = SCRIPT.index(signature)
    return SCRIPT[start : SCRIPT.index("\nend;", start)]


def deletion_calls(body: str):
    for match in DELETION_CALL.finditer(body):
        name = match.group(1)
        args = body[match.end() : body.index(";", match.end())]
        yield name, args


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

    def test_uninstall_steps_call_remove_data_dir_once_and_only_under_the_decision(self):
        self.assertEqual(len(REMOVE_DATA_DIR_CALL.findall(self.body)), 1)
        self.assertRegex(
            self.body,
            r"if UninstallRemovesDataDir then\s+(begin\s+)?RemoveDataDir\(ResolvePreviousDataDir\)",
        )

    def test_kept_data_dir_still_loses_runtime_items(self):
        self.assertEqual(self.body.count("RemoveRuntimeAppDataItems("), 1)
        self.assertRegex(
            self.body,
            r"if UninstallRemovesDataDir then\s+RemoveDataDir\(ResolvePreviousDataDir\)\s+"
            r"else\s+RemoveRuntimeAppDataItems\(ResolvePreviousDataDir\);",
        )

    def test_commonappdata_tree_is_deleted_once_across_the_uninstall_steps_and_guarded(self):
        hits = [name for name, args in deletion_calls(self.body) if "commonappdata" in args.lower()]
        self.assertEqual(len(hits), 1)
        self.assertRegex(self.body, GUARD)


if __name__ == "__main__":
    unittest.main()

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
    match = re.search(rf"^{kind} {re.escape(name)}(?:[(;:])", SCRIPT, re.MULTILINE)
    if not match:
        raise AssertionError(f"msime_setup.iss has no `{kind} {name}`")
    start = match.start()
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

    def test_datadir_is_recorded_per_user_in_hkcu_not_hklm(self):
        registry_section = SCRIPT[SCRIPT.index("[Registry]") : SCRIPT.index("[Code]")]
        self.assertNotRegex(
            registry_section,
            r"Root:\s*HKLM;[^\n]*ValueName:\s*\"DataDir\"",
            "DataDir must not be written machine-wide to HKLM",
        )
        resolve_body = function_body("ResolvePreviousDataDir", "function")
        self.assertIn("ResolveSessionUserSid", resolve_body)
        self.assertIn("IsInsideAnotherUsersProfile", resolve_body)
        self.assertLess(
            resolve_body.index("HKU"),
            resolve_body.index("HKLM"),
            "ResolvePreviousDataDir must prefer HKU/HKCU before falling back to legacy HKLM",
        )
        record_body = function_body("RecordDataDirForUser", "procedure")
        self.assertIn("ResolveSessionUserSid", record_body)
        self.assertIn("seed-version.txt", record_body)
        self.assertIn("RegDeleteValue(HKLM, 'Software\\Metasequoia\\MetasequoiaIME', 'DataDir')", record_body)
        clear_body = function_body("ClearDataDirForUser", "procedure")
        self.assertIn("ResolveSessionUserSid", clear_body)
        self.assertNotIn(
            "ShellExecAsOriginalUser",
            clear_body,
            "Inno Setup forbids ShellExecAsOriginalUser during Uninstall",
        )
        self.assertIn("RecordDataDirForUser;", function_body("CurStepChanged", "procedure"))
        self.assertIn("ClearDataDirForUser;", self.on_uninstall)

    def test_shared_seed_files_are_installed_under_program_files(self):
        files_section = SCRIPT[SCRIPT.index("[Files]") : SCRIPT.index("[Icons]")]
        self.assertIn(r'{commonpf64}\metasequoiaime\seed\app_data', files_section)
        self.assertIn(r'{commonpf64}\metasequoiaime\seed\dictionary_source', files_section)
        self.assertIn(r'{commonpf64}\metasequoiaime\seed\skins\default', files_section)


if __name__ == "__main__":
    unittest.main()

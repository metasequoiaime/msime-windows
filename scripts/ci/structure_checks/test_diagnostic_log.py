from structure_checks import diagnostic_log
from structure_checks.sandbox import SandboxTest

SERVER = "server/src/ipc/event_listener_pipes.cpp"
HOST = "windows/src/IPC/Ipc.cpp"
RULE = "diagnostic-log-raw-key"
LABEL = "engine/contracts/diagnostic_key_label.h"


class DiagnosticLog(SandboxTest):
    check = diagnostic_log
    sample = {
        SERVER: "void Read()\n{\n}\n",
        HOST: "void Send()\n{\n}\n",
    }

    def assert_key_value(self, relative, addition, probe):
        with self.subTest(addition=addition), self.appended(relative, addition):
            self.assert_red(RULE, relative, probe, fix=("FanyImeDiagnosticKey::Label", LABEL))

    def assert_allowed(self, relative, addition):
        with self.subTest(addition=addition), self.appended(relative, addition):
            self.assert_green()

    def test_a_key_field_in_a_log_format_is_red(self):
        for addition, probe in (
            ('CAND_DIAG_LOGF(L"received keycode=0x{:X}", value);\n', "received"),
            ('CAND_DIAG_LOGF(L"received wch=U+{:04X}", value);\n', "received"),
            ('auto line = fmt::format(L"[trace] vk=0x{:02X} "\n                        L"seq={}", a, b);\n', "vk="),
            ('spdlog::info("scancode={}", value);\n', "scancode="),
        ):
            self.assert_key_value(SERVER, addition, probe)
            self.assert_key_value(HOST, addition, probe)

    def test_a_key_value_handed_to_a_log_entry_is_red(self):
        for entry in (
            "DIAG_LOGF",
            "CAND_DIAG_LOGF",
            "FTB_DIAG_LOGF",
            "DiagnosticLog::Write",
            "DiagnosticLog::WriteTsf",
            "QueueTsfDiagnosticLog",
            "QueueTsfHostWindowDiagnostic",
            "DebugTsfKeyLatency",
            "_DebugCompositionRecovery",
        ):
            self.assert_key_value(SERVER, f'{entry}(L"got {{}}",\n    pipeData.keycode);\n', "pipeData.keycode")

    def test_every_spelling_of_a_key_value_is_red(self):
        for name in ("key.wch", "static_cast<unsigned>(_wch)", "translatedWch", "vk", "code", "_uCode", "scanCode"):
            self.assert_key_value(HOST, f'QueueTsfDiagnosticLog(fmt::format(L"k {{}}", {name}));\n', "QueueTsf")

    def test_the_label_is_allowed_and_a_raw_value_beside_it_is_not(self):
        label = 'DIAG_LOGF(L"key={}", FanyImeDiagnosticKey::Label(pipeData.keycode, static_cast<wchar_t>(wch)));\n'
        self.assert_allowed(SERVER, label)
        self.assert_key_value(
            SERVER,
            'DIAG_LOGF(L"key={} {}", FanyImeDiagnosticKey::Label(keycode, wch), keycode);\n',
            "DIAG_LOGF",
        )

    def test_what_does_not_reach_a_log_is_allowed(self):
        for addition in (
            "DebugTsfIssue47(L\"stage\", id, code, wch, category, function, 1, composing, 0, S_OK);\n",
            'FANY_IPC_LOGF(L"keycode={}, wch={}", keycode, wch);\n',
            "HandleKey(keycode, wch);\n",
            'DIAG_LOGF(L"error code={} keys={}", response.code_point, keycodes.size());\n',
            '// DIAG_LOGF(L"keycode={}", keycode);\n',
            'DIAG_LOGF(L"keycode wch ) (", length);\nSend(keycode);\n',
        ):
            self.assert_allowed(SERVER, addition)

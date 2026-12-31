from structure_checks import boundaries
from structure_checks.runner import BASELINE
from structure_checks.sandbox import SandboxTest

HOST = "windows/src/Utils/FanyUtils.cpp"
CLIPBOARD = "server/src/clipboard/clipboard_history.cpp"
PRESENTER = "server/src/window/candidate_presenter.cpp"
WINDOW = "server/src/window/ime_windows_candidate.cpp"
CLIENT = "server/src/cloud/tencent_tmt.cpp"
PROXY = "server/src/utils/network_proxy.cpp"
IPC = "server/src/ipc/ipc.cpp"
WATCHDOG = "server/src/watchdog/main.cpp"
GUIDS = "windows/src/Global/Globals.cpp"
SKIN = "server/src/skin/candidate_skin_catalog.cpp"
PANEL = "server/src/utils/surface_theme_config.cpp"
TRAITS = "engine/core/candidate_traits.h"
RANKING = "engine/quanpin/ranking.cpp"


class Boundaries(SandboxTest):
    check = boundaries
    sample = {
        "installer/default_config/config.default.toml": "[general]\na = 1\n\n[utility]\nb = 1\n",
        "engine/contracts/windows_ipc.h": "struct Message\n{\n};\n",
        HOST: """std::filesystem::path SharedConfigPath()
{
    return directory / L"config.toml";
}

void Read()
{
    auto stock = SharedConfigPath();
}
""",
        WINDOW: "void Paint()\n{\n}\n",
        CLIPBOARD: 'void Parse()\n{\n    bool in = line == "[utility]";\n}\n',
        PRESENTER: "void Show()\n{\n    SetCandidateWindowPhase(phase);\n}\n",
        CLIENT: "void Send()\n{\n    CURL *curl = curl_easy_init();\n    NetworkProxy::ApplyToCurl(curl);\n}\n",
        PROXY: "void Open()\n{\n    WinHttpOpen(agent);\n}\n",
        IPC: "namespace\n{\nint g_stock = 0;\n}\n",
        WATCHDOG: "int main()\n{\n}\n",
        GUIDS: "const CLSID tip = {0xe3062e9a, 0, 0, {0}};\n",
        SKIN: "void Scan()\n{\n}\n",
        TRAITS: "bool a = s == CandidateSource::Emoji || s == CandidateSource::Symbol || s == CandidateSource::Kaomoji;\n",
        RANKING: "void Rank()\n{\n}\n",
    }

    def assert_new(self, relative, addition, rule, fix):
        with self.appended(relative, addition):
            self.assert_red(rule, relative, addition.strip().split("\n")[-1], fix=(fix,))

    def assert_ignored(self, relative, addition):
        with self.appended(relative, addition):
            self.assertNotIn("只提示", self.assert_green())

    def test_candidate_sources_listed_by_hand(self):
        comparisons = (
            "bool a = s == CandidateSource::Emoji || s == CandidateSource::Symbol ||\n"
            "         s == CandidateSource::Kaomoji;\n"
        )
        braced = "auto a = {CandidateSource::Emoji, CandidateSource::Symbol, CandidateSource::Kaomoji};\n"
        switch = (
            "void F(CandidateSource s)\n{\n    switch (s)\n    {\n"
            "    case CandidateSource::Emoji:\n        return;\n"
            "    case CandidateSource::Symbol:\n        return;\n"
            "    case CandidateSource::Kaomoji:\n        return;\n    }\n}\n"
        )
        for relative in (RANKING, PRESENTER):
            for addition, probe in (
                (comparisons, "bool a ="),
                (braced, "auto a ="),
                (switch, "case CandidateSource::Emoji"),
            ):
                with self.subTest(relative=relative, probe=probe), self.appended(relative, addition):
                    self.assert_red("candidate-source-list", relative, probe, fix=(TRAITS,))

    def test_naming_one_or_two_sources_is_not_a_classification(self):
        self.assert_ignored(RANKING, "bool a = s == CandidateSource::Emoji || s == CandidateSource::Symbol;\n")
        self.assert_ignored(RANKING, "auto a = CandidateSource::Emoji;\nauto b = CandidateSource::Symbol;\n")
        self.assert_ignored(RANKING, "// CandidateSource::Emoji CandidateSource::Symbol CandidateSource::Kaomoji\n")

    def test_host_gains_a_config_read(self):
        for addition in ("auto probe = SharedConfigPath();\n", 'auto probe = directory / L"config.toml";\n'):
            with self.subTest(addition):
                self.assert_new(HOST, addition, "host-reads-config", "engine/contracts/windows_ipc.h")

    def test_config_parsed_outside_the_module(self):
        for addition in (
            "auto probe = toml::parse(text);\n",
            "auto probe = toml::parse_file(path);\n",
            'bool probe = line == "[general]";\n',
        ):
            with self.subTest(addition):
                self.assert_new(PRESENTER, addition, "config-parsed-outside-module", "server/src/config/")

    def test_skin_parsing_and_help_text_are_not_config_parsing(self):
        self.assert_ignored(SKIN, "auto probe = toml::parse(text);\n")
        self.assert_ignored(PRESENTER, 'auto probe = L"[general]"; bool other = line == "[not_a_section]";\n')
        self.assert_ignored(PRESENTER, "void Check() { (void)toml::parse(text); }\n")
        self.assert_ignored(PRESENTER, "void Check() { static_cast<void>(toml::parse(text)); }\n")
        self.write(PANEL, 'bool Read() { return line == "[general]"; }\n')
        self.assert_green()

    def test_moving_stock_between_files_is_not_new(self):
        with self.edited(IPC, "int g_stock = 0;\n", ""):
            with self.edited(HOST, "    auto stock = SharedConfigPath();\n", ""):
                self.write("windows/src/Utils/Moved.cpp", "auto moved = SharedConfigPath();\n")
                self.assertIn("分布有变化", self.assert_green())
                self.run_checks("--update-baseline")
                self.assertIn("Moved.cpp", self.read(BASELINE))
                self.assertIn("host-reads-config=1", self.assert_green())

    def test_guid_moved_to_the_shared_header_is_fine(self):
        self.write("engine/contracts/tip_identity.h", "const CLSID tip = {0xe3062e9a, 0, 0, {0}};\n")
        self.assert_green()

    def test_request_without_proxy(self):
        for addition in (
            "CURL *probe = curl_easy_init();\n",
            'HINTERNET probe = WinHttpOpen(L"x", 0, nullptr, nullptr, 0);\n',
            'HINTERNET probe = InternetOpenW(L"x", 0, nullptr, nullptr, 0);\n',
            "HRESULT probe = URLDownloadToFileW(nullptr, url, file, 0, nullptr);\n",
        ):
            with self.subTest(addition):
                self.assert_new(CLIENT, addition, "outbound-bypasses-proxy", "server/src/utils/network_proxy.h")

    def test_request_with_proxy_is_fine(self):
        self.assert_ignored(CLIENT, "CURL *probe = curl_easy_init(); NetworkProxy::ApplyToCurl(probe);\n")
        self.assert_ignored(CLIENT, "auto probe = WinHttpOpenRequest(connection);\n")

    def test_candidate_phase_gains_a_writer(self):
        for relative in (WINDOW, IPC):
            for addition in (
                "FanyNamedPipe::SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Shown);\n",
                "auto probe = [] { Pages().pages.SetPhase(FanyImeIpc::WindowPhase::Hidden); };\n",
            ):
                with self.subTest(relative + addition), self.appended(relative, addition):
                    self.assert_red(
                        "candidate-phase-write", relative, addition.strip(),
                        fix=(PRESENTER, "server/src/ipc/ 不在窗口线程，不要直接调它们", "WithdrawCandidateWindow"),
                    )

    def test_a_tab_separated_reply_is_built_or_split_by_hand(self):
        for relative in (IPC, HOST):
            for addition in (
                'auto probe = raw + L"\\t" + word;\n',
                "auto probe = raw + L'\\t' + word;\n",
                'auto probe = L"\\t\\t\\t0";\n',
                "auto probe = data.find(L'\\t');\n",
                'auto probe = remaining + L"\\x09" + word;\n',
            ):
                with self.subTest(relative + addition):
                    self.assert_new(
                        relative, addition, "tab-format-outside-contract", "engine/contracts/creating_word_payload.h"
                    )

    def test_narrow_tabs_and_escaped_backslashes_are_not_wire_formats(self):
        self.assert_ignored(IPC, "void Check() { bool probe = ch == ' ' || ch == '\\t'; }\n")
        self.assert_ignored(IPC, 'void Check() { auto probe = L"C:\\\\temp"; auto other = L"\\n"; }\n')
        self.assert_ignored(IPC, "// L'\\t'\n")

    def test_the_contract_and_other_server_code_may_use_tabs(self):
        self.write("engine/contracts/creating_word_payload.h", "constexpr wchar_t kSeparator = L'\\t';\n")
        self.assert_ignored(PRESENTER, "auto probe = L'\\t';\n")

    def test_a_candidate_phase_value_changes_in_place(self):
        self.write(WINDOW, "void Hide() { SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Hidden); }\n")
        self.write(BASELINE, "{}")
        self.run_checks("--update-baseline")
        self.assert_green()
        self.write(WINDOW, "void Hide() { SetCandidateWindowPhase(FanyImeIpc::WindowPhase::Shown); }\n")
        self.assert_red("candidate-phase-write", WINDOW, "WindowPhase::Shown", fix=(PRESENTER,))
        self.run_checks("--update-baseline")
        self.assert_red("candidate-phase-write", WINDOW, "WindowPhase::Shown", fix=(PRESENTER,))

    def test_the_presenter_owns_the_candidate_phase(self):
        self.assert_ignored(PRESENTER, "void Withdraw() { SetCandidateWindowPhase(phase); }\n")

    def test_declaring_and_reading_the_candidate_phase_is_fine(self):
        self.assert_ignored(IPC, "void SetCandidateWindowPhase(FanyImeIpc::WindowPhase phase);\n")
        self.assert_ignored(WINDOW, "bool probe = IsCandidateWindowOnScreen() && pages.Phase() == phase;\n")

    def test_ipc_posts_another_candidate_hide(self):
        for addition in (
            "void Probe() { PostMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0); }\n",
            "void Probe() { SendMessageW(::global_hwnd,\n    WM_HIDE_MAIN_WINDOW, 0, 0); }\n",
            "void Probe() { PostWindowMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0); }\n",
        ):
            with self.subTest(addition), self.appended(IPC, addition):
                self.assert_red(
                    "candidate-hide-post", IPC, addition.split("(::global_hwnd")[0].split("{ ")[1],
                    fix=("DismissCandidateWindow", "server/src/ipc/event_listener_internal.h"),
                )

    def test_handling_the_hide_message_is_not_posting_it(self):
        self.assert_ignored(WINDOW, "void Probe() { PostMessage(hwnd, WM_HIDE_MAIN_WINDOW, 0, 0); }\n")
        self.assert_ignored(IPC, "bool Probe(UINT message) { return message == WM_HIDE_MAIN_WINDOW; }\n")

    def test_the_ui_reaches_into_the_engine_session(self):
        for relative in (WINDOW, PROXY):
            for addition in (
                "auto probe = GlobalIme::composition;\n",
                "auto probe = typing::Session().english_input_mode();\n",
                "auto probe = g_inputSession->get_quanpin();\n",
                "auto probe = Global::candidate_ui.page_index;\n",
            ):
                with self.subTest(relative + addition), self.appended(relative, addition):
                    self.assert_red(
                        "ui-reads-engine-session", relative, addition.strip(),
                        fix=("server/src/typing/published_composition.h", "server/src/typing/composition_view.h"),
                    )

    def test_the_worker_owns_the_engine_session(self):
        self.assert_ignored(IPC, "void Probe() { auto probe = GlobalIme::composition; auto other = g_inputSession.get(); }\n")
        self.assert_ignored(WINDOW, "auto probe = Global::published_composition.Load();\n")

    def test_a_line_identical_to_stock_is_still_listed(self):
        with self.appended(HOST, "void More()\n{\n    auto stock = SharedConfigPath();\n}\n"):
            self.assert_red(
                "host-reads-config", HOST, "auto stock",
                fix=(
                    "engine/contracts/windows_ipc.h",
                    "server/src/ipc/event_listener_pipes.cpp",
                    "server/src/window/ime_windows_candidate.cpp",
                    "windows/src/Global/HostState.h",
                    "windows/src/IPC/HostSettingFrames.cpp",
                ),
            )
            self.assertIn("同样内容有 2 处，其中 1 处是新增", self.run_checks()[1])

    def test_declaring_the_shared_config_path_is_not_a_read(self):
        declaration = "std::filesystem::path SharedConfigPath();\n"
        self.assert_ignored(HOST, "namespace probe\n{\n" + declaration + "}\n")
        self.write("windows/src/Utils/Shared.cpp", 'auto SharedConfigPath()\n{\n    return directory / L"config.toml";\n}\n')
        self.assert_green()
        self.write("windows/src/Utils/FanyUtils.h", declaration)
        self.assert_green()
        with self.edited(HOST, "std::filesystem::path SharedConfigPath()\n{", declaration + "std::filesystem::path SharedConfigPath()\n{"):
            self.assert_green()

    def test_a_forward_declaration_does_not_claim_the_next_body(self):
        declared = "std::filesystem::path SharedConfigPath();\nvoid Other()\n{\n}\n\nstd::filesystem::path SharedConfigPath()"
        with self.edited(HOST, "std::filesystem::path SharedConfigPath()", declared):
            self.assert_green()

    def test_a_broken_rule_is_named_and_the_others_still_run(self):
        self.write(HOST, "std::filesystem::path SharedConfigPath()\n{\n")
        with self.appended(WINDOW, "SetCandidateWindowPhase(phase);\n"):
            code, output = self.run_checks()
        self.assertEqual(code, 1, output)
        self.assertIn(f"host-reads-config 在 {HOST} 上出错", output)
        self.assertIn(f"{WINDOW}:", output)
        self.assertIn("不是你改的文件，先看 develop 的 CI 是否也红", output)

    def test_host_requests_are_sent_by_the_server(self):
        self.write("windows/src/Utils/Fetch.cpp", "auto probe = WinHttpOpen(agent);\n")
        self.assert_red(
            "outbound-bypasses-proxy", "windows/src/Utils/Fetch.cpp", "WinHttpOpen", fix=("宿主不发网络请求，交给 Server",)
        )

    def test_guid_copied(self):
        for addition in (
            "constexpr CLSID probe = {0xE3062E9A, 0, 0, {0}};\n",
            'auto probe = L"{4d59b1b4-d503-44ae-9259-bad9bb2778ab}";\n',
        ):
            with self.subTest(addition):
                self.assert_new(WATCHDOG, addition, "tip-guid-copy", GUIDS)

    def test_comments_are_ignored(self):
        self.assert_ignored(
            IPC,
            "// int g_probe = 0; SharedConfigPath() curl_easy_init() 0xe3062e9a\n"
            "/* ::is_global_wnd_cand_shown = true; toml::parse(text) */\n",
        )

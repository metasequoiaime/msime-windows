from structure_checks import globals_registry
from structure_checks.runner import BASELINE
from structure_checks.sandbox import SandboxTest

REGISTRY = "scripts/ci/structure_checks/globals.toml"
IPC = "server/src/ipc/ipc.cpp"
HEADER = "server/src/ipc/ipc.h"
TYPING = "server/src/typing/session.cpp"
GLOBALS = "server/src/global/globals.h"
WINDOW = "server/src/window/ime_windows.cpp"

ENTRIES = """[[group]]
file = "server/src/ipc/ipc.cpp"
what = "计数"
owner = "ipc"
writers = "任务线程"
keep = "进程级"
names = ["g_stock"]

[[group]]
file = "server/src/ipc/ipc.h"
what = "句柄"
owner = "ipc"
writers = "启动时"
keep = "进程级"
names = ["hPipe"]
[group.users]
hPipe = ["server/src/ipc/ipc.cpp"]

[[group]]
file = "server/src/global/globals.h"
what = "开关"
owner = "界面线程"
writers = "界面线程"
remove = "改成参数"
names = ["panel_open"]
"""


class GlobalsRegistry(SandboxTest):
    check = globals_registry
    sample = {
        REGISTRY: ENTRIES,
        IPC: "namespace\n{\nint g_stock = 0;\n}\nvoid Open()\n{\n    hPipe = nullptr;\n}\n",
        HEADER: "inline HANDLE hPipe = nullptr;\n",
        TYPING: "void Type()\n{\n}\n",
        GLOBALS: "namespace Global\n{\ninline bool panel_open = false;\n}\n",
        WINDOW: "void Paint()\n{\n}\n",
    }

    def assert_violation(self, relative, probe, fix=(), message=()):
        self.assert_red("mutable-global", relative, probe, fix=fix, message=message)

    def test_registered_globals_are_green(self):
        self.assert_green()

    def test_an_unregistered_global_is_red_in_every_scoped_directory(self):
        for relative, addition in (
            (IPC, "static int g_probe = 0;\n"),
            (IPC, "namespace probe\n{\nstd::atomic<bool> g_probe{false};\n}\n"),
            (IPC, "std::function<void(int)> g_probe;\n"),
            (IPC, "const char *g_probe = nullptr;\n"),
            (IPC, "int g_probe[2] = {1, 2};\n"),
            (HEADER, "inline std::vector<HANDLE> g_probe(kEvents.size());\n"),
            (TYPING, "int g_probe = 0;\n"),
            (GLOBALS, "inline int g_probe = 0;\n"),
        ):
            with self.subTest(addition), self.appended(relative, addition):
                self.assert_violation(relative, "g_probe", fix=("参数、返回值或对象成员", "归哪个模块", "谁会改它", REGISTRY))

    def test_a_global_after_a_function_taking_const_is_still_seen(self):
        with self.appended(IPC, "void Probe(const int &value)\n{\n}\nint g_probe = 0;\n"):
            self.assert_violation(IPC, "g_probe")

    def test_updating_the_baseline_does_not_absorb_an_unregistered_global(self):
        with self.appended(IPC, "int g_probe = 0;\n"):
            self.run_checks("--update-baseline")
            self.assert_violation(IPC, "g_probe")
            self.assertNotIn("mutable-global", self.read(BASELINE))

    def test_a_registered_global_that_left_the_code_is_red(self):
        with self.edited(IPC, "int g_stock = 0;\n", ""):
            self.assert_violation(REGISTRY, '"g_stock"', message=("代码里没有",))
            self.write(TYPING, "int g_stock = 0;\n")
            code, output = self.run_checks()
            self.assertEqual(code, 1, output)
            self.assertIn(f"代码里在 {TYPING}", output)

    def test_a_new_file_using_a_header_global_is_red(self):
        for relative, addition in (
            (WINDOW, "void Probe() { CloseHandle(::hPipe); }\n"),
            (WINDOW, "void Probe() { Global::panel_open = true; }\n"),
            (WINDOW, "namespace Global\n{\nvoid Probe() { panel_open = true; }\n}\n"),
            (WINDOW, "using namespace Global;\nvoid Probe() { panel_open = true; }\n"),
        ):
            with self.subTest(addition), self.appended(relative, addition):
                self.assert_violation(relative, "Probe()", fix=("当参数传", "users"))

    def test_an_extern_declaration_exposes_a_global_of_a_source_file(self):
        self.write(HEADER, "inline HANDLE hPipe = nullptr;\nextern int g_stock;\n")
        with self.edited(IPC, "namespace\n{\nint g_stock = 0;\n}\n", "int g_stock = 0;\n"):
            self.assert_green()
            with self.appended(WINDOW, "void Probe() { ++g_stock; }\n"):
                self.assert_violation(WINDOW, "Probe()", fix=("users",))

    def test_members_locals_strings_and_declarations_are_not_uses(self):
        self.assert_ignored(WINDOW, "void Probe() { task.hPipe = 0; session->hPipe = 0; Other::hPipe = 0; }\n")
        self.assert_ignored(WINDOW, 'void Probe() { bool panel_open = false; Log(L"hPipe"); }\n')
        self.assert_ignored(WINDOW, "extern HANDLE hPipe;\n")

    def test_a_listed_user_that_no_longer_uses_it_is_red(self):
        with self.edited(IPC, "    hPipe = nullptr;\n", ""):
            self.assert_violation(REGISTRY, '"hPipe"', message=("没有引用", IPC))

    def test_an_incomplete_or_repeated_entry_is_red(self):
        for old, new, expected in (
            ('writers = "任务线程"\n', "", "缺 writers"),
            ('keep = "进程级"\nnames = ["g_stock"]', 'names = ["g_stock"]', "keep"),
            ('names = ["g_stock"]', 'names = ["g_stock", "g_stock"]', "重复"),
        ):
            with self.subTest(expected), self.edited(REGISTRY, old, new):
                self.assert_violation(REGISTRY, '"g_stock"', message=(expected,))

    def assert_pending(self, probe):
        self.assert_red(
            "global-pending-removal", REGISTRY, probe, fix=("现在消掉", "keep", "为什么消不掉"), message=("待消除",)
        )

    def test_a_new_pending_removal_mark_is_red_and_the_baseline_does_not_absorb_it(self):
        with self.edited(REGISTRY, 'keep = "进程级"\nnames = ["g_stock"]', 'remove = "以后删"\nnames = ["g_stock"]'):
            self.assert_pending('"g_stock"')
            self.run_checks("--update-baseline")
            self.assert_pending('"g_stock"')

    def test_a_newly_registered_global_cannot_be_pending_removal(self):
        group = '\n[[group]]\nfile = "server/src/ipc/ipc.cpp"\nwhat = "a"\nowner = "b"\nwriters = "c"\nremove = "d"\nnames = ["g_probe"]\n'
        with self.appended(IPC, "int g_probe = 0;\n"), self.appended(REGISTRY, group):
            self.assert_pending('"g_probe"')

    def test_moving_the_pending_mark_to_another_global_is_red(self):
        with self.edited(REGISTRY, 'remove = "改成参数"', 'keep = "进程级"'):
            with self.edited(REGISTRY, 'keep = "进程级"\nnames = ["g_stock"]', 'remove = "以后删"\nnames = ["g_stock"]'):
                self.assert_pending('"g_stock"')

    def test_a_cleared_pending_mark_lowers_the_baseline_and_cannot_come_back(self):
        with self.edited(REGISTRY, 'remove = "改成参数"', 'keep = "进程级"'):
            self.assertIn("--update-baseline", self.assert_green())
            self.run_checks("--update-baseline")
            self.assertNotIn("panel_open", self.read(BASELINE))
        self.assert_pending('"panel_open"')

    def assert_new_global(self, addition):
        with self.subTest(addition), self.appended(IPC, addition):
            code, output = self.run_checks()
            self.assertEqual(code, 1, output)
            self.assertIn("可变全局 g_probe 没有登记", output)

    def test_an_object_declared_with_its_struct_is_seen(self):
        self.assert_new_global("struct\n{\n    int a = 0;\n} g_probe;\n")
        self.assert_new_global("static struct ProbeState : Base<int>\n{\n    void Run()\n    {\n    }\n} g_probe{};\n")
        self.assert_ignored(IPC, "static constexpr struct\n{\n    int a;\n} g_probe{1};\ntypedef struct\n{\n} Probe;\n")

    def test_a_lambda_initialised_global_is_seen(self):
        self.assert_new_global("std::function<void()> g_probe = [] {\n    std::lock_guard<std::mutex> lock(m);\n    if (a)\n    {\n    }\n};\n")
        self.assert_new_global("auto g_probe = [](int a) mutable -> int { return a; };\n")
        self.assert_ignored(IPC, "const auto kProbe = [] { return 1; };\nvoid Probe(Callback done = [] {});\n")

    def test_other_spellings_of_a_global_are_seen(self):
        for addition in (
            "struct Probe g_probe;\n",
            "static struct Probe *g_probe = nullptr;\n",
            "struct Probe g_probe = {0};\n",
            "alignas(8) int g_probe;\n",
            "decltype(kStock) g_probe{};\n",
            'extern "C" int g_probe = 0;\n',
            "int g_probe[2][2] = {{1, 2}, {3, 4}};\n",
        ):
            self.assert_new_global(addition)
        self.assert_ignored(IPC, 'struct Probe;\nenum class Kind;\nfriend class Probe;\nextern "C" int g_declared;\n')

    def test_two_namesakes_in_one_file_are_red(self):
        with self.appended(IPC, "namespace probe\n{\nint g_stock = 0;\n}\n"):
            self.assert_violation(IPC, "g_stock = 0", message=("同名",))

    def test_a_local_namesake_is_not_a_use(self):
        for addition in (
            "void Probe() { HANDLE hPipe = Open(); Close(hPipe); }\n",
            "void Probe(HANDLE hPipe) { Close(hPipe); }\n",
            "struct Probe\n{\n    HANDLE *hPipe;\n};\nvoid Run(Probe *p) { auto copy = hPipe; }\n",
        ):
            with self.subTest(addition):
                self.assert_ignored(WINDOW, addition)

    def test_a_qualified_use_counts_beside_a_local_namesake(self):
        with self.appended(WINDOW, "void Probe(HANDLE hPipe) { ::hPipe = hPipe; }\n"):
            self.assert_violation(WINDOW, "Probe(", fix=("改个名", "不要去登记"))

    def test_a_condition_or_statement_naming_the_global_is_not_a_declaration(self):
        for addition in (
            "void Probe() { if (ready && hPipe) {} }\n",
            "HANDLE Probe()\n{\n    return hPipe;\n}\n",
            "#endif\nvoid Probe() { hPipe = nullptr; }\n",
        ):
            with self.subTest(addition), self.appended(WINDOW, addition):
                self.assertIn("引用了", self.run_checks()[1])

    def test_constants_functions_and_locals_are_not_mutable_globals(self):
        self.assert_ignored(
            IPC,
            "constexpr int kProbe = 1;\n"
            'const std::string kName = "a;b";\n'
            "void Probe(int value = 0);\n"
            "void Other(Config config = defaults.load());\n"
            "std::function<void()> MakeProbe();\n"
            "struct ProbeState\n{\n    int member = 0;\n};\n"
            "void Run()\n{\n    static int local = 0;\n    int other{1};\n}\n"
            "using ProbeAlias = int;\n"
            "extern int g_declared_elsewhere;\n"
            "std::mutex g_lock;\n"
            "std::condition_variable g_signal;\n"
            "std::once_flag g_once;\n"
            "thread_local int g_local = 0;\n"
            "bool operator==(const Probe &, const Probe &);\n"
            "static constexpr struct\n{\n    int a;\n} kShape{1};\n"
            "DECLARE_THING;\n",
        )

    def assert_ignored(self, relative, addition):
        with self.appended(relative, addition):
            self.assert_green()

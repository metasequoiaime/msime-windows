import re
from pathlib import Path

from .config_keys import CONFIG_MODULE, TEMPLATE, template_keys
from .report import RuleErrors, Violation
from .sources import closing_brace, code_files, function_body, line_of, read_code

HOST_READS_CONFIG = "host-reads-config"
CONFIG_PARSED_OUTSIDE = "config-parsed-outside-module"
OUTBOUND_BYPASSES_PROXY = "outbound-bypasses-proxy"
CANDIDATE_PHASE_WRITE = "candidate-phase-write"
CANDIDATE_HIDE_POST = "candidate-hide-post"
UI_READS_ENGINE_SESSION = "ui-reads-engine-session"
TIP_GUID_COPY = "tip-guid-copy"
TAB_FORMAT_OUTSIDE = "tab-format-outside-contract"
CANDIDATE_SOURCE_LIST = "candidate-source-list"
RULES = (
    HOST_READS_CONFIG,
    CONFIG_PARSED_OUTSIDE,
    OUTBOUND_BYPASSES_PROXY,
    CANDIDATE_PHASE_WRITE,
    CANDIDATE_HIDE_POST,
    UI_READS_ENGINE_SESSION,
    TIP_GUID_COPY,
    TAB_FORMAT_OUTSIDE,
    CANDIDATE_SOURCE_LIST,
)

HINT_ONLY = ()
PER_FILE = (CANDIDATE_PHASE_WRITE,)

SKIN_MODULE = "server/src/skin/"
PANEL_CONFIG_READER = "server/src/utils/surface_theme_config.cpp"
OTHER_TOML = {}
PROXY_SOURCE = "server/src/utils/network_proxy.cpp"
PROXY_HEADER = "server/src/utils/network_proxy.h"
PRESENTER = "server/src/window/candidate_presenter.cpp"
TAB_FORMAT_HOMES = ("server/src/ipc/", "windows/src/")
PHASE_HOME = "server/src/ipc/candidate_pages.h"
UI_DIRECTORIES = ("server/src/window/", "server/src/utils/")
TSF_GUID_HOME = "windows/src/Global/Globals.cpp"
SHARED_GUID_HEADER = "engine/contracts/tip_identity.h"
THIS_FILE = "scripts/ci/structure_checks/boundaries.py"
SOURCE_TRAITS_HOME = "engine/core/candidate_traits.h"
LISTED_SOURCES = 3

_HOST_PATH_CALL = re.compile(r"(?<!path )(?<!auto )\bSharedConfigPath\s*\(\s*\)")
_CONFIG_NAME = re.compile(r'"config\.toml"')
_TOML_PARSE = re.compile(r"(?<!\(void\))(?<!<void>\()\btoml::parse(?:_file)?\s*\(")
_SECTION_LITERAL = re.compile(r'(?<!\w)"\[(\w+)\]"')
_BARE_HTTP = re.compile(r"\b(?:InternetOpen[AW]?|URLDownloadTo(?:Cache)?File[AW]?)\s*\(")
_WINHTTP_OPEN = re.compile(r"\bWinHttpOpen\s*\(")
_CURL_INIT = re.compile(r"\bcurl_easy_init\s*\(")
_CURL_PROXY = re.compile(r"\bApplyToCurl\s*\(")
_PHASE_WRITE = re.compile(r"(?<!void )\b(?:SetCandidateWindowPhase|SetPhase)\s*\(([^;)]*)")
_PHASE_NAME = re.compile(r"WindowPhase::(\w+)")
_HIDE_POST = re.compile(r"\b(?:Post|PostThread|PostWindow|Send|SendNotify)Message[AW]?\s*\([^;]*?\bWM_HIDE_MAIN_WINDOW\b")
_ENGINE_SESSION = re.compile(r"\b(?:GlobalIme|g_inputSession|candidate_ui|typing::Session)\b")
_TIP_GUID = re.compile(r"e3062e9a|4d59b1b4", re.I)
_WIDE_LITERAL = re.compile(r"""\bL(?:"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')""")
_TAB_ESCAPE = re.compile(r"(?<!\\)(?:\\\\)*\\(?:t|x0*9(?![0-9a-fA-F])|u0009|U00000009|011)")
_SWITCH = re.compile(r"\bswitch\s*\(")
_SOURCE_CASE = re.compile(r"\bcase\s+CandidateSource::(\w+)")
_SOURCE_USE = re.compile(r"(?<!case )\bCandidateSource::(\w+)")
_STATEMENT = re.compile(r"[^;{}]+")


def _host_config_reads(path, code):
    offsets = [match.start() for match in _HOST_PATH_CALL.finditer(code)]
    home = function_body(code, r"\b(?:path|auto)\s+SharedConfigPath\s*\(")
    for match in _CONFIG_NAME.finditer(code):
        if not (home and home[0] <= match.start() < home[0] + len(home[1])):
            offsets.append(match.start())
    for offset in sorted(offsets):
        yield Violation(
            HOST_READS_CONFIG,
            path,
            line_of(code, offset),
            "宿主里新增了读 config.toml 的地方；AppContainer 宿主读不到这个文件，开关会静默失效",
            "改由 Server 下发（样板：#1756 的 input.discard_spelling_on_blur），要动："
            "engine/contracts/windows_ipc.h 加消息号并抬 MaxKnown；server/src/ipc/event_listener_pipes.cpp 在连接建立时下发；"
            "server/src/window/ime_windows_candidate.cpp 记下旧值、设置变化时广播（漏了这处，已打开的程序不生效）；"
            "windows/src/Global/HostState.h 放原子量；windows/src/IPC/HostSettingFrames.cpp 的表加一行，windows/tests/host_setting_frames.cpp 加一条用例",
        )


def _config_parsing(path, code, sections):
    if path == PANEL_CONFIG_READER:
        return
    offsets = [match.start() for match in _SECTION_LITERAL.finditer(code) if match.group(1) in sections]
    if not path.startswith(SKIN_MODULE) and path not in OTHER_TOML:
        offsets += [match.start() for match in _TOML_PARSE.finditer(code)]
    for offset in sorted(offsets):
        yield Violation(
            CONFIG_PARSED_OUTSIDE,
            path,
            line_of(code, offset),
            "在配置模块外解析配置文件；各写各的解析对引号、注释、数组的处理不一致，读到的值会和设置页不同",
            f"读 config.toml 的：在 {CONFIG_MODULE} 里加读取函数（声明在 {CONFIG_MODULE}ime_config.h），这里改为调用它；"
            f"表情、键盘、手写面板是独立程序、没编入 ime_config.cpp，读取函数加在 {PANEL_CONFIG_READER}。"
            f"解析的不是 config.toml 的：只校验能否解析就写成 (void)toml::parse(…)，要取值的把这个文件加进 "
            f"{THIS_FILE} 的 OTHER_TOML 并注明原因",
        )


def _outbound(path, code):
    offsets = [match.start() for match in _BARE_HTTP.finditer(code)]
    if path != PROXY_SOURCE:
        offsets += [match.start() for match in _WINHTTP_OPEN.finditer(code)]
    handles = [match.start() for match in _CURL_INIT.finditer(code)]
    missing = len(handles) - len(_CURL_PROXY.findall(code))
    if missing > 0:
        ends = handles[1:] + [len(code)]
        unproxied = [start for start, end in zip(handles, ends) if not _CURL_PROXY.search(code, start, end)]
        offsets += unproxied[-missing:]
    server_fix = (
        f"用 {PROXY_HEADER} 里的 NetworkProxy::OpenWinHttpSession 打开会话，"
        "或在本文件的 curl_easy_init 之后直接调 NetworkProxy::ApplyToCurl（代理设置藏在共用准备函数里时，这里也直接调一次）。"
        "表情、键盘、手写面板是独立程序、没编入 network_proxy.cpp，它们的请求交给 Server 发"
    )
    for offset in sorted(offsets):
        yield Violation(
            OUTBOUND_BYPASSES_PROXY,
            path,
            line_of(code, offset),
            "这里发出站请求但没有看到经过 NetworkProxy，用户配置的代理可能对它不生效",
            "宿主不发网络请求，交给 Server" if path.startswith("windows/") else server_fix,
        )


def _candidate_phase(path, code):
    for match in _PHASE_WRITE.finditer(code):
        named = _PHASE_NAME.search(match.group(1))
        yield Violation(
            CANDIDATE_PHASE_WRITE,
            path,
            line_of(code, match.start()),
            f"在 {PRESENTER} 以外新增了写候选窗阶段的地方；写方一多，阶段就会和屏幕上的窗口对不上",
            f"窗口线程里（server/src/window/）重画调 FineTuneWindow()（它画完会回报工作线程），隐藏经 {PRESENTER} 的 Hide()；"
            "server/src/ipc/ 不在窗口线程，不要直接调它们：要丢页用 HideCandidatePages()，宿主接管绘制用 "
            "WithdrawCandidateWindow()",
            value=named.group(1) if named else match.group(1).strip(),
        )


def _candidate_hide(path, code):
    for match in _HIDE_POST.finditer(code):
        yield Violation(
            CANDIDATE_HIDE_POST,
            path,
            line_of(code, match.start()),
            "又直接投了一条隐藏候选窗的消息；隐藏只经候选页模块投递，才看得全哪些路径会藏窗",
            "丢页并隐藏用 HideCandidatePages()；只藏窗口、页保留用 DismissCandidateWindow()；"
            "宿主接管绘制用 WithdrawCandidateWindow()（都声明在 server/src/ipc/event_listener_internal.h）",
        )


def _ui_engine_session(path, code):
    for match in _ENGINE_SESSION.finditer(code):
        yield Violation(
            UI_READS_ENGINE_SESSION,
            path,
            line_of(code, match.start()),
            f"界面线程的代码引用了 {match.group(0)}；组合、候选列表与引擎会话只归任务线程，在这里读是数据竞争",
            "要组合里的内容，读 server/src/typing/published_composition.h 发布的视图，要候选页读发布的页快照；缺字段就加进 "
            "server/src/typing/composition_view.h；要引擎会话做事，在 server/src/ipc/event_listener_worker.cpp 里加任务",
        )


def _tip_guids(path, code):
    for match in _TIP_GUID.finditer(code):
        yield Violation(
            TIP_GUID_COPY,
            path,
            line_of(code, match.start()),
            "又手抄了一份 TIP 的 GUID；改一处漏一处时，注册、默认输入法和看门狗各认各的",
            f"已有定义在 {TSF_GUID_HOME}。别处要用时，在 engine/contracts/ 下新建 tip_identity.h，"
            "把 GUID 和它们的字符串写法（用宏，便于拼接注册表路径）放进去再引用："
            'Server 写 #include "engine/contracts/tip_identity.h"，windows/ 里用相对路径',
        )


def _tab_formats(path, code):
    for match in _WIDE_LITERAL.finditer(code):
        if _TAB_ESCAPE.search(match.group()):
            yield Violation(
                TAB_FORMAT_OUTSIDE,
                path,
                line_of(code, match.start()),
                "手写了制表符分隔的宽字符串；两端各拼各的，加一个字段漏改一处就是预编辑或光标错位，编译和测试都不报",
                "组字回复串（余下原串、已选词、预编辑、光标）用 engine/contracts/creating_word_payload.h 的 "
                "FanyImeCreatingWord::Format 拼、Parse 解，加字段改那里的 Payload；"
                "别的消息格式也在 engine/contracts/ 下定义拼解函数，两端从同一份头引用",
            )


def _source_lists(path, code):
    groups = []
    for match in _SWITCH.finditer(code):
        opening = code.find("{", match.end())
        if opening >= 0:
            groups.append(list(_SOURCE_CASE.finditer(code, opening, closing_brace(code, opening))))
    for statement in _STATEMENT.finditer(code):
        groups.append(list(_SOURCE_USE.finditer(code, statement.start(), statement.end())))
    for group in groups:
        names = sorted({found.group(1) for found in group})
        if len(names) >= LISTED_SOURCES:
            yield Violation(
                CANDIDATE_SOURCE_LIST,
                path,
                line_of(code, group[0].start()),
                f"手列了 {len(names)} 种候选来源做分类；加一个来源时这里漏掉不会报错",
                f"改问 {SOURCE_TRAITS_HOME} 里的函数，要排除个别来源就在调用处写明；没有合适的问且不止一处要问时，"
                "在那里加一个逐个列出来源的函数",
                value=" ".join(names),
            )


def _source_files(root):
    yield from code_files(root, "server/src")
    for child in sorted((Path(root) / "engine").iterdir()):
        if child.is_dir() and not child.name.startswith(("build", "vcpkg", "tests")):
            yield from code_files(root, child.relative_to(root).as_posix())


def _rules_for(path, sections):
    if path.startswith("windows/src/"):
        yield HOST_READS_CONFIG, lambda code: _host_config_reads(path, code)
    if path.startswith("server/src/") and not path.startswith(CONFIG_MODULE):
        yield CONFIG_PARSED_OUTSIDE, lambda code: _config_parsing(path, code, sections)
    if not path.startswith("engine/"):
        yield OUTBOUND_BYPASSES_PROXY, lambda code: _outbound(path, code)
    if path.startswith("server/src/") and path not in (PRESENTER, PHASE_HOME):
        yield CANDIDATE_PHASE_WRITE, lambda code: _candidate_phase(path, code)
    if path.startswith(UI_DIRECTORIES):
        yield UI_READS_ENGINE_SESSION, lambda code: _ui_engine_session(path, code)
    if path.startswith("server/src/ipc/"):
        yield CANDIDATE_HIDE_POST, lambda code: _candidate_hide(path, code)
    if path.startswith(TAB_FORMAT_HOMES):
        yield TAB_FORMAT_OUTSIDE, lambda code: _tab_formats(path, code)
    if path not in (TSF_GUID_HOME, SHARED_GUID_HEADER):
        yield TIP_GUID_COPY, lambda code: _tip_guids(path, code)


def check(root):
    sections = {section for section, _ in template_keys(root, TEMPLATE)}
    violations, errors = [], []
    for path in code_files(root, "server/src", "windows/src", "engine/contracts"):
        code = read_code(root, path)
        for rule, find in _rules_for(path, sections):
            try:
                violations += find(code)
            except Exception as error:
                errors.append(f"{rule} 在 {path} 上出错：{type(error).__name__}: {error}")
    for path in _source_files(root):
        if path == SOURCE_TRAITS_HOME:
            continue
        try:
            violations += _source_lists(path, read_code(root, path))
        except Exception as error:
            errors.append(f"{CANDIDATE_SOURCE_LIST} 在 {path} 上出错：{type(error).__name__}: {error}")
    if errors:
        raise RuleErrors(errors, violations)
    return violations, []

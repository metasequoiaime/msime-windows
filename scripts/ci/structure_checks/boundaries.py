import re

from .config_keys import CONFIG_MODULE, TEMPLATE, template_keys
from .globals_scan import file_scope_variables
from .report import RuleErrors, Violation
from .sources import code_files, function_body, line_of, read_code

HOST_READS_CONFIG = "host-reads-config"
CONFIG_PARSED_OUTSIDE = "config-parsed-outside-module"
OUTBOUND_BYPASSES_PROXY = "outbound-bypasses-proxy"
CANDIDATE_SHOWN_WRITE = "candidate-shown-write"
IPC_MUTABLE_GLOBAL = "ipc-mutable-global"
TIP_GUID_COPY = "tip-guid-copy"
RULES = (
    HOST_READS_CONFIG,
    CONFIG_PARSED_OUTSIDE,
    OUTBOUND_BYPASSES_PROXY,
    CANDIDATE_SHOWN_WRITE,
    IPC_MUTABLE_GLOBAL,
    TIP_GUID_COPY,
)

HINT_ONLY = (IPC_MUTABLE_GLOBAL,)

SKIN_MODULE = "server/src/skin/"
PANEL_CONFIG_READER = "server/src/utils/surface_theme_config.cpp"
OTHER_TOML = {}
PROXY_SOURCE = "server/src/utils/network_proxy.cpp"
PROXY_HEADER = "server/src/utils/network_proxy.h"
PRESENTER = "server/src/window/candidate_presenter.cpp"
TSF_GUID_HOME = "windows/src/Global/Globals.cpp"
SHARED_GUID_HEADER = "engine/contracts/tip_identity.h"
THIS_FILE = "scripts/ci/structure_checks/boundaries.py"

_HOST_PATH_CALL = re.compile(r"(?<!path )(?<!auto )\bSharedConfigPath\s*\(\s*\)")
_CONFIG_NAME = re.compile(r'"config\.toml"')
_TOML_PARSE = re.compile(r"(?<!\(void\))(?<!<void>\()\btoml::parse(?:_file)?\s*\(")
_SECTION_LITERAL = re.compile(r'(?<!\w)"\[(\w+)\]"')
_BARE_HTTP = re.compile(r"\b(?:InternetOpen[AW]?|URLDownloadTo(?:Cache)?File[AW]?)\s*\(")
_WINHTTP_OPEN = re.compile(r"\bWinHttpOpen\s*\(")
_CURL_INIT = re.compile(r"\bcurl_easy_init\s*\(")
_CURL_PROXY = re.compile(r"\bApplyToCurl\s*\(")
_SHOWN_ASSIGNMENT = re.compile(r"(?<!bool )\bis_global_wnd_cand_shown\s*[|&^]?=(?!=)")
_SHOWN_ADDRESS = re.compile(r"(?<!&)&(?:::)?is_global_wnd_cand_shown\b")
_TIP_GUID = re.compile(r"e3062e9a|4d59b1b4", re.I)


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
            "windows/src/IPC/Ipc.h 放原子量；windows/src/IME/MetasequoiaIME_IpcWorker.cpp 的两处消息名单和应用分支",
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


def _candidate_shown(path, code):
    offsets = [match.start() for pattern in (_SHOWN_ASSIGNMENT, _SHOWN_ADDRESS) for match in pattern.finditer(code)]
    for offset in sorted(offsets):
        yield Violation(
            CANDIDATE_SHOWN_WRITE,
            path,
            line_of(code, offset),
            f"在 {PRESENTER} 以外改写了 is_global_wnd_cand_shown；写方一多，可见标志就会和屏幕上的窗口对不上",
            f"不要直接写这个标志。窗口线程里（server/src/window/）经 {PRESENTER} 的 ShowFromGlobalState() / Hide()；"
            "server/src/ipc/ 不在窗口线程，不要直接调它们，用 PostMessage 给 ::global_hwnd 发 "
            "WM_SHOW_MAIN_WINDOW / WM_HIDE_MAIN_WINDOW",
        )


def _ipc_globals(path, code):
    for name, offset in file_scope_variables(code):
        yield Violation(
            IPC_MUTABLE_GLOBAL,
            path,
            line_of(code, offset),
            f"文件级可变全局 {name}；多条线程和多个文件都能改它，清理和先后顺序只能靠人记",
            "新增的状态尽量做某个类型的成员或经参数传入，本身不变的声明为 const / constexpr；会话状态还没有统一的归属类型，这一条只提示",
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


def _rules_for(path, sections):
    if path.startswith("windows/src/"):
        yield HOST_READS_CONFIG, lambda code: _host_config_reads(path, code)
    if path.startswith("server/src/") and not path.startswith(CONFIG_MODULE):
        yield CONFIG_PARSED_OUTSIDE, lambda code: _config_parsing(path, code, sections)
    if not path.startswith("engine/"):
        yield OUTBOUND_BYPASSES_PROXY, lambda code: _outbound(path, code)
    if path.startswith("server/src/") and path != PRESENTER:
        yield CANDIDATE_SHOWN_WRITE, lambda code: _candidate_shown(path, code)
    if path.startswith("server/src/ipc/"):
        yield IPC_MUTABLE_GLOBAL, lambda code: _ipc_globals(path, code)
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
    if errors:
        raise RuleErrors(errors, violations)
    return violations, []

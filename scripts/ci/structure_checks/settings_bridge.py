import re

from .config_keys import KEY_TABLES, key_table
from .report import Violation
from .sources import closing_brace, code_files, function_body, line_of, read_code, split_top_level

SETTINGS_BRIDGE = "server/src/settings/settings_config_bridge.cpp"
CONFIG_DIRECTORY = "server/src/config"
PAGE_DIRECTORY = "server/src/settings/native"
THIS_FILE = "scripts/ci/structure_checks/settings_bridge.py"
WITHOUT_DISPATCH = "settings-snapshot-without-dispatch"
WITHOUT_SNAPSHOT = "settings-dispatch-without-snapshot"
TABLE_KEY_BY_HAND = "settings-table-key-handwritten"
RULES = (WITHOUT_DISPATCH, WITHOUT_SNAPSHOT, TABLE_KEY_BY_HAND)

_READ_ONLY = "只发给页面展示，页面不回写"
_SAVED_PER_SERVICE = "页面按服务商回写别的路径，这里是它展开后的只读视图"
SNAPSHOT_ONLY = {
    **{
        path: _READ_ONLY
        for path in (
            "input.custom_shuangpin_schemas",
            "input.custom_shuangpin_directory",
            "helpcode.custom_schemas",
            "helpcode.custom_directory",
            "association.sentence_wordlattice_model_status",
            "association.sentence_wordlattice_model_url",
            "association.sentence_neural_desktop_model_status",
            "association.sentence_neural_desktop_model_url",
            "association.sentence_collocation_model_status",
            "association.sentence_collocation_catalog",
            "keybindings.input_state_shortcuts",
            "appearance.font_css_family",
            "appearance.japanese_font_css_family",
            "appearance.fallback_font_css_families",
            "appearance.english_font_css_family",
            "appearance.default_font_css_family",
            "appearance.system_fonts",
            "appearance.external_candidate_skins",
            "appearance.candidate_skin_scan_issues",
            "appearance.candidate_skin_catalog_scanned",
            "appearance.candidate_skin_catalog_revision",
            "appearance.candidate_skin_directory",
            "voice_input.local_asr_status",
            "voice_input.local_asr_catalog",
            "voice_input.local_asr_runtime_url",
            "voice_input.local_asr_vad_url",
            "voice_input.polish_presets",
        )
    },
    "voice_input.enabled": "页面回写用的路径是 voice_input.voice_input（沿用 config.toml 的键名）",
    "appearance.default_font": "页面只读它来拼预览用的回退字体，没有控件改它",
    "voice_input.asr_tokens": _SAVED_PER_SERVICE,
    "voice_input.polish_tokens": _SAVED_PER_SERVICE,
    "ai_assistant.tokens": _SAVED_PER_SERVICE,
    "ai_assistant.endpoints": _SAVED_PER_SERVICE,
    "ai_assistant.models": _SAVED_PER_SERVICE,
    "ai_assistant.providers": "服务商列表经 aiProviderSync 消息回写",
    "sync.webdav_password_set": "只读的已保存标志；页面不回写它，密码另走 sync.webdav_password",
    "sync.s3_secret_key_set": "只读的已保存标志；页面不回写它，密钥另走 sync.s3_secret_key",
}
DISPATCH_ONLY = {}
_TABLE_NOTE = (
    f"。这一项在定义表里，本检查只按固定写法认快照里遍历表的循环和分发里的 Find<类型>ConfigItem 查表；"
    f"改写这两句时要同步改 {THIS_FILE} 的 _TABLE_SNAPSHOT、_TABLE_DISPATCH"
)

_STRING = re.compile(r'"((?:\\.|[^"\\])*)"$', re.S)
_SETTER_NAME = r"(?:SetConfigured|Apply)\w+"
_COMPARED_PATH = re.compile(r'\bpath\s*==\s*(?:"([\w.]+)"|(\w+))|"([\w.]+)"\s*==\s*path\b')
_PREFIX_TEST = re.compile(r'\bpath\.rfind\(\s*(?:"([^"]*)"|(\w+))\s*,\s*0\s*\)\s*==\s*0')
_USE = re.compile(r'"(?:\\.|[^"\\\n])*"|(?<![\w.>:])(path|data)\b')
_LOCAL_USE = re.compile(r'\.(?:substr|size|empty)\(|\.at\("value"\)')
_DECLARATION = re.compile(r"(?:std::string|json::object)\s*&?$")
_PAYLOAD_USE = re.compile(r'"(?:\\.|[^"\\\n])*"|\b(payload)\b')
_PAYLOAD_KNOWN = re.compile(r'payload(?:\.dump\(|\["(?!data")\w+"\]|\["data"\]\["\w+"\])')
_TABLE_VALUE_TYPES = {"Bool": "bool", "Choice": "std::string"}
_TABLE_SNAPSHOT = re.compile(
    r"for \(const (?P<kind>\w+)ConfigItem &item : k(?P=kind)ConfigItems\)\s*"
    r'payload\["data"\]\[std::string\(item\.section\)\]\[std::string\(item\.key\)\]\s*=\s*GetConfigured(?P=kind)\(item\.id\);'
)
_TABLE_DISPATCH = re.compile(
    "|".join(
        rf"if \(const {kind}ConfigItem \*item = Find{kind}ConfigItem\(path\)\)\s*"
        rf'return SetConfigured{kind}\(item->id, json::value_to<{value}>\(data\.at\("value"\)\)\);'
        for kind, value in _TABLE_VALUE_TYPES.items()
    )
)
_PREPROCESSOR = re.compile(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", re.M)


def _braced(part):
    text = part.strip()
    return text.startswith("{") and text.endswith("}")


def _items(part, offset):
    start = offset + part.index("{") + 1
    return [(start + at, item) for at, item in split_top_level(part.strip()[1:-1])]


def _as_pair(part, offset):
    if not _braced(part):
        return None
    items = _items(part, offset)
    if len(items) != 2:
        return None
    (name_at, name_text), (value_at, value) = items
    name = _STRING.match(name_text.strip())
    if not name:
        return None
    return name.group(1), name_at + name_text.index('"'), value, value_at


def _as_object(part, offset):
    if not _braced(part):
        return [], False
    pairs = [_as_pair(item, at) for at, item in _items(part, offset)]
    return [pair for pair in pairs if pair], all(pairs)


def _blank(match):
    return re.sub(r"[^\n]", " ", match.group())


def snapshot_paths(code, tables=None):
    code = _PREPROCESSOR.sub(_blank, code)
    paths, unread, blind = {}, {}, None
    loops = [(found["kind"], line_of(code, found.start())) for found in _TABLE_SNAPSHOT.finditer(code)]
    code = _TABLE_SNAPSHOT.sub(_blank, code)
    declaration = re.search(r"nlohmann::json\s+payload\s*=\s*\{", code)
    if declaration:
        opening = declaration.end() - 1
        closing = closing_brace(code, opening)
        top, complete = _as_object(code[opening : closing + 1], opening)
        blind = None if complete else line_of(code, opening)
        for name, _, data, data_at in top:
            if name != "data":
                continue
            sections, complete = _as_object(data, data_at)
            if not complete:
                blind = line_of(code, data_at)
            for section, section_at, fields, fields_at in sections:
                pairs, complete = _as_object(fields, fields_at)
                if not complete:
                    unread[section] = line_of(code, section_at)
                for key, key_at, _, _ in pairs:
                    paths[f"{section}.{key}"] = line_of(code, key_at)
        for use in _PAYLOAD_USE.finditer(code, closing, code.find("\n}", closing)):
            if use.group(1) and not _PAYLOAD_KNOWN.match(code, use.start()):
                blind = blind or line_of(code, use.start())
    if not paths:
        raise ValueError(f"{SETTINGS_BRIDGE} 的快照整个解析不出来（nlohmann::json payload = {{...}}）；请同步改 {THIS_FILE}")
    for kind, line in loops:
        paths.update({path: line for path in (tables or {}).get(kind, ())})
    for match in re.finditer(r'payload\["data"\]\["(\w+)"\](\["(\w+)"\]\s*=(?!=))?', code):
        section, assigned, key = match.groups()
        if assigned:
            paths[f"{section}.{key}"] = line_of(code, match.start())
        else:
            unread[section] = line_of(code, match.start())
    return paths, unread, blind


def _setter_bodies(root):
    bodies = {}
    for path in code_files(root, CONFIG_DIRECTORY):
        code = read_code(root, path)
        for match in re.finditer(rf"^(?:static\s+)?bool\s+({_SETTER_NAME})\s*\(", code, re.M):
            opening = code.find("{", match.end())
            if opening >= 0:
                bodies.setdefault(match.group(1), []).append(code[opening : closing_brace(code, opening)])
    return bodies


def _accepted_keys(names, bodies, tables):
    keys, pending, seen = set(), list(names), set()
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        for body in bodies.get(name, []):
            keys.update(re.findall(r'"(\w+)"', body))
            pending.extend(re.findall(rf"\b({_SETTER_NAME})\s*\(", body))
            for table_name, table in tables.items():
                if table_name in body:
                    keys.update(table)
    return keys


def _definition(code, name):
    signature = rf"(?m)^[A-Za-z_][\w:<>,*& ]*[\s*&]{name}\s*\(([^;{{]*)\)[^;{{()]*(?=\{{)"
    found = function_body(code, signature)
    return found and (re.search(signature, code).group(1), *found)


def _callee(body, offset):
    depth = 0
    for index in range(offset - 1, -1, -1):
        if body[index] in ")]}":
            depth += 1
        elif body[index] in "([{":
            if depth == 0:
                return re.search(r"[\w.:>]*(?=\s*$)", body[:index]).group() if body[index] == "(" else ""
            depth -= 1
    return ""


def _is_known_use(body, use, constants):
    before, after = body[: use.start()].rstrip(), body[use.end() :].lstrip()
    if _LOCAL_USE.match(after) or _DECLARATION.search(before):
        return True
    if after.startswith('.at("path")'):
        return bool(re.search(r"\bpath\s*=[^;]*$", before))
    compared = re.match(r'==\s*("|\w+)', after)
    if compared:
        return compared.group(1) == '"' or compared.group(1) in constants
    if before.endswith("=="):
        return before[:-2].rstrip().endswith('"')
    prefix = _PREFIX_TEST.match(body, use.start())
    return bool(prefix and (prefix.group(1) or prefix.group(2) in constants))


def _walk(code, constants):
    found = _definition(code, "ApplyConfigUpdate")
    if not found:
        raise ValueError(f"{SETTINGS_BRIDGE} 里找不到 ApplyConfigUpdate；请同步改 {THIS_FILE}")
    pending, seen, bodies, blind = [found[1:]], {"ApplyConfigUpdate"}, [], None
    while pending:
        base, body = pending.pop()
        bodies.append((base, body))
        lookups = [found.span() for found in _TABLE_DISPATCH.finditer(body)]
        for use in _USE.finditer(body):
            if not use.group(1) or _is_known_use(body, use, constants):
                continue
            if any(start <= use.start() < end for start, end in lookups):
                continue
            whole = body[: use.start()].rstrip().endswith(("(", ",")) and body[use.end() :].lstrip().startswith((")", ","))
            name = _callee(body, use.start()) if whole else ""
            callee = _definition(code, name) if name.isidentifier() else None
            if not callee or not re.search(rf"\b{use.group(1)}\b", callee[0]):
                blind = blind or line_of(code, base + use.start())
            elif name not in seen:
                seen.add(name)
                pending.append(callee[1:])
    return bodies, blind


def _handler_after(body, condition_end):
    rest = body[condition_end:]
    block = re.match(r"\s*\)\s*\{", rest)
    if block:
        return rest[: closing_brace(rest, block.end() - 1)]
    return rest[: rest.find(";") + 1]


class Dispatch:
    def __init__(self, root, code, by_kind=None):
        constants = dict(re.findall(r'\b(\w+)\s*=\s*"([^"]*)"', code))
        bodies, self.blind = _walk(code, constants)
        self.exact, self.compared, self.prefixes = {}, {}, []
        setters = _setter_bodies(root)
        tables = {table[2]: {key for _, key, _, _ in key_table(root, table[2])} for table in KEY_TABLES}
        for base, body in bodies:
            for match in _TABLE_DISPATCH.finditer(body):
                kind = re.search(r"Find(\w+)ConfigItem", match.group())[1]
                for path in (by_kind or {}).get(kind, ()):
                    self.exact.setdefault(path, line_of(code, base + match.start()))
            for match in _COMPARED_PATH.finditer(body):
                literal = match.group(1) or constants.get(match.group(2)) or match.group(3)
                line = line_of(code, base + match.start())
                if not body[match.end() :].lstrip().startswith("+"):
                    if literal:
                        self.exact.setdefault(literal, line)
                        self.compared.setdefault(literal, line)
                    continue
                keys = set().union(*(table for name, table in tables.items() if name in body))
                if keys and literal and literal.endswith("."):
                    self.prefixes.append((literal, keys))
                else:
                    self.blind = self.blind or line
            for match in _PREFIX_TEST.finditer(body):
                prefix = match.group(1) or constants.get(match.group(2))
                if prefix:
                    keys = _prefix_keys(code, _handler_after(body, match.end()), setters, tables)
                    if keys is None:
                        self.blind = self.blind or line_of(code, base + match.start())
                    else:
                        self.prefixes.append((prefix, keys))

    def handles(self, path):
        key = path.partition(".")[2]
        return path in self.exact or any(
            path.startswith(prefix) and (key in keys or path[len(prefix) :] in keys) for prefix, keys in self.prefixes
        )


def _prefix_keys(code, handler, setters, tables):
    forwarded = [found[2] for name in re.findall(r"(?<![\w:.>])(\w+)\s*\(", handler) if (found := _definition(code, name))]
    names = [name for text in (handler, *forwarded) for name in re.findall(rf"\b({_SETTER_NAME})\s*\(", text)]
    keys = _accepted_keys(names, setters, tables)
    if keys or any(_COMPARED_PATH.search(text) for text in forwarded):
        return keys
    return None


def _unbound_page_paths(root, snapshot, unread, dispatch):
    sections = {path.partition(".")[0] for path in snapshot} - set(unread)
    for page in code_files(root, PAGE_DIRECTORY):
        code = read_code(root, page)
        for match in re.finditer(r'"((\w+)\.\w+)"(?!\s*\+)', code):
            path, section = match.groups()
            if section in sections and path not in snapshot and not dispatch.handles(path):
                yield (
                    f"{page}:{line_of(code, match.start())}: 页面里的 {path} 在快照和分发里都没找到；"
                    "它是配置路径的话，设置页重开会回退（只提示）"
                )


def check(root):
    code = read_code(root, SETTINGS_BRIDGE)
    tables = {
        kind: [f"{section}.{key}" for section, key, _, _ in key_table(root, f"k{kind}ConfigItems")]
        for kind in _TABLE_VALUE_TYPES
    }
    rows = {path for paths in tables.values() for path in paths}
    snapshot, unread, blind = snapshot_paths(code, tables)
    dispatch = Dispatch(root, code, tables)

    undispatched = [
        Violation(
            WITHOUT_DISPATCH,
            SETTINGS_BRIDGE,
            line,
            f"快照下发了 {path}，但 ApplyConfigUpdate 不处理它：设置页能点，重开就回退",
            f'在 {SETTINGS_BRIDGE} 的 ApplyConfigUpdate 里加 path == "{path}" 分支，放在所有 path.rfind 前缀判断之前'
            f"（放在后面走不到）；按前缀分发的分节，改 {CONFIG_DIRECTORY}/ 下对应的 SetConfigured*。"
            f"页面确实不回写的，写进 {THIS_FILE} 的 SNAPSHOT_ONLY 并注明原因"
            + (_TABLE_NOTE if path in rows else ""),
        )
        for path, line in snapshot.items()
        if not dispatch.handles(path) and path not in SNAPSHOT_ONLY
    ]
    unsent = [
        Violation(
            WITHOUT_SNAPSHOT,
            SETTINGS_BRIDGE,
            line,
            f"ApplyConfigUpdate 处理了 {path}，但快照没下发它：设置页重开后读不到当前值",
            f"在 {SETTINGS_BRIDGE} 的 BuildConfigMessage 快照里补上这个字段；确实只写不读的，写进 {THIS_FILE} "
            "的 DISPATCH_ONLY 并注明原因"
            + (_TABLE_NOTE if path in rows else ""),
        )
        for path, line in dispatch.exact.items()
        if path not in snapshot and path not in DISPATCH_ONLY and path.partition(".")[0] not in unread
    ]

    violations = [
        Violation(
            TABLE_KEY_BY_HAND,
            SETTINGS_BRIDGE,
            line,
            f"{path} 已经在定义表里，这里又手写了一份{what}：{effect}",
            f"删掉手写的这一处；要给它加副作用或改读法，先把它从 {CONFIG_DIRECTORY}/ 的定义表里拿出来",
        )
        for found, what, effect in (
            (dispatch.compared, "分发分支", "查表在前面先接走，这个分支走不到"),
            (snapshot_paths(code)[0], "快照字段", "遍历定义表时会把它覆盖掉"),
        )
        for path, line in found.items()
        if path in rows
    ]
    hints = []
    for found, line, side in ((undispatched, dispatch.blind, "分发"), (unsent, blind, "快照")):
        if line is None:
            violations += found
            continue
        hints.append(f"{SETTINGS_BRIDGE}:{line}: 这一行让检查认不全{side}，依赖{side}认全的那个方向只提示")
        hints += [f"{item.path}:{item.line}: {item.message}（认不全，只提示）" for item in found]
    hints += [
        f"{SETTINGS_BRIDGE}:{line}: 快照的 {section} 分节有认不出的写法，这一节放过不查"
        for section, line in unread.items()
    ]
    hints += _unbound_page_paths(root, snapshot, unread, dispatch)
    hints += [f"{THIS_FILE}: 例外 {path} 已经用不上，可以删掉" for path in sorted(SNAPSHOT_ONLY) if path not in snapshot]
    return violations, hints

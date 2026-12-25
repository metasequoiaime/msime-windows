import re
import tomllib
from collections import Counter

from .report import Violation
from .sources import closing_brace, code_files, line_of, read, read_code

TEMPLATE = "installer/default_config/config.default.toml"
DEVELOPMENT = "server/assets/config/config.toml"
CONFIG_MODULE = "server/src/config/"
MISSING_FROM_TEMPLATE = "config-key-not-in-template"
TEMPLATE_DRIFT = "config-template-dev-drift"
ENUM_NAME = "config-table-enum-name"
RULES = (MISSING_FROM_TEMPLATE, TEMPLATE_DRIFT, ENUM_NAME)
ENUM_TABLES = ("kBoolConfigItems", "kChoiceConfigItems")
_ENUM_ROW = re.compile(r'(?:Bool|Choice)Config::(\w+)\s*,\s*"(\w+)"\s*,\s*"(\w+)"')

KEY_TABLES = (
    (
        None,
        "engine/contracts/host_settings.h",
        "FANY_IME_HOST_SWITCHES",
        r"#define FANY_IME_HOST_SWITCHES\(X\)(.*?)\n\n",
        r'X\(\w+,[\s\\]*\w+,[\s\\]*"\w+",[\s\\]*"(?P<section>\w+)",[\s\\]*"(?P<key>\w+)"',
    ),
    (
        "input",
        "server/src/config/ime_config_internal.h",
        "kFuzzyPinyinRuleKeys",
        r"kFuzzyPinyinRuleKeys\[\]\s*=\s*\{(.*?)\};",
        r'\{\s*"(\w+)"',
    ),
    (
        "keybindings",
        "engine/contracts/input_state_shortcuts.h",
        "Definitions",
        r"Definitions\s*=\s*\{(.*?)\}\};",
        r'Action::\w+\s*,\s*"(\w+)"',
    ),
    (
        None,
        "server/src/config/bool_config_items.h",
        "kBoolConfigItems",
        r"kBoolConfigItems\s*=\s*\{\{(.*?)\}\};",
        r'BoolConfig::\w+\s*,\s*"(?P<section>\w+)"\s*,\s*"(?P<key>\w+)"',
    ),
    (
        None,
        "server/src/config/value_config_items.h",
        "kChoiceConfigItems",
        r"kChoiceConfigItems\s*=\s*\{\{(.*?)\n\}\};",
        r'ChoiceConfig::\w+\s*,\s*"(?P<section>\w+)"\s*,\s*"(?P<key>\w+)"',
    ),
)

_CARRIED_OVER = "改名前的旧键：升级合并时 MergeTomlIntoTemplate 把它的值搬到新键"
_FALLBACK_ONLY = "改名前的旧键：只在加载时当回退读，升级合并没有搬它的值"
LEGACY_KEYS = {
    ("utility", "unicode_mode"): _CARRIED_OVER,
    ("input", "english_candidate_detail"): _CARRIED_OVER,
    ("general", "paging_mode"): _FALLBACK_ONLY,
    ("input", "tsf_preedit_style"): _FALLBACK_ONLY,
    ("keybindings", "switch_language"): _FALLBACK_ONLY,
    ("voice_input", "notification_sound"): _FALLBACK_ONLY,
}
UPGRADE_MERGE = "server/src/config/ime_config_template.cpp"
THIS_FILE = "scripts/ci/structure_checks/config_keys.py"

_TOML_ACCESS = re.compile(r'\b([A-Za-z_]\w*)\s*\[\s*"(\w+)"\s*\]\s*\[\s*"(\w+)"\s*\]')
_WRITE_ONE = re.compile(r'\bWriteConfiguredValue\s*\(\s*"(\w+)"\s*,\s*"(\w+)"\s*,')
_WRITE_STATEMENT = re.compile(r"WriteConfiguredValues\s*\(|ConfigValueUpdate\b|\b(?:updates|writes)\.push_back\s*\(")
_WRITE_TRIPLE = re.compile(r'\{\s*"(\w+)"\s*,\s*"(\w+)"\s*,')
_KEYED_HELPER = re.compile(
    r"(?:\bauto\s+(\w+)\s*=\s*\[[^\]]*\]|\b(?:bool|std::string|int)\s+(\w+))\s*\(\s*const char\s*\*\s*(\w+)\b[^;{]*\{"
)
_SECTION_LITERAL = re.compile(r'"\[(\w+)\]"')
_FUNCTION_END = re.compile(r"^\}", re.M)
_HAND_PARSED_KEY = re.compile(r'(?:\bkey\s*[!=]=|\bsubstr\(0,\s*\w+\)\s*\)\s*[!=]=|\bvalues\.find\()\s*"(\w+)"')


def template_keys(root, relative):
    text = read(root, relative)
    lines, section, quote = {}, "", None
    for number, line in enumerate(text.split("\n"), 1):
        if quote:
            if line.count(quote) % 2:
                quote = None
            continue
        header = re.match(r"\s*\[([^\[\]]+)\]\s*(?:#.*)?$", line)
        if header:
            section = header.group(1).strip()
            continue
        assignment = re.match(r"\s*([\w-]+)\s*=(.*)", line)
        if assignment:
            lines[(section, assignment.group(1))] = number
            for delimiter in ('"""', "'''"):
                if assignment.group(2).count(delimiter) % 2:
                    quote = delimiter

    def walk(table, prefix):
        for key, value in table.items():
            if isinstance(value, dict):
                yield from walk(value, f"{prefix}.{key}" if prefix else key)
            else:
                yield prefix, key

    try:
        document = tomllib.loads(text)
    except tomllib.TOMLDecodeError as error:
        raise ValueError(f"{relative} 不是合法的 TOML：{error}") from error
    return {key: lines.get(key, 1) for key in walk(document, "")}


def key_table(root, name):
    section, path, _, block, item = next(table for table in KEY_TABLES if table[2] == name)
    code = read_code(root, path)
    found = re.search(block, code, re.S)
    if not found:
        raise ValueError(
            f"{path} 里找不到键表 {name}；表改名或搬走后，请同步改 scripts/ci/structure_checks/config_keys.py 的 KEY_TABLES"
        )
    return [
        (
            section or match["section"],
            match[1] if section else match["key"],
            path,
            line_of(code, found.start(1) + match.start()),
        )
        for match in re.finditer(item, found.group(1))
    ]


def _camel(name):
    return "".join(part[:1].upper() + part[1:] for part in name.split("_"))


def misnamed_rows(root, template):
    shared = {key for key, count in Counter(key for _, key in template).items() if count > 1}
    for _, path, name, block, _ in KEY_TABLES:
        if name not in ENUM_TABLES:
            continue
        code = read_code(root, path)
        found = re.search(block, code, re.S)
        for match in _ENUM_ROW.finditer(found.group(1)):
            written, section, key = match.groups()
            expected = (_camel(section) if key in shared else "") + _camel(key)
            if written != expected:
                line = line_of(code, found.start(1) + match.start())
                yield Violation(
                    ENUM_NAME,
                    path,
                    line,
                    f"[{section}].{key} 这一行的枚举项叫 {written}，按键名应叫 {expected}：名字和键对不上时，"
                    "两行键名写反了也看不出来",
                    f"键名没写错就把枚举项改名为 {expected}（连同引用处）；是键名写错了就改回来。"
                    "出厂模板里同一个键名出现在多个分节时，名字前面加分节名",
                )


def used_keys(root, sections):
    for path in code_files(root, "server/src", "windows/src"):
        code = read_code(root, path)
        in_config_module = path.startswith(CONFIG_MODULE)
        for match in _TOML_ACCESS.finditer(code):
            variable, section, key = match.groups()
            if variable == "tbl" or (in_config_module and section in sections):
                yield (section,), key, path, line_of(code, match.start())
        for match in _WRITE_ONE.finditer(code):
            yield (match.group(1),), match.group(2), path, line_of(code, match.start())
        if in_config_module:
            for section, key, offset in helper_keys(code):
                yield (section,), key, path, line_of(code, offset)
            for statement in re.finditer(r"[^;]+", code):
                if not _WRITE_STATEMENT.search(statement.group()):
                    continue
                for match in _WRITE_TRIPLE.finditer(statement.group()):
                    offset = statement.start() + match.start()
                    yield (match.group(1),), match.group(2), path, line_of(code, offset)
        for candidates, key, offset in hand_parsed_keys(code, sections):
            yield candidates, key, path, line_of(code, offset)


def helper_keys(code):
    """节名写死、键名由首个形参传入的读写函数：键名在调用处。"""
    for helper in _KEYED_HELPER.finditer(code):
        name, parameter = helper.group(1) or helper.group(2), helper.group(3)
        body = code[helper.end() - 1 : closing_brace(code, helper.end() - 1)]
        uses = rf'\w+\s*\[\s*"(\w+)"\s*\]\s*\[\s*{parameter}\s*\]|\bWriteConfiguredValue\s*\(\s*"(\w+)"\s*,\s*{parameter}\s*,'
        for section in {read or written for read, written in re.findall(uses, body)}:
            for call in re.finditer(rf'\b{name}\s*\(\s*"(\w+)"', code):
                yield section, call.group(1), call.start()


def hand_parsed_keys(code, sections):
    file_sections = set(_SECTION_LITERAL.findall(code))
    if not file_sections & sections:
        return
    start = 0
    for end in [match.end() for match in _FUNCTION_END.finditer(code)] + [len(code)]:
        candidates = tuple(sorted(set(_SECTION_LITERAL.findall(code, start, end))))
        if candidates:
            for match in _HAND_PARSED_KEY.finditer(code, start, end):
                yield candidates, match.group(1), match.start()
        start = end


def check(root):
    template = template_keys(root, TEMPLATE)
    development = template_keys(root, DEVELOPMENT)
    sections = {section for section, _ in template}

    used = list(used_keys(root, sections))
    for table in KEY_TABLES:
        used += [((section,), key, path, line) for section, key, path, line in key_table(root, table[2])]

    violations, reported = list(misnamed_rows(root, template)), set()
    for candidates, key, path, line in used:
        if any((section, key) in template or (section, key) in LEGACY_KEYS for section in candidates):
            continue
        name = " 或 ".join(f"[{section}].{key}" for section in candidates)
        if (name, path) in reported:
            continue
        reported.add((name, path))
        violations.append(
            Violation(
                MISSING_FROM_TEMPLATE,
                path,
                line,
                f"代码读写了 {name}，但出厂模板没有这个键，用户改过的值会在升级时丢失",
                f"分两种。新加的键：连同默认值写进 {TEMPLATE} 对应的分节，并同步写进 {DEVELOPMENT}。"
                f"改名后只为读到老用户旧值的旧键：不要写进模板（写了用户的值照样丢），在 {UPGRADE_MERGE} 的 "
                f'MergeTomlIntoTemplate 里加 inherit("新节", "新键", "旧节", "旧键") 把值搬到新键，'
                f"再把旧键登记进 {THIS_FILE} 的 LEGACY_KEYS",
            )
        )

    for here, here_path, there, there_path in (
        (template, TEMPLATE, development, DEVELOPMENT),
        (development, DEVELOPMENT, template, TEMPLATE),
    ):
        for section, key in sorted(here.keys() - there.keys()):
            violations.append(
                Violation(
                    TEMPLATE_DRIFT,
                    here_path,
                    here[(section, key)],
                    f"[{section}].{key} 只在这个文件里有，{there_path} 没有",
                    f"两个文件要有同一套键：在 {there_path} 的 [{section}] 里补上；没有代码读它就从 {here_path} 删掉",
                )
            )
    return violations, unused_hints(root, template)


def unused_hints(root, template):
    literals = set()
    for path in code_files(root, "server/src", "windows/src", "engine"):
        literals.update(re.findall(r'"(\w+)"', read_code(root, path)))
    prefixes = tuple(literal for literal in literals if literal.endswith("_") and len(literal) > 1)
    return [
        f"{TEMPLATE}:{line}: [{section}].{key} 在源码里找不到读它的地方；确认不用后可从两份配置里删掉"
        for (section, key), line in sorted(template.items(), key=lambda item: item[1])
        if key not in literals and not key.startswith(prefixes)
    ]

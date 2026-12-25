import re
import tomllib
from dataclasses import dataclass

from .globals_scan import file_scope_variables
from .report import Violation
from .sources import closing_brace, code_files, line_of, read, read_code

MUTABLE_GLOBAL = "mutable-global"
PENDING_REMOVAL = "global-pending-removal"
RULES = (MUTABLE_GLOBAL, PENDING_REMOVAL)
NO_BASELINE = (MUTABLE_GLOBAL,)
PER_FILE = (PENDING_REMOVAL,)

REGISTRY = "scripts/ci/structure_checks/globals.toml"
SCOPE = ("server/src/ipc", "server/src/typing", "server/src/global")
USER_SCOPE = "server/src"
DESCRIPTIONS = ("file", "what", "owner", "writers")

_NAMESPACE = re.compile(r"\bnamespace\s+([\w:]+)\s*\{")
_STRING = re.compile(r'"(?:\\.|[^"\\\n])*"')

_QUESTIONS = (
    "先问三句：能不能当参数、返回值或对象成员（能就别做全局，本身不变的声明为 const / constexpr）；"
    "它归哪个模块（会话状态归 typing::TypingSession）；谁会改它。"
    f"确实消不掉，再到 {REGISTRY} 登记名字、所在文件、是什么、归属、谁能写、为什么消不掉"
)


@dataclass(frozen=True)
class Entry:
    file: str
    name: str
    users: frozenset
    line: int


@dataclass(frozen=True)
class Definition:
    line: int
    namespace: str


def check(root):
    entries, violations = _registry(read(root, REGISTRY))
    codes = {path: _STRING.sub('""', read_code(root, path)) for path in code_files(root, USER_SCOPE)}
    definitions, clashes = _definitions(root)
    violations += clashes
    registered = {(entry.file, entry.name): entry for entry in entries}
    for (path, name), definition in definitions.items():
        if (path, name) not in registered:
            violations.append(_violation(path, definition.line, name, f"文件级可变全局 {name} 没有登记", _QUESTIONS))
    for key, entry in registered.items():
        if key in definitions:
            violations += _users(entry, definitions[key].namespace.split("::")[-1], codes)
        else:
            violations.append(_missing(entry, definitions))
    return violations, []


def _definitions(root):
    definitions, clashes = {}, []
    for path in code_files(root, *SCOPE):
        code = read_code(root, path)
        for name, offset in file_scope_variables(code):
            found = Definition(line_of(code, offset), _namespace_at(code, offset))
            first = definitions.setdefault((path, name), found)
            if first.namespace != found.namespace:
                clashes.append(
                    _violation(
                        path,
                        found.line,
                        name,
                        f"第 {first.line} 行另一个命名空间里还有同名全局 {name}；登记按文件加名字记，两个分不开",
                        "给其中一个改名",
                    )
                )
    return definitions, clashes


def _namespace_at(code, offset):
    enclosing = [
        match.group(1)
        for match in _NAMESPACE.finditer(code)
        if match.end() <= offset <= closing_brace(code, match.end() - 1)
    ]
    return "::".join(enclosing)


def _registry(text):
    entries, violations, seen = [], [], set()
    for group in tomllib.loads(text).get("group", []):
        users = group.get("users", {})
        names = group.get("names", [])
        line = _line_in_registry(text, names[0]) if names else 1

        def broken(problem, name=""):
            where = _line_in_registry(text, name) if name else line
            violations.append(_violation(REGISTRY, where, name, f"登记项 {name} {problem}", "按 scripts/ci/structure_checks/README.md〈可变全局登记〉补齐或删掉"))

        for field in DESCRIPTIONS:
            if not group.get(field):
                broken(f"缺 {field}", names[0] if names else "")
        if bool(group.get("keep")) == bool(group.get("remove")):
            broken("要在 keep（为什么消不掉）和 remove（待消除：打算怎么消）里写且只写一个", names[0] if names else "")
        for name in set(users) - set(names):
            broken("出现在 users 里但不在 names 里", name)
        for name in names:
            key = group.get("file", ""), name
            if key in seen:
                broken("重复登记", name)
            seen.add(key)
            entries.append(Entry(key[0], name, frozenset(users.get(name, ())), _line_in_registry(text, name)))
            if group.get("remove"):
                violations.append(_pending(name, _line_in_registry(text, name)))
    return entries, violations


def _pending(name, line):
    return Violation(
        PENDING_REMOVAL,
        REGISTRY,
        line,
        f"{name} 标成了待消除（remove），待消除的个数只许减少",
        "两条出路：现在消掉它，连登记一起删；或把 remove 换成 keep，写明它为什么消不掉",
        value=name,
    )


def _line_in_registry(text, name):
    offset = text.find(f'"{name}"')
    return line_of(text, offset) if offset >= 0 else 1


def _users(entry, namespace, codes):
    declaration = re.compile(rf'\bextern\s+(?!")[^;(){{}}=]*?\b{entry.name}\s*(?:\[[^\]]*\]\s*)?;')
    exposed = entry.file.endswith(".h") or any(declaration.search(code) for code in codes.values())
    found = {}
    if exposed:
        for path, code in codes.items():
            if path != entry.file:
                offset = _use(declaration.sub(_blank, code), entry.name, namespace, path in entry.users)
                if offset is not None:
                    found[path] = line_of(code, offset)
    for path in sorted(set(found) - entry.users):
        yield _violation(
            path,
            found[path],
            entry.name,
            f"这个文件引用了 {entry.file} 的可变全局 {entry.name}，登记的使用方里没有它",
            "若它只是同名的局部变量、参数或成员，改个名即可，不要去登记。确实用的是这个全局：先想能不能把需要的值当参数传进来（只读收 const 引用，要改收非 const 引用）；"
            f"确实要直接引用，在 {REGISTRY} 里这一项的 users 加上这个文件，并核对“谁能写”",
        )
    for path in sorted(entry.users - set(found)):
        yield _violation(
            REGISTRY, entry.line, entry.name, f"登记说 {path} 使用 {entry.name}，那里没有引用它", "从 users 里删掉"
        )


def _blank(match):
    return re.sub(r"[^\n]", " ", match.group())


def _use(code, name, namespace, listed):
    reference = _first_reference(code, name, namespace)
    if reference is None or listed or not _declares_namesake(code, name):
        return reference
    qualified = re.search(rf"\b{namespace}::{name}\b" if namespace else rf"(?<![\w:>])::{name}\b", code)
    return qualified.start() if qualified else None


def _declares_namesake(code, name):
    return re.search(
        r"(?<![\w.:>])(?!(?:return|delete|throw|co_return|co_yield|case|else|goto|new)\b)"
        r"[A-Za-z_][\w:]*(?:<[^;(){}]*>)?(?:[ \t]+|[ \t]*\*+[ \t]*|[ \t]*(?<!&)&(?!&)[ \t]*)"
        rf"{name}\s*(?=\[|\{{|;|,|\)|=(?!=))",
        code,
    )


def _first_reference(code, name, namespace):
    member = r"(?<![\w.])(?<!->)"
    if not namespace:
        pattern = rf"{member}(?<!\w::){name}\b"
    elif re.search(rf"\bnamespace\s+(?:\w+::)*{namespace}\b\s*[;{{]", code):
        pattern = rf"\b{namespace}::{name}\b|{member}(?<!::){name}\b"
    else:
        pattern = rf"\b{namespace}::{name}\b"
    match = re.search(pattern, code)
    return match.start() if match else None


def _missing(entry, definitions):
    elsewhere = sorted(path for path, name in definitions if name == entry.name)
    problem = f"代码里在 {'、'.join(elsewhere)}" if elsewhere else "代码里没有"
    return _violation(
        REGISTRY,
        entry.line,
        entry.name,
        f"登记的 {entry.name} 在 {entry.file}，{problem}",
        "搬走或改名就改登记，删掉了就删登记",
    )


def _violation(path, line, name, message, fix):
    return Violation(MUTABLE_GLOBAL, path, line, message, fix, value=name or message)

import re
import tomllib
from collections import Counter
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
USERS = {
    "server/src": ("server/src",),
    "windows/src": ("windows/src",),
    "engine": ("engine", "server/src", "windows/src"),
    "ui": ("ui", "server/src"),
}
SCOPE = tuple(USERS)
NOT_DEFINED_HERE = (
    "server/src/config/",
    "engine/voice/platforms/",
    "engine/voice/third_party/",
    "engine/ngram/kenlm/",
    "engine/ngram/octagram/darts.h",
    "engine/utfcpp/",
    "engine/googlepinyinime-rev/",
)
SKIPPED_DIRECTORIES = {"test", "examples"}
DESCRIPTIONS = ("file", "what", "owner", "writers")

_NAMESPACE = re.compile(r"\bnamespace\s+([\w:]+)\s*\{")
_GROUP = re.compile(r"^\[\[group\]\]", re.M)
_STRING = re.compile(r'"(?:\\.|[^"\\\n])*"')
_WORD = re.compile(r"\w+")
_EXTERN = re.compile(r'\bextern\s+(?!")[^;(){}=]*?\b(\w+)\s*(?:\[[^\]]*\]\s*)?;')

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
    sources = _Sources(root)
    definitions, clashes = _definitions(root)
    violations += clashes
    registered = {(entry.file, entry.name): entry for entry in entries}
    for (path, name), definition in definitions.items():
        if (path, name) not in registered:
            violations.append(_violation(path, definition.line, name, f"文件级可变全局 {name} 没有登记", _QUESTIONS))
    for key, entry in registered.items():
        if key in definitions:
            violations += _users(entry, definitions[key].namespace.split("::")[-1], sources)
        else:
            violations.append(_missing(entry, definitions, registered))
    return violations, []


def carry_renames(root, baseline):
    stock = baseline.get(PENDING_REMOVAL, {}).get(REGISTRY, [])
    entries, violations = _registry(read(root, REGISTRY))
    pending = Counter(violation.value for violation in violations if violation.rule == PENDING_REMOVAL)
    arrived = sorted((pending - Counter(stock)).elements())
    vanished = sorted((Counter(stock) - Counter(entry.name for entry in entries)).elements())
    renamed = list(zip(vanished, arrived))
    if not renamed:
        return baseline, []
    names = Counter(stock) - Counter(old for old, _ in renamed) + Counter(new for _, new in renamed)
    carried = {**baseline, PENDING_REMOVAL: {REGISTRY: sorted(names.elements())}}
    pairs = "、".join(f"{old} 改为 {new}" for old, new in renamed)
    return carried, [f"待消除的全局按改名放行（{pairs}），总数不变；请运行 --update-baseline 并提交基线"]


class _Sources:
    def __init__(self, root):
        self.codes = {path: _STRING.sub('""', read_code(root, path)) for path in _code_files(root, *SCOPE)}
        self.naming, self.externs = {}, {scope: set() for scope in SCOPE}
        for path, code in self.codes.items():
            for word in set(_WORD.findall(code)):
                self.naming.setdefault(word, []).append(path)
            self.externs[_scope_of(path)].update(_EXTERN.findall(code))

    def users_of(self, entry):
        scopes = USERS[_scope_of(entry.file)]
        exposed = entry.file.endswith(".h") or any(entry.name in self.externs[scope] for scope in scopes)
        if not exposed:
            return []
        return [
            path for path in self.naming.get(entry.name, ()) if path != entry.file and _scope_of(path) in scopes
        ]


def _scope_of(path):
    return next(scope for scope in SCOPE if path.startswith(scope + "/"))


def _code_files(root, *directories):
    for path in code_files(root, *directories):
        if not SKIPPED_DIRECTORIES.intersection(path.split("/")):
            yield path


def _definitions(root):
    definitions, clashes = {}, []
    for path in _code_files(root, *SCOPE):
        if path.startswith(NOT_DEFINED_HERE):
            continue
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
    starts = [match.start() for match in _GROUP.finditer(text)]
    for position, group in enumerate(tomllib.loads(text).get("group", [])):
        start = starts[position] if position < len(starts) else 0
        users = group.get("users", {})
        names = group.get("names", [])
        line = _line_in_registry(text, names[0], start) if names else 1

        def broken(problem, name=""):
            where = _line_in_registry(text, name, start) if name else line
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
            where = _line_in_registry(text, name, start)
            entries.append(Entry(key[0], name, frozenset(users.get(name, ())), where))
            if group.get("remove"):
                violations.append(_pending(name, where))
    return entries, violations


def _pending(name, line):
    return Violation(
        PENDING_REMOVAL,
        REGISTRY,
        line,
        f"{name} 标成了待消除（remove），待消除的个数只许减少",
        "三条出路：现在消掉它，连登记一起删；或把 remove 换成 keep，写明它为什么消不掉；"
        "只是改了名，就在同一次改动里删掉旧名的登记、新名照样写 remove，待消除总数不变即放行，再运行 --update-baseline 提交基线",
        value=name,
    )


def _line_in_registry(text, name, start):
    offset = text.find(f'"{name}"', start)
    return line_of(text, offset) if offset >= 0 else 1


def _users(entry, namespace, sources):
    declaration = re.compile(rf'\bextern\s+(?!")[^;(){{}}=]*?\b{entry.name}\s*(?:\[[^\]]*\]\s*)?;')
    found = {}
    for path in sources.users_of(entry):
        code = sources.codes[path]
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


def _missing(entry, definitions, registered):
    elsewhere = sorted(path for path, name in definitions if name == entry.name and (path, name) not in registered)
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

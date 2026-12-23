import re

_TOKEN = re.compile(r""""(?:\\.|[^"\\\n])*"|\b\d[\w']*|'(?:\\.|[^'\\\n])*'|^[ \t]*\#(?:[^\n]*\\\n)*[^\n]*|[{};]""", re.M)
_NAMESPACE_HEAD = re.compile(r'\bnamespace\b[\w\s:]*$|\bextern\s*"C"\s*$')
_NOT_A_VARIABLE = re.compile(
    r"(?:using|typedef|template|class|struct|enum|union|friend|static_assert|extern|namespace)\b"
)
_TYPE_BODY = re.compile(r"\b(?:class|struct|enum|union)\b|\)")
_TEMPLATE_ARGUMENTS = re.compile(r"<[^<>]*>")
_IMMUTABLE = re.compile(r"\bconstexpr\b|\bconst\b(?![^*]*\*)")
_CONSTANT_PREFIX = re.compile(r"\b(?:constexpr|const)\b")
_SYNCHRONIZATION = re.compile(r"\b(?:\w*mutex|condition_variable\w*|once_flag|SRWLOCK|CRITICAL_SECTION|thread_local)\b")
_HAS_TYPE = re.compile(r"[\s*&>]")


def file_scope_variables(code):
    scopes, start, constant_type = [], 0, ""
    for match in _TOKEN.finditer(code):
        token = match.group()
        head = code[start : match.start()]
        if token.lstrip().startswith("#"):
            start = match.end()
        elif token == "{":
            scope = _scope_opened_by(head, scopes)
            if scope == "block" and not scopes and _CONSTANT_PREFIX.search(head) and _TYPE_BODY.search(head):
                constant_type = head
            scopes.append(scope)
            if scope == "namespace":
                start = match.end()
        elif token == "}":
            if scopes and scopes.pop() != "initializer" and "block" not in scopes:
                start = match.end()
        elif token == ";" and (not scopes or scopes[-1] == "namespace"):
            name = _mutable_variable(constant_type + head)
            if name:
                yield name, start + len(head) - len(head.lstrip())
            start, constant_type = match.end(), ""


def _scope_opened_by(head, scopes):
    if "block" in scopes:
        return "block"
    if _NAMESPACE_HEAD.search(head):
        return "namespace"
    if re.search(r"(?:=|[\w>\]])\s*$", head) and not _TYPE_BODY.search(head):
        return "initializer"
    return "block"


def _mutable_variable(statement):
    text = " ".join(statement.split())
    if not text or _NOT_A_VARIABLE.match(text) or re.search(r"\boperator\b", text):
        return None
    declaration = re.split(r"=|\{", text)[0]
    previous = None
    while previous != declaration:
        previous, declaration = declaration, _TEMPLATE_ARGUMENTS.sub("", declaration)
    if "(" in declaration or _IMMUTABLE.search(declaration) or _SYNCHRONIZATION.search(statement):
        return None
    if not _HAS_TYPE.search(declaration.strip()):
        return None
    name = re.search(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*$", declaration)
    return name.group(1) if name else None

import re

_TOKEN = re.compile(r""""(?:\\.|[^"\\\n])*"|\b\d[\w']*|'(?:\\.|[^'\\\n])*'|^[ \t]*\#(?:[^\n]*\\\n)*[^\n]*|[{};]""", re.M)
_QUOTED = re.compile(r""""(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'""")
_NAMESPACE_HEAD = re.compile(r'\bnamespace\b[\w\s:]*$|\bextern\s*"C"\s*$')
_NOT_A_VARIABLE = re.compile(
    r"(?:using|typedef|template|class|struct|enum|union|friend|static_assert|extern|namespace)\b"
)
_AGGREGATE = re.compile(r"\b(?:class|struct|enum|union)\b")
_AGGREGATE_BODY = re.compile(
    r"\b(?:class|struct|union|enum(?:\s+(?:class|struct))?)(?:\s+[\w:]+(?:\s*<[^{};=]*>)?)?(?:\s+final)?\s*(?::(?!:)[^={};]*)?$"
)
_LAMBDA_INITIALIZER = re.compile(r"=\s*\[[^\[\]]*\]\s*(?:\([^{}]*\))?[^{}()]*$")
_ELABORATED = re.compile(
    r"^((?:(?:static|inline|volatile|const)\s+)*)(?:struct|class|union|enum)\s+"
    r"(?=[\w:]+(?:\s*<[^;{}]*>)?(?:\s*[*&]+\s*|\s+)\w+\s*(?:$|=|\[))"
)
_ALIGNAS = re.compile(r"\balignas\s*\([^()]*\)\s*")
_DECLTYPE = re.compile(r"\bdecltype\s*\((?:[^()]|\([^()]*\))*\)")
_LINKED_DEFINITION = re.compile(r'^extern "C"\s+(?=[^(]*[={])')
_TEMPLATE_ARGUMENTS = re.compile(r"<[^<>]*>")
_IMMUTABLE = re.compile(r"\bconstexpr\b|\bconst\b(?![^*]*\*)")
_CONSTANT_PREFIX = re.compile(r"\b(?:constexpr|const)\b")
_SYNCHRONIZATION = re.compile(r"\b(?:\w*mutex|condition_variable\w*|once_flag|SRWLOCK|CRITICAL_SECTION|thread_local)\b")
_HAS_TYPE = re.compile(r"[\s*&>]")
_SIZED_CONSTRUCTION = re.compile(r"\(\s*\w+(?:\.|->)\w+\(\s*\)\s*\)$")


def file_scope_variables(code):
    scopes, start, aggregate = [], 0, ""
    for match in _TOKEN.finditer(code):
        token = match.group()
        if token.lstrip().startswith("#"):
            start = match.end()
        elif token == "{":
            nested = "block" in scopes or "initializer" in scopes
            scope = "block" if nested else _scope_opened_by(code[start : match.start()])
            if scope == "block" and not scopes and _AGGREGATE_BODY.search(code[start : match.start()]):
                aggregate = code[start : match.start()]
            scopes.append(scope)
            if scope == "namespace":
                start = match.end()
        elif token == "}":
            if scopes and scopes.pop() != "initializer" and not {"block", "initializer"}.intersection(scopes):
                start = match.end()
        elif token == ";" and (not scopes or scopes[-1] == "namespace"):
            head = code[start : match.start()]
            name = _mutable_variable(_declaring(aggregate, head))
            if name:
                yield name, start + len(head) - len(head.lstrip())
            start, aggregate = match.end(), ""


def _declaring(aggregate, head):
    if not aggregate:
        return head
    if not head.strip():
        return ""
    return f"{aggregate[: _AGGREGATE_BODY.search(aggregate).start()]} Aggregate {head}"


def _scope_opened_by(head):
    if _NAMESPACE_HEAD.search(head):
        return "namespace"
    head = _DECLTYPE.sub("decltype_t", _ALIGNAS.sub("", head))
    unquoted = _QUOTED.sub("", head)
    if unquoted.count("(") > unquoted.count(")"):
        return "initializer"
    if _LAMBDA_INITIALIZER.search(head):
        return "initializer"
    if _AGGREGATE.search(head):
        return "initializer" if head.rstrip().endswith("=") and ")" not in head else "block"
    if re.search(r"(?:=|[\w>\]])\s*$", head) and ")" not in head:
        return "initializer"
    return "block"


def _mutable_variable(statement):
    linked = " ".join(statement.split()).replace("EXTERN_C ", 'extern "C" ', 1)
    text = _ALIGNAS.sub("", _LINKED_DEFINITION.sub("", linked))
    text = _ELABORATED.sub(r"\1", _DECLTYPE.sub("decltype_t", text))
    if not text or _NOT_A_VARIABLE.match(text) or re.search(r"\boperator\b", text):
        return None
    declaration = re.split(r"=|\{", _SIZED_CONSTRUCTION.sub("", text))[0]
    previous = None
    while previous != declaration:
        previous, declaration = declaration, _TEMPLATE_ARGUMENTS.sub("", declaration)
    if "(" in declaration or _IMMUTABLE.search(declaration) or _SYNCHRONIZATION.search(re.split(r"=|\{", text)[0]):
        return None
    if not _HAS_TYPE.search(declaration.strip()):
        return None
    name = re.search(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*$", declaration)
    return name.group(1) if name else None

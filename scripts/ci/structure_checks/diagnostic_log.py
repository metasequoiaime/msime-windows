import re

from .report import Violation
from .sources import code_files, line_of, read_code

RAW_KEY = "diagnostic-log-raw-key"
RULES = (RAW_KEY,)
NO_BASELINE = RULES

DIRECTORIES = ("server/src", "windows/src")
LABEL_HEADER = "engine/contracts/diagnostic_key_label.h"

_LOG_ENTRY = re.compile(
    r"\b(?:\w*DIAG_LOGF|DiagnosticLog::Write(?:Tsf)?|QueueTsf\w*Diagnostic\w*|DebugTsfKeyLatency|"
    r"_DebugCompositionRecovery)\s*\("
)
_COMPILED_OUT_ENTRY = re.compile(r"\bFANY_IPC_LOG\w*\s*\(")
_LABEL_CALL = re.compile(r"\bFanyImeDiagnosticKey::Label\s*\(")
_TOKEN = re.compile(r""""(?:\\.|[^"\\\n])*"|\b\d[\w']*|'(?:\\.|[^'\\\n])*'|[()]""")
_KEY_FIELD = re.compile(r"(?i)\b(?:vk|wch|keycode|scan_?code)\s*=")
_KEY_VALUE = re.compile(r"\b(?:keycode|_?wch|translatedWch|vk|code|_?uCode|virtualKey|scanCode|scan_code|keyText)\b(?!\s*\()")


def _call_ends(code, pattern):
    for match in pattern.finditer(code):
        depth = 0
        for token in _TOKEN.finditer(code, match.end() - 1):
            if token.group() == "(":
                depth += 1
            elif token.group() == ")":
                depth -= 1
                if depth == 0:
                    yield match.start(), token.end()
                    break


def _without(code, spans):
    for start, end in spans:
        code = code[:start] + re.sub(r"[^\n]", " ", code[start:end]) + code[end:]
    return code


def _key_fields(code):
    compiled_out = list(_call_ends(code, _COMPILED_OUT_ENTRY))
    for token in _TOKEN.finditer(_without(code, compiled_out)):
        if token.group().startswith('"') and _KEY_FIELD.search(token.group()):
            yield token.start()


def _key_values(code):
    unlabelled = _without(code, list(_call_ends(code, _LABEL_CALL)))
    values_only = _TOKEN.sub(lambda t: t.group() if t.group() in "()" else " " * len(t.group()), unlabelled)
    for start, end in _call_ends(unlabelled, _LOG_ENTRY):
        for match in _KEY_VALUE.finditer(values_only, start, end):
            yield match.start()


def check(root):
    violations = []
    for path in code_files(root, *DIRECTORIES):
        code = read_code(root, path)
        lines = sorted({line_of(code, offset) for offset in (*_key_fields(code), *_key_values(code))})
        violations += [
            Violation(
                RAW_KEY,
                path,
                line,
                "往诊断日志里写了虚拟键码、字符或扫描码；日志里照着能还原打过的内容，密码也在内",
                f"记 key={{}}，实参换成 FanyImeDiagnosticKey::Label(键码, 字符)（定义在 {LABEL_HEADER}），它只给类别或功能键名",
            )
            for line in lines
        ]
    return violations, []

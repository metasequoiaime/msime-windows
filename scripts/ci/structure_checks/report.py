import json
from collections import Counter
from dataclasses import dataclass


@dataclass(frozen=True)
class Violation:
    rule: str
    path: str
    line: int
    message: str
    fix: str
    value: str = ""

    def render(self):
        return f"{self.path}:{self.line}: [{self.rule}] {self.message}\n    改法：{self.fix}"


class RuleErrors(Exception):
    def __init__(self, messages, violations):
        super().__init__("；".join(messages))
        self.messages, self.violations = messages, violations


def source_line(root, violation):
    lines = (root / violation.path).read_text(encoding="utf-8-sig", errors="replace").split("\n")
    return lines[violation.line - 1].strip()


def group(root, violations):
    groups = {}
    for violation in violations:
        entry = violation.value or source_line(root, violation)
        groups.setdefault((violation.rule, violation.path), []).append((entry, violation))
    return groups


def load_baseline(path):
    return json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}


def save_baseline(path, baseline):
    text = json.dumps(baseline, indent=2, sort_keys=True) + "\n"
    path.write_text(text, encoding="utf-8", newline="\n")


def totals(baseline, rule):
    return sum(len(texts) for texts in baseline.get(rule, {}).values())


def found_in(groups, rule):
    return [entry for (found_rule, _), entries in sorted(groups.items()) if found_rule == rule for entry in entries]


def distribution(groups, rule):
    return {path: len(entries) for (found_rule, path), entries in groups.items() if found_rule == rule}


def not_in_baseline(found, baseline, rule):
    stock = Counter(text for texts in baseline.get(rule, {}).values() for text in texts)
    present = Counter(text for text, _ in found)
    for text, violation in found:
        if not stock[text]:
            yield "新增", violation
        elif present[text] > stock[text]:
            yield f"同样内容有 {present[text]} 处，其中 {present[text] - stock[text]} 处是新增", violation


def not_in_file_baseline(groups, baseline, rule):
    for (found_rule, path), entries in sorted(groups.items()):
        if found_rule == rule:
            yield from not_in_baseline(entries, {rule: {path: baseline.get(rule, {}).get(path, [])}}, rule)


def lowered_baseline(groups, baseline, rules, hint_only, per_file=()):
    result = {}
    for rule in rules:
        grown = len(found_in(groups, rule)) > totals(baseline, rule)
        if rule in per_file:
            grown = any(not_in_file_baseline(groups, baseline, rule))
        if rule not in hint_only and rule in baseline and grown:
            result[rule] = baseline[rule]
            continue
        result[rule] = {
            path: sorted(text for text, _ in entries)
            for (found_rule, path), entries in groups.items()
            if found_rule == rule
        }
    return result

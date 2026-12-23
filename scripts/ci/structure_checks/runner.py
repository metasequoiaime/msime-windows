import argparse
from pathlib import Path

from . import boundaries, config_keys, settings_bridge
from .report import (
    RuleErrors,
    distribution,
    found_in,
    group,
    load_baseline,
    lowered_baseline,
    not_in_baseline,
    save_baseline,
    totals,
)
from .sources import MissingSource, last_read

CHECKS = (config_keys, settings_bridge, boundaries)
BASELINE = "scripts/ci/structure_checks/baseline.json"


def main(argv=None, checks=CHECKS):
    parser = argparse.ArgumentParser(description="结构规则检查；规则说明见 scripts/ci/structure_checks/README.md")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--update-baseline", action="store_true", help="按当前分布重写基线；判红的规则总数只会减少")
    arguments = parser.parse_args(argv)

    violations, hints, rules, hint_only, errors = [], [], [], set(), []
    for check in checks:
        rules += check.RULES
        hint_only.update(getattr(check, "HINT_ONLY", ()))
        try:
            found, notes = check.check(arguments.root)
        except RuleErrors as error:
            found, notes = error.violations, []
            errors += error.messages
        except MissingSource as error:
            found, notes = [], []
            errors.append(f"{'、'.join(check.RULES)}：{error}。{_where_to_fix(checks, error.relative)}")
        except Exception as error:
            found, notes = [], []
            at = "".join(last_read)
            errors.append(f"{'、'.join(check.RULES)} 出错（最后读的文件 {at}）：{type(error).__name__}: {error}")
        violations += found
        hints += notes

    groups = group(arguments.root, violations)
    baseline_path = arguments.root / BASELINE
    baseline = load_baseline(baseline_path)
    if arguments.update_baseline and not errors:
        baseline = lowered_baseline(groups, baseline, rules, hint_only)
        save_baseline(baseline_path, baseline)

    failures = []
    for rule in rules:
        lines = _report_rule(rule, groups, baseline, rule in hint_only)
        if lines and rule not in hint_only and lines[0].startswith("\n"):
            failures += lines
        else:
            hints += lines
    for line in [f"结构检查无法运行：{error}" for error in errors] + failures:
        print(line)
    for hint in hints:
        print(f"提示 {hint}")
    print("基线存量总数（只许减少，评审时对一下）：" + "，".join(f"{rule}={totals(baseline, rule)}" for rule in rules))
    if failures or errors:
        print("不是你改的文件，先看 develop 的 CI 是否也红")
        return 1
    print("结构检查通过")
    return 0


def _report_rule(rule, groups, baseline, hint_only):
    found, allowed = found_in(groups, rule), totals(baseline, rule)
    if len(found) <= allowed:
        before = {path: len(texts) for path, texts in baseline.get(rule, {}).items()}
        if distribution(groups, rule) == before:
            return []
        return [f"{rule} 现在 {len(found)} 处（基线 {allowed} 处），分布有变化；请运行 --update-baseline 并提交基线"]
    listed = list(not_in_baseline(found, baseline, rule))
    if hint_only:
        return [
            f"{rule} 现在 {len(found)} 处，比基线多 {len(found) - allowed} 处（只提示，不判红）：",
            *(f"  （{origin}）{violation.path}:{violation.line}: {violation.message}" for origin, violation in listed),
            f"  {listed[0][1].fix}",
        ]
    return [
        f"\n{rule} 现在 {len(found)} 处，基线只允许 {allowed} 处。下面是基线里没有的：",
        *(f"（{origin}）{violation.render()}" for origin, violation in listed),
        f"其余 {len(found) - len(listed)} 处与基线一字不差，是存量，不用动。",
    ]


def _where_to_fix(checks, relative):
    for check in checks:
        for name, value in vars(check).items():
            values = [part for row in value for part in row] if name == "KEY_TABLES" else [value]
            if name.isupper() and relative in [item.rstrip("/") for item in values if isinstance(item, str)]:
                return f"它改名或搬走后，请改 {check.__name__.replace('.', '/')}.py 里的 {name}（在 scripts/ci/ 下）"
    return "它改名或搬走后，请改 scripts/ci/structure_checks/ 下用到它的规则"

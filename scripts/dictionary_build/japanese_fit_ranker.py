"""Fit the conversion cost from candidate paths for a training/development split.

Input is grouped UTF-8 TSV. A path starts with !surface, then ten integer
features (word cost, connection cost, number of tokens, one-mora tokens,
relative spelling cost, negative character association, counts of kanji,
katakana and ASCII, negative UD bonus), then comma-separated Mozc group IDs.
Each query ends with the ordinary eval_japanese_candidates TSV result.
The optimizer uses only queries with two or more alternatives including gold.
"""
import argparse
from pathlib import Path

import numpy as np
from scipy import sparse
from scipy.optimize import minimize


def pos_inventory(id_file):
    tags = []
    for line in id_file.read_text(encoding="utf-8").splitlines():
        id_text, raw = line.split(" ", 1)
        if int(id_text) != len(tags):
            raise ValueError("Unexpected POS ID sequence")
        p = raw.split(",")
        tags.append((p[0], p[1], p[2] if p[1] == "固有名詞" else "*", p[5]))
    index = {tag: i for i, tag in enumerate(sorted(set(tags)))}
    return [index[t] for t in tags], len(index)


def examples(file, num_pos):
    rows, columns, values = [], [], []
    starts, target = [], []
    paths = {}
    index = 0
    with file.open(encoding="utf-8") as source:
        for line in source:
            fields = line.rstrip("\n").split("\t")
            if fields[0].startswith("!") and len(fields) == 12:
                paths.setdefault(fields[0][1:], fields[1:])
                continue
            if len(fields) < 6:
                raise ValueError("Incomplete group")
            if fields[0] != "completion" and fields[2] in paths and len(paths) > 1:
                starts.append(index)
                target.append(index + list(paths).index(fields[2]))
                for path in paths.values():
                    features = np.array([*map(int, path[:10]), int(path[2] == "1")], dtype=float)
                    features[[0, 1, 4, 5, 9]] /= 1000
                    tags = list(map(int, path[10].strip(",").split(",")))
                    edges = zip([num_pos, *tags], [*tags, num_pos])
                    keys = [*range(11), *(11 + t for t in tags),
                            *(11 + num_pos + a * (num_pos + 1) + b for a, b in edges)]
                    rows.extend([index] * len(keys))
                    columns.extend(keys)
                    values.extend([*features, *([1] * (len(keys) - len(features)))])
                    index += 1
            paths.clear()
    matrix = sparse.csr_matrix((values, (rows, columns)), shape=(index, 11 + num_pos + (num_pos + 1)**2))
    groups = np.repeat(np.arange(len(starts)), np.diff([*starts, index]))
    return matrix, np.array(starts), np.array(target), groups


def estimate(training, development):
    x, starts, gold, groups = training
    dev, offsets, answers, _ = development
    prior = np.zeros(x.shape[1])
    prior[:11] = [1, 1, 0, 0, 0, 0, 0, 0, 0, 1, -1.1]
    scale = 1 / np.sqrt(np.maximum(1, np.sqrt(np.asarray(x.multiply(x).sum(axis=0)).ravel())))

    def hits(weights):
        cost = dev @ weights
        return np.sum(cost[answers] <= np.minimum.reduceat(cost, offsets) + 1e-7)

    best, best_hits = prior, hits(prior)
    for penalty_pos in (20, 80):
        penalty = np.full(len(prior), penalty_pos, dtype=float)
        penalty[:11] = 20

        def objective(params):
            delta = params * scale
            cost = x @ (prior + delta)
            logits = -cost + np.minimum.reduceat(cost, starts)[groups]
            prob = np.exp(logits)
            z = np.add.reduceat(prob, starts)
            prob /= z[groups]
            prob[gold] -= 1
            loss = np.sum(np.log(z) - logits[gold]) + 0.5 * np.dot(penalty, delta * delta)
            return loss, (-x.T @ prob + penalty * delta) * scale

        fit = minimize(objective, np.zeros_like(prior), method="L-BFGS-B", jac=True,
                       options={"maxiter": 130, "ftol": 1e-9})
        for blend in (0.35, 0.65, 1):
            candidate = prior + blend * scale * fit.x
            score = hits(candidate)
            if score > best_hits:
                best, best_hits = candidate, score
    return best / best[0]


def export(directory, inventory, n, weights):
    group_lines = [", ".join(map(str, inventory[i:i + 24])) for i in range(0, len(inventory), 24)]
    pos = ["// Mozc POS groups. See japanese_fit_ranker.py.", "constexpr unsigned char kRankPos[] = {",
           *["    " + line + "," for line in group_lines], "};"]
    (directory / "japanese_ranking_pos.inc").write_bytes(("\n".join(pos) + "\n").encode())
    features = ["kTransitionScale", "kWordOffset", "kSingleMoraOffset", "kSpellingScale", "kPairScale",
                "kKanjiOffset", "kKatakanaOffset", "kAsciiOffset", "kObservedWordScale", "kWholeWordOffset"]
    scales = [1024, 1000, 1000, 1024, 1024, 1000, 1000, 1000, 1024, 1000]
    array = lambda row: ", ".join(str(round(1000 * w)) for w in row)
    lines = ["// Learned from UD Japanese-GSD training paths. See THIRD_PARTY_NOTICES.txt.",
             f"constexpr size_t kBoundaryGroup = {n};"]
    for name, unit, weight in zip(features, scales, weights[1:11]):
        lines.append(f"constexpr int {name} = {round(unit * weight)};")
    lines.extend(["constexpr short kPosOffset[] = {" + array(weights[11:11+n]) + "};",
                  f"constexpr short kPosTransition[{n+1}][{n+1}] = {{"])
    for row in weights[11+n:].reshape(n+1, n+1):
        lines.append("    {" + array(row) + "},")
    lines.append("};")
    (directory / "japanese_rank_coefficients.inc").write_bytes(("\n".join(lines) + "\n").encode())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("training_paths", "development_paths", "pos_ids", "output_dir"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    inventory, count = pos_inventory(args.pos_ids)
    weights = estimate(examples(args.training_paths, count), examples(args.development_paths, count))
    export(args.output_dir, inventory, count, weights)

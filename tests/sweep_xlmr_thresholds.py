"""Compare the attainable detection counts at identical false-positive counts."""

import argparse
import csv
import math
from pathlib import Path
import sys


MODELS = ("almanach", "detectrl_x")


def paired_rows(path, detectrl_path):
    with path.open(encoding="utf-8-sig", newline="") as source:
        reader = csv.DictReader(source, delimiter="\t")
        if detectrl_path is None:
            yield from reader
            return
        with detectrl_path.open(encoding="utf-8-sig", newline="") as detectrl:
            other = csv.DictReader(detectrl, delimiter="\t")
            for left, right in zip(reader, other, strict=True):
                if any(left[key] != right[key] for key in ("file", "expected", "words", "reason")):
                    raise ValueError(f"The evaluations do not match on {left['file']!r}")
                yield {
                    "file": left["file"], "expected": left["expected"], "abstention_reason": left["reason"],
                    "almanach_score": left["score"], "detectrl_x_score": right["score"],
                }


def read_scores(path, detectrl_path, *, include_files=None):
    scores = {model: [] for model in MODELS}
    files = set()
    for row in paired_rows(path, detectrl_path):
        name = row["file"]
        label = row["expected"]
        if not name or name in files or label not in {"human", "chatgpt"}:
            raise ValueError(f"Invalid or duplicate label for {name!r}")
        files.add(name)
        values = [row[f"{model}_score"] for model in MODELS]
        if not any(values) and row["abstention_reason"]:
            continue
        if not all(values) or row["abstention_reason"]:
            raise ValueError(f"Inconsistent abstention for {name!r}")
        if include_files is not None and name not in include_files:
            continue
        for model, value in zip(MODELS, values, strict=True):
            score = float(value)
            if not math.isfinite(score) or not 0 <= score <= 1:
                raise ValueError(f"Invalid score for {model} on {name!r}")
            scores[model].append((score, label == "chatgpt"))
    generated = sum(positive for _, positive in scores[MODELS[0]])
    human = len(scores[MODELS[0]]) - generated
    if not human or not generated:
        raise ValueError("Both human and generated texts must have paired scores")
    return scores, human, generated


def threshold_in_interval(lower, upper):
    # Classification uses score >= threshold. Each result is constant on (lower, upper].
    midpoint = lower + (upper - lower) / 2
    if lower < midpoint < 1:
        return midpoint
    if lower < upper and 0 < upper < 1:
        return upper
    return None


def best_by_false_positives(scores):
    groups = {}
    for score, positive in scores:
        counts = groups.setdefault(score, [0, 0])
        counts[positive] += 1
    levels = sorted(groups.keys() | {0.0}, reverse=True)
    best = {}
    false_positives = detected = 0
    upper = 1.0
    for lower in levels:
        cutoff = threshold_in_interval(lower, upper)
        if cutoff is not None and (false_positives not in best or detected > best[false_positives][0]):
            best[false_positives] = (detected, cutoff)
        false_alerts, true_alerts = groups.get(lower, (0, 0))
        false_positives += false_alerts
        detected += true_alerts
        upper = lower
    return best


def compare(path, detectrl_path, output):
    scores, human, generated = read_scores(path, detectrl_path)
    almanach, detectrl = (best_by_false_positives(scores[model]) for model in MODELS)
    writer = csv.writer(output, delimiter="\t", lineterminator="\n")
    writer.writerow([
        "false_positives", "human_scored", "false_positive_rate", "generated_scored",
        "almanach_threshold", "almanach_detected", "almanach_recall",
        "detectrl_x_threshold", "detectrl_x_detected", "detectrl_x_recall",
    ])
    for false_positives in sorted(almanach.keys() & detectrl.keys()):
        a, a_threshold = almanach[false_positives]
        b, b_threshold = detectrl[false_positives]
        writer.writerow([
            false_positives, human, false_positives / human, generated,
            a_threshold, a, a / generated, b_threshold, b, b / generated,
        ])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scores", type=Path, help="Paired comparison TSV or ALMAnaCH evaluation TSV")
    parser.add_argument("detectrl_scores", type=Path, nargs="?", help="DetectRL-X evaluation TSV")
    args = parser.parse_args()
    compare(args.scores, args.detectrl_scores, sys.stdout)

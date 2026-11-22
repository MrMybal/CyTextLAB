"""Apply preselected hOUPSh thresholds to paired scores from another corpus."""

import argparse
import csv
from pathlib import Path
import sys

from sweep_xlmr_thresholds import MODELS, paired_rows, read_scores


def complete_pair_files(pairs_path, almanach_path, detectrl_path):
    rows = {row["file"]: row for row in paired_rows(almanach_path, detectrl_path)}
    assigned = set()
    included = set()
    with pairs_path.open(encoding="utf-8-sig", newline="") as source:
        for pair in csv.DictReader(source, delimiter="\t"):
            human, generated = pair["human_file"], pair["generated_file"]
            if (human == generated or human in assigned or generated in assigned or
                    human not in rows or generated not in rows or
                    rows[human]["expected"] != "human" or rows[generated]["expected"] != "chatgpt"):
                raise ValueError(f"Invalid topic pair {pair['pair_id']!r}")
            assigned.update((human, generated))
            if all(rows[file][f"{model}_score"] for file in (human, generated) for model in MODELS):
                included.update((human, generated))
    if assigned != rows.keys():
        raise ValueError("Topic pairs do not cover the evaluated corpus")
    print(f"Complete topic pairs: {len(included) // 2} of {len(assigned) // 2}", file=sys.stderr)
    return included


def results_at_threshold(scores, row, model, human, generated):
    encoded = row[f"{model}_threshold"]
    cutoff = float(encoded)
    if not 0 < cutoff < 1:
        raise ValueError(f"Invalid threshold for {model} at operating point {row['false_positives']}")
    false_positives = sum(score >= cutoff and not positive for score, positive in scores[model])
    detected = sum(score >= cutoff and positive for score, positive in scores[model])
    return [encoded, false_positives, false_positives / human, detected, detected / generated]


def evaluate(thresholds_path, almanach_path, detectrl_path, output, pairs_path=None, points=None):
    eligible = None
    if pairs_path is not None:
        eligible = complete_pair_files(pairs_path, almanach_path, detectrl_path)
    scores, human, generated = read_scores(almanach_path, detectrl_path, include_files=eligible)
    thresholds = {}
    with thresholds_path.open(encoding="utf-8-sig", newline="") as source:
        for row in csv.DictReader(source, delimiter="\t"):
            point = int(row["false_positives"])
            if point in thresholds:
                raise ValueError(f"Duplicate hOUPSh operating point {point}")
            thresholds[point] = row
    if not thresholds:
        raise ValueError("No fixed operating points")

    writer = csv.writer(output, delimiter="\t", lineterminator="\n")
    columns = ("houpsh_false_positives", "houpsh_false_positive_rate", "human_scored", "generated_scored")
    measures = ("threshold", "false_positives", "false_positive_rate", "detected", "recall")
    if points is not None:
        if any(point not in thresholds for point in points):
            raise ValueError("Requested hOUPSh operating point is absent from the threshold file")
        writer.writerow(("model", *columns, *measures))
        for model, point in zip(MODELS, points, strict=True):
            row = thresholds[point]
            writer.writerow((model, point, row["false_positive_rate"], human, generated,
                             *results_at_threshold(scores, row, model, human, generated)))
        return

    writer.writerow((*columns, *(f"{model}_{field}" for model in MODELS for field in measures)))
    for point, row in thresholds.items():
        result = [point, row["false_positive_rate"], human, generated]
        for model in MODELS:
            result.extend(results_at_threshold(scores, row, model, human, generated))
        writer.writerow(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("houpsh_thresholds", "almanach_scores", "detectrl_scores"):
        parser.add_argument(argument, type=Path)
    parser.add_argument("--pairs", type=Path, help="Restrict the evaluation to fully scored topic pairs")
    parser.add_argument("--points", type=int, nargs=2, metavar=("ALMANACH_FP", "DETECTRL_X_FP"),
                        help="Use one frozen hOUPSh false-positive count per model")
    args = parser.parse_args()
    evaluate(args.houpsh_thresholds, args.almanach_scores, args.detectrl_scores, sys.stdout, args.pairs, args.points)

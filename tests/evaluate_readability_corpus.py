"""Evaluate published French simplifications with the native readability DLL."""

import argparse
from collections import Counter
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import statistics
import subprocess
import tarfile


ARCHIVE_HASHES = {
    "cochrane": "30d40063f45215fc8f87aadfd7d084124274eab47ab0edc84621b3474d185253",
    "alector": "e285c19922676a4ac748456bbc85ef55c9891c188ddd0a6fd7d393a0770f7e12",
}
TOOL_IDS = {"kandel_moles": "readability.fr", "gunning_conquet": "readability.fr.gunning_conquet",
            "lix": "readability.fr.lix"}
COMMON_METRICS = ("score", "words", "sentences")
METHOD_METRICS = {
    "kandel_moles": ("estimated_syllables", "words_per_sentence", "syllables_per_word"),
    "gunning_conquet": ("words_over_three_syllables", "words_per_sentence", "percent_words_over_three_syllables"),
    "lix": ("words_over_six_letters", "words_per_sentence", "percent_words_over_six_letters"),
}


def cochrane_pairs(archive):
    documents = {}
    with tarfile.open(archive, "r|gz") as source:
        for member in source:
            if not member.isfile():
                continue
            match = re.fullmatch(r"PARALLELE/([0-9]+)-(EX|GP)\.txt", member.name)
            if not match:
                raise ValueError(f"Unexpected archive member {member.name!r}")
            identifier, version = match.groups()
            entry = documents.setdefault(identifier, {})
            if version in entry:
                raise ValueError(f"Duplicate archive member {member.name!r}")
            with source.extractfile(member) as content:
                entry[version] = content.read()
    counts = Counter(next(iter(entry)) for entry in documents.values() if len(entry) == 1)
    complete = [(identifier, entry["EX"], entry["GP"])
                for identifier, entry in sorted(documents.items(), key=lambda item: int(item[0])) if len(entry) == 2]
    return complete, {"original_only": counts["EX"], "simplified_only": counts["GP"]}


def alector_pairs(archive):
    import pyarrow.parquet as pq

    table = pq.read_table(archive, columns=["sentence", "simplification"], filters=[("dataset", "=", "alector")])
    return [(str(index), item["sentence"].encode("utf-8"), item["simplification"].encode("utf-8"))
            for index, item in enumerate(table.to_pylist(), 1)], {}


def write_manifest(pairs, output):
    directory = output / "texts"
    directory.mkdir(parents=True, exist_ok=True)
    path = output / "pairs.tsv"
    with path.open("w", encoding="utf-8", newline="") as file:
        writer = csv.writer(file, delimiter="\t", lineterminator="\n")
        writer.writerow(("pair_id", "original", "simplified"))
        for identifier, original, simplified in pairs:
            names = f"texts/{identifier}-original.txt", f"texts/{identifier}-simplified.txt"
            for name, text in zip(names, (original, simplified), strict=True):
                (output / name).write_bytes(text)
            writer.writerow((identifier, *names))
    return path


def validate_result(result, method):
    if result["method"] != method:
        raise ValueError("Unexpected scoring method")
    if result["score"] is None:
        if result["reason"] != "no_words":
            raise ValueError(f"Unexpected abstention: {result['reason']}")
        return
    words, sentences = result["words"], result["sentences"]
    if method == "kandel_moles":
        expected = 207 - 1.015 * words / sentences - 73.6 * result["estimated_syllables"] / words
    elif method == "gunning_conquet":
        expected = 0.4 * (words / sentences + 100 * result["words_over_three_syllables"] / words)
    else:
        expected = words / sentences + 100 * result["words_over_six_letters"] / words
    if not math.isclose(expected, result["score"], rel_tol=1e-9, abs_tol=1e-8):
        raise ValueError("Native score differs from the original formula")


def summarize(scores, output, ids, method):
    metrics = COMMON_METRICS + METHOD_METRICS[method]
    outcomes = Counter()
    gains, originals, simplified = [], [], []
    with scores.open(encoding="utf-8", newline="") as source, output.open("w", encoding="utf-8", newline="") as target:
        reader = csv.DictReader(source, delimiter="\t")
        writer = csv.writer(target, delimiter="\t", lineterminator="\n")
        writer.writerow(("pair_id", *(f"{side}_{field}" for side in ("original", "simplified") for field in metrics),
                         "gain", "outcome"))
        for identifier, row in zip(ids, reader, strict=True):
            if identifier != row["pair_id"]:
                raise ValueError(f"Mismatched native result for pair {identifier}")
            original, simple = (json.loads(row[f"{side}_json"]) for side in ("original", "simplified"))
            validate_result(original, method)
            validate_result(simple, method)
            gain, outcome = None, "unscored"
            if original["score"] is not None and simple["score"] is not None:
                gain = simple["score"] - original["score"]
                outcome = "higher" if gain > 0 else "lower" if gain < 0 else "equal"
                gains.append(gain)
                originals.append(original)
                simplified.append(simple)
            outcomes[outcome] += 1
            writer.writerow((identifier, *(item[field] for item in (original, simple) for field in metrics), gain, outcome))
    if not gains:
        raise ValueError("No complete scored pair")
    return {
        "pairs": sum(outcomes.values()),
        **{outcome: outcomes[outcome] for outcome in ("higher", "lower", "equal", "unscored")},
        "mean_original_score": statistics.fmean(item["score"] for item in originals),
        "mean_simplified_score": statistics.fmean(item["score"] for item in simplified),
        "mean_gain": statistics.fmean(gains),
        "median_gain": statistics.median(gains),
        **{f"mean_{side}_{field}": statistics.fmean(item[field] for item in results)
           for field in metrics[-2:]
           for side, results in (("original", originals), ("simplified", simplified))},
    }


def evaluate(corpus, archive, evaluator, plugin_dir, output, method="kandel_moles"):
    with archive.open("rb") as source:
        archive_hash = hashlib.file_digest(source, "sha256").hexdigest()
    if archive_hash != ARCHIVE_HASHES[corpus]:
        raise ValueError(f"Unexpected {corpus} archive SHA-256: {archive_hash}")
    pairs, incomplete = (cochrane_pairs if corpus == "cochrane" else alector_pairs)(archive)
    manifest = write_manifest(pairs, output)
    print(f"Scoring {len(pairs)} {corpus} pairs", flush=True)
    scores = output / "plugin-scores.tsv"
    with scores.open("wb") as results:
        subprocess.run([evaluator, plugin_dir, manifest, TOOL_IDS[method]], stdout=results, check=True)
    summary = summarize(scores, output / "pair-scores.tsv", (pair[0] for pair in pairs), method)
    report = json.dumps({"corpus": corpus, "method": method, "archive_sha256": archive_hash,
                         **incomplete, **summary}, indent=2) + "\n"
    (output / "summary.json").write_text(report, encoding="utf-8")
    print(report, end="")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("corpus", choices=ARCHIVE_HASHES)
    for argument in ("archive", "evaluator", "plugin_dir", "output"):
        parser.add_argument(argument, type=Path)
    parser.add_argument("--method", choices=TOOL_IDS, default="kandel_moles")
    args = parser.parse_args()
    evaluate(args.corpus, args.archive, args.evaluator, args.plugin_dir, args.output, args.method)

"""Prepare FAQ-Gouv and ChatGPT-Native answers for the CyTextLab evaluator."""

import argparse
import hashlib
import json
from pathlib import Path
import tarfile
import urllib.request


REVISION = "34acd9cc5eb1f9855d3485c7783f28a235dd87bd"
URL = f"https://huggingface.co/datasets/almanach/hc3_french_ood/resolve/{REVISION}/data.tar.gz?download=true"
SHA256 = "a4b8466e47ec954983bb3e0971f988436e062fd32a6b211a4d4726842480d6e0"
FAQ = "data/faq_fr_gouv.jsonl"
NATIVE = "data/hc3_fr_chatgpt/test_qa_examples_chatgpt.jsonl"


def verify_archive(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    if digest.hexdigest() != SHA256:
        raise ValueError("Unexpected HC3 French OOD archive SHA-256")


def prepare(directory, archive):
    directory.mkdir(parents=True, exist_ok=True)
    if archive is None:
        archive = directory / "data.tar.gz"
        if not archive.exists():
            partial = archive.with_suffix(".gz.part")
            with urllib.request.urlopen(URL, timeout=45) as source, partial.open("wb") as target:
                for chunk in iter(lambda: source.read(1024 * 1024), b""):
                    target.write(chunk)
            verify_archive(partial)
            partial.replace(archive)
    verify_archive(archive)

    seen = set()
    entries = []
    counts = {"human": 0, "chatgpt": 0}
    with tarfile.open(archive, "r|gz") as dataset:
        for member in dataset:
            if member.name not in (FAQ, NATIVE):
                continue
            label, stem = ("human", "faq-gouv") if member.name == FAQ else ("chatgpt", "chatgpt-native")
            with dataset.extractfile(member) as source:
                for record, line in enumerate(source, 1):
                    row = json.loads(line)
                    # The other `answer` field in the native subset comes from the translated HC3 data.
                    answers = [row["answer"]] if member.name == FAQ else row.get("chatgpt_answer", [])
                    for number, answer in enumerate(answers, 1):
                        if answer in seen:
                            continue
                        seen.add(answer)
                        filename = f"{stem}-{record:04d}-{number}.txt"
                        (directory / filename).write_bytes(answer.encode("utf-8"))
                        entries.append(f"{label}\t{filename}\n")
                        counts[label] += 1
    if counts != {"human": 203, "chatgpt": 113}:
        raise ValueError(f"Unexpected French evaluation cohort {counts}")
    (directory / "manifest.tsv").write_bytes("".join(entries).encode("ascii"))
    print(f"Prepared {counts['human']} human and {counts['chatgpt']} generated answers in {directory}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--archive", type=Path)
    arguments = parser.parse_args()
    prepare(arguments.directory, arguments.archive)

"""Prepare the original hOUPSh French corpus for the native CyTextLab evaluator."""

import argparse
import csv
import hashlib
import io
from pathlib import Path
import urllib.request
import zipfile


URL = "https://zenodo.org/api/records/10853531/files/hOUPSh-V1.zip/content"
SHA256 = "ec5df3cc8694cf71d7c89db936d277a0eaa576a13ca2bf6bc6e56c213af46b06"


def prepare(directory: Path, archive: Path | None) -> None:
    if archive is None:
        with urllib.request.urlopen(URL, timeout=30) as response:
            payload = response.read()
    else:
        payload = archive.read_bytes()
    if hashlib.sha256(payload).hexdigest() != SHA256:
        raise ValueError("Unexpected hOUPSh archive SHA-256")

    directory.mkdir(parents=True, exist_ok=True)
    entries = []
    filenames = set()
    with zipfile.ZipFile(io.BytesIO(payload)) as dataset:
        source = dataset.read("hOUPSh-v1.csv").decode("utf-8-sig")
    for record_number, row in enumerate(csv.DictReader(io.StringIO(source, newline="")), start=1):
        if not row["ID"]:
            continue
        label = row["Label"]
        if label not in {"human", "chatgpt"}:
            raise ValueError(f"Unexpected corpus label {label!r}")
        stem = f'{int(row["ID"])}-{int(row["SUB_ID"])}'
        filename = f"{stem}.txt"
        if filename in filenames:
            filename = f"{stem}-row-{record_number}.txt"
        filenames.add(filename)
        (directory / filename).write_bytes(row["Answer"].encode("utf-8"))
        entries.append(f"{label}\t{filename}\n")
    (directory / "manifest.tsv").write_bytes("".join(entries).encode("ascii"))
    print(f"Prepared {len(entries)} labelled answers in {directory}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--archive", type=Path)
    arguments = parser.parse_args()
    prepare(arguments.directory, arguments.archive)

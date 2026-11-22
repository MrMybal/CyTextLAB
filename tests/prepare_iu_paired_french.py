"""Prepare the French Wikipedia/GPT-3.5 title pairs published by Schaaff et al."""

import argparse
import csv
import hashlib
import io
from pathlib import Path
import pickle
import struct
import urllib.request


REVISION = "32805de1dbcec98b6bd965029be5481acf2a31e9"
BASE_URL = f"https://raw.githubusercontent.com/iu-ai-research/human-AI-generatedTextCorpus/{REVISION}"
ASSETS = {
    "wiki_human_generated.pkl": "e6e550a5ecdbef2cddcf076a46e81bf2023d44bfeb3d0e7c4746eb12f876ed44",
    "wiki_chatgpt_generated.pkl": "588376952cc3d1b62c8dc44b6d5e44a5647ba8b6078ed027e523f4bc95e4b962",
}
SYMBOLS = {
    "builtins.slice", "datetime.date", "numpy.dtype", "numpy.ndarray",
    "numpy.core.multiarray._reconstruct", "numpy.core.numeric._frombuffer",
    "pandas._libs.arrays.__pyx_unpickle_NDArrayBacked", "pandas._libs.internals._unpickle_block",
    "pandas.core.arrays.datetimes.DatetimeArray", "pandas.core.frame.DataFrame",
    "pandas.core.indexes.base.Index", "pandas.core.indexes.base._new_Index",
    "pandas.core.internals.managers.BlockManager",
}


class RecordedObject:
    def __new__(cls, *args):
        instance = object.__new__(cls)
        instance.args = args
        instance.state = None
        return instance

    def __setstate__(self, state):
        self.state = state


class DataReader(pickle.Unpickler):
    # Preserve only the structure needed to read the pinned object arrays. No upstream constructors run.
    def find_class(self, module, name):
        symbol = f"{module}.{name}"
        if symbol not in SYMBOLS:
            raise pickle.UnpicklingError(f"Unexpected corpus symbol {symbol}")
        return type(name, (RecordedObject,), {"symbol": symbol})


def read_asset(source_dir, name):
    path = source_dir / name
    if not path.exists():
        with urllib.request.urlopen(f"{BASE_URL}/{name}", timeout=30) as response:
            data = response.read()
    else:
        data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != ASSETS[name]:
        raise ValueError(f"Unexpected SHA-256 for {name}")
    if not path.exists():
        path.write_bytes(data)

    frame = DataReader(io.BytesIO(data)).load()
    blocks, axes = frame.state["_mgr"].args
    labels = axes[0].args[1]["data"].state[-1]
    values, placement, _ = blocks[0].args
    _, (column_count, row_count), dtype, fortran_order, items = values.state
    if dtype.args[0] != "O8" or fortran_order or len(items) != column_count * row_count:
        raise ValueError(f"Unexpected object array in {name}")
    if placement.symbol == "builtins.slice":
        indices = list(range(*placement.args))
    else:
        if placement.symbol != "numpy.core.numeric._frombuffer" or placement.args[1].args[0] != "i8":
            raise ValueError(f"Unexpected column placement in {name}")
        indices = [index for (index,) in struct.iter_unpack("<q", placement.args[0])]
    if len(indices) != column_count:
        raise ValueError(f"Unexpected column count in {name}")
    columns = {labels[col]: items[i * row_count:(i + 1) * row_count] for i, col in enumerate(indices)}
    fields = ("title_en", "title_language", "category", "text", "source", "language")
    for row in zip(*(columns[field] for field in fields), strict=True):
        yield dict(zip(fields, row, strict=True))


def french_topics(rows, generated=False):
    topics = {}
    for row in rows:
        if row["language"] != "fr" or generated and row["source"] != "generated_base":
            continue
        topic = (row["title_en"], row["title_language"], row["category"])
        if topic in topics or not isinstance(row["text"], str) or not row["text"].strip():
            raise ValueError(f"Ambiguous or empty French topic {topic}")
        topics[topic] = row["text"]
    return topics


def prepare(directory, source_dir):
    source_dir = source_dir or directory / "upstream"
    source_dir.mkdir(parents=True, exist_ok=True)
    directory.mkdir(parents=True, exist_ok=True)
    humans = french_topics(read_asset(source_dir, "wiki_human_generated.pkl"))
    generated = french_topics(read_asset(source_dir, "wiki_chatgpt_generated.pkl"), generated=True)
    if len(humans) != 100 or humans.keys() != generated.keys():
        raise ValueError("Expected 100 French topics matched exactly by title and category")
    if len(set(humans.values()) | set(generated.values())) != 200:
        raise ValueError("Found duplicate texts among the 100 topic pairs")

    with (directory / "manifest.tsv").open("w", encoding="utf-8", newline="\n") as manifest, \
            (directory / "pairs.tsv").open("w", encoding="utf-8", newline="") as pairs:
        writer = csv.writer(pairs, delimiter="\t", lineterminator="\n")
        writer.writerow(("pair_id", "title", "category", "human_file", "generated_file"))
        for index, topic in enumerate(sorted(humans), 1):
            human_file, generated_file = f"{index:03d}-human.txt", f"{index:03d}-gpt.txt"
            (directory / human_file).write_bytes(humans[topic].encode("utf-8"))
            (directory / generated_file).write_bytes(generated[topic].encode("utf-8"))
            manifest.write(f"human\t{human_file}\nchatgpt\t{generated_file}\n")
            writer.writerow((index, topic[1], topic[2], human_file, generated_file))
    print(f"Prepared 100 French topic pairs in {directory}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--source-dir", type=Path)
    args = parser.parse_args()
    prepare(args.directory, args.source_dir)

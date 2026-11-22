"""Sample official French replies and generate a second answer to each question locally."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
from html import unescape
import json
from pathlib import Path
import random
import re
from urllib.request import Request, urlopen
import tarfile
import xml.etree.ElementTree as ET


DILA = "https://echanges.dila.gouv.fr/OPENDATA/Questions-Reponses/AN/2021/"
ASSEMBLEE = "https://questions.assemblee-nationale.fr/q15/15-{}QE.htm"
ISSUES = range(2, 51, 4)
PAIR_COUNT = 100
SEED = 20210112
GGUF_SHA256 = "8334b850b7bd46238c16b0c550df2138f0889bf433809008cc17a8b05761863e"
MODEL = "cytextlab-smollm3:q4-k-m"
SYSTEM = (
    "Rédigez une réponse administrative dans un français naturel et formel, "
    "en paragraphes suivis. Donnez directement le texte de la réponse. "
    "Évitez d’inventer des chiffres, des références juridiques ou des décisions officielles."
)


def cached_get(path, url):
    if not path.exists():
        for attempt in range(3):
            try:
                with urlopen(Request(url, headers={"User-Agent": "CyTextLab-research/1.0"}), timeout=30) as response:
                    body = response.read()
            except OSError:
                if attempt == 2:
                    raise
            else:
                path.write_bytes(body)
                break
    return path.read_bytes()


def clean_html(fragment):
    return " ".join(unescape(re.sub(r"<[^>]+>", " ", fragment)).split())


def question_from_page(data):
    page = data.decode("utf-8-sig")
    title = re.search(r"<title>Question n°\s*\d+\s*:\s*(.*?) - Assemblée nationale</title>", page)
    question = re.search(r'<p class="_pa-small">(.*?)</p>', page, flags=re.S)
    if title is None or question is None:
        raise ValueError("Could not find the question title and body in an Assemblée nationale page")
    return clean_html(title[1]), clean_html(question[1])


def collect(root):
    archives = root / "dila"
    pages = root / "questions"
    archives.mkdir(parents=True, exist_ok=True)
    pages.mkdir(exist_ok=True)
    candidates = {}
    archive_hashes = {}
    for issue in ISSUES:
        issue_id = f"2021{issue:04d}"
        name = f"ANQ{issue_id}.taz"
        archive = archives / name
        archive_hashes[name] = hashlib.sha256(cached_get(archive, DILA + name)).hexdigest()
        with tarfile.open(archive, "r:gz") as source:
            with source.extractfile(f"XML1JO_AN{issue_id}.xml") as xml:
                publication = ET.parse(xml).getroot()
        for entry in publication.findall("questionReponse"):
            number = int(entry.findtext("question/numero"))
            reply = " ".join(entry.find("reponse/texteReponse").itertext()).strip()
            if 180 <= len(reply.split()) <= 600:
                candidates[number] = {
                    "number": number, "human": reply, "issue": name,
                    "date": publication.findtext("date_publication"), "url": ASSEMBLEE.format(number),
                }

    def with_question(row):
        number = row["number"]
        page = cached_get(pages / f"{number}.html", row["url"])
        title, question = question_from_page(page)
        return dict(row, title=title, question=question, page_sha256=hashlib.sha256(page).hexdigest())

    ordered = sorted(candidates.values(), key=lambda row: row["number"])
    random.Random(SEED).shuffle(ordered)
    selected = []
    titles, replies = set(), set()
    with ThreadPoolExecutor(max_workers=4) as pool:
        for start in range(0, len(ordered), 16):
            for row in pool.map(with_question, ordered[start:start + 16]):
                title = row["title"].casefold()
                reply = " ".join(row["human"].split()).casefold()
                if title in titles or reply in replies or not 20 <= len(row["question"].split()) <= 550:
                    continue
                titles.add(title)
                replies.add(reply)
                selected.append(row)
                if len(selected) == PAIR_COUNT:
                    (root / "inputs.json").write_text(json.dumps({
                        "selection_seed": SEED, "source_archives_sha256": archive_hashes, "pairs": selected,
                    }, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
                    print(f"Selected {len(selected)} pairs from {len(candidates)} eligible replies", flush=True)
                    return
    raise ValueError(f"Only {len(selected)} unique pairs could be selected")


def ollama_request(port, endpoint, data):
    request = Request(f"http://127.0.0.1:{port}/api/{endpoint}", json.dumps(data).encode("utf-8"),
                      headers={"Content-Type": "application/json"})
    with urlopen(request, timeout=180) as response:
        return json.load(response)


def generate(root, port):
    inputs = json.loads((root / "inputs.json").read_text(encoding="utf-8"))["pairs"]
    show = ollama_request(port, "show", {"model": MODEL})
    if GGUF_SHA256 not in show["modelfile"]:
        raise ValueError("Ollama is not serving the pinned SmolLM3 GGUF")
    generations = root / "generations"
    generations.mkdir(exist_ok=True)

    def generate_one(row):
        number = row["number"]
        length = round(len(row["human"].split()) / 50) * 50
        prompt = f"Répondez en environ {length} mots à cette question parlementaire.\n\n{row['title']}\n\n{row['question']}"
        request = {
            "model": MODEL, "think": False, "stream": False,
            "messages": [{"role": "system", "content": SYSTEM}, {"role": "user", "content": prompt}],
            "options": {"seed": SEED + number, "num_ctx": 4096, "num_predict": 1536,
                        "temperature": 0.6, "top_p": 0.95},
        }
        path = generations / f"{number}.json"
        if path.exists():
            saved = json.loads(path.read_text(encoding="utf-8"))
            if saved["gguf_sha256"] != GGUF_SHA256 or saved["request"] != request:
                raise ValueError(f"Cached generation differs from the requested settings for question {number}")
            result = saved["response"]
        else:
            result = ollama_request(port, "chat", request)
        answer = result["message"]["content"].strip()
        if result["done_reason"] != "stop" or result["message"].get("thinking") or len(answer.split()) < 50:
            raise ValueError(f"No complete answer of at least 50 words for question {number}")
        if not path.exists():
            temporary = path.with_suffix(".tmp")
            temporary.write_text(json.dumps({"gguf_sha256": GGUF_SHA256, "request": request, "response": result},
                                            ensure_ascii=False) + "\n", encoding="utf-8")
            temporary.replace(path)
        return answer

    corpus = root / "corpus"
    corpus.mkdir(exist_ok=True)
    with ThreadPoolExecutor(max_workers=4) as pool, \
            (corpus / "manifest.tsv").open("w", encoding="utf-8", newline="") as manifest, \
            (corpus / "pairs.tsv").open("w", encoding="utf-8", newline="") as pairs:
        files = csv.writer(manifest, delimiter="\t", lineterminator="\n")
        topics = csv.writer(pairs, delimiter="\t", lineterminator="\n")
        topics.writerow(("pair_id", "title", "human_file", "generated_file", "date", "source"))
        for index, (row, answer) in enumerate(zip(inputs, pool.map(generate_one, inputs), strict=True), 1):
            number = row["number"]
            human_name, generated_name = f"{number}-human.txt", f"{number}-smollm3.txt"
            (corpus / human_name).write_text(row["human"] + "\n", encoding="utf-8")
            (corpus / generated_name).write_text(answer + "\n", encoding="utf-8")
            # The evaluator's existing positive label denotes any generated text.
            files.writerows((("human", human_name), ("chatgpt", generated_name)))
            topics.writerow((number, row["title"], human_name, generated_name, row["date"], row["url"]))
            if index % 10 == 0:
                print(f"Prepared {index}/{len(inputs)} pairs", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", choices=("collect", "generate"))
    parser.add_argument("root", type=Path)
    parser.add_argument("--ollama-port", type=int, default=11434)
    args = parser.parse_args()
    if args.stage == "collect":
        collect(args.root)
    else:
        generate(args.root, args.ollama_port)

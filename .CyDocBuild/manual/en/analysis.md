---
id: analysis
title: Analysis views
description: Read frequencies, structure, hidden characters, style, comparisons and tool results.
section: User guide
parent: overview
order: 1
revision: 4
previous: overview#getting-started
next: investigation#case
---

Choose a view based on your question. The graph also offers a text view of these paths.

```graph
{"id": "analysis-paths", "nodes": [{"id": "choose", "title": "Choose a question", "x": 0, "y": 190, "outputs": [{"id": "explore", "label": "Terms", "type": "exec"}, {"id": "hidden", "label": "Characters", "type": "exec"}, {"id": "style", "label": "Comparison", "type": "exec"}]}, {"id": "explore", "title": "Find a term", "x": 350, "y": 0, "inputs": [{"id": "in", "label": "In", "type": "exec"}], "link": "doc:analysis#explore"}, {"id": "hidden", "title": "Inspect a character", "x": 350, "y": 175, "inputs": [{"id": "in", "label": "In", "type": "exec"}], "link": "doc:analysis#hidden"}, {"id": "style", "title": "Compare two texts", "x": 350, "y": 350, "inputs": [{"id": "in", "label": "In", "type": "exec"}], "link": "doc:analysis#style"}], "links": [{"from": ["choose", "explore"], "to": ["explore", "in"]}, {"from": ["choose", "hidden"], "to": ["hidden", "in"]}, {"from": ["choose", "style"], "to": ["style", "in"]}]}
```

## Explore the text {#explore}

- **Frequencies** counts words and sequences of two to four words, with their rate per 1,000. Hide function words to keep the vocabulary that carries meaning, and select a row to highlight every occurrence.
- **Concordance** lists each occurrence of a word or phrase with the words around it, and the collocates that occur nearby.
- **Structure** shows blocks, sentences and topic segments. Sort sentences by length to find outliers.

## Statistics and figures {#statistics}

**Statistics** draws zoomable charts: wheel to zoom (Ctrl for the vertical axis), middle button to pan, double-click to reset.

- **Distributions** of word and sentence lengths, with n, mean, standard deviation, quartiles and skewness, as shares or cumulative, beside document B when one is loaded.
- **Zipf and Heaps**: frequency by rank on logarithmic axes and vocabulary growth, with the fitted exponents and R².
- **Along the text**: lexical diversity, word and sentence length, punctuation and function words over sliding windows. Points outside the band stand out from the rest of the text.
- **Dispersion**: where chosen words occur from start to end.
- **Corpus**: a map of style distances between the documents of the case file.

Each chart exports its data as CSV and its figure as SVG. The expert report includes the distributions, Zipf and Heaps figures.

## Look for what the eye does not see {#hidden}

**Hidden characters** has five tabs:

- **Characters**: control, bidirectional, invisible, unusual space, mixed-script and look-alike characters, with their code point and name.
- **Hidden messages**: text decoded from Unicode tag characters (ASCII smuggling), zero-width bit patterns, variation selectors and trailing whitespace.
- **Encoding**: byte order marks, mixed line endings, lost bytes, mojibake, mixed accent encodings and files read as Windows-1252.
- **Typography**: apostrophes, quotation marks, ellipses, dashes and spacing before punctuation. Several conventions in one text can reveal assembled sources.
- **Encoded data**: base64, hexadecimal, percent-encoded, binary and decimal runs that decode to readable data.

## Style and comparison {#style}

- **Stylometry** plots the style distance along the document. Peaks can mark a second author or a pasted passage.
- **Comparison** sets a document B beside the analyzed text: differences by line or word, shared passages, style distance and distinctive words.
- **Cryptanalysis** shows letter frequencies and the index of coincidence, ranks Caesar shifts, estimates Vigenère key lengths and recovers the key.

## Tools and detectors {#tools}

**Tools and plugins** runs the French readability indices. A higher Kandel–Moles score suggests easier reading; higher Gunning–Conquet and LIX scores suggest greater difficulty. **AI signals** runs the optional detectors once their models are installed. A score is a statistical indication, never proof.

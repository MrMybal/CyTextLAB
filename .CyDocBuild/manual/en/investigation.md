---
id: investigation
title: Investigations
description: Keep documents and annotations in a case file, attribute a text and export the expert report.
section: User guide
parent: overview
order: 2
revision: 1
previous: analysis#explore
next: troubleshooting
---

## The case file {#case}

**Case file** gathers the documents of an investigation. Each document keeps its path, its SHA-256 and a role: questioned text, candidate author, reference or other. When you reopen a case, CyTextLab reads every file again and marks it **Verified**, **Modified** or **Missing**. The case file stores paths and fingerprints, never copies of the files; pasted texts are stored in it.

Use **File → Save the case** (**Ctrl+Shift+S**) to write a `.cytextcase` file. Drop it on the window to reopen it.

## Annotate a finding {#annotate}

Select a passage in the document viewer, right-click it and choose **Annotate the selection**. Give a verdict (to check, relevant, false positive) and write your observation. Annotations appear in the viewer, in the case file and in the expert report.

## Attribute a text {#attribution}

In **Author attribution**, add writing samples of at least two candidate authors. Group several samples under the same author name in the case file. CyTextLab compares the analyzed text with each candidate on the most frequent words (Burrows's Delta): the lower the value, the closer the style. The ranking is relative: the true author may be absent. Several thousand words per author give steadier results.

## Export the expert report {#report}

**Ctrl+P** writes an HTML report: the examined document and its properties, the findings, the results of the views you ran, the case documents with their integrity, and your annotations. Open it in a browser and print it to PDF.

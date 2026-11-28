---
id: troubleshooting
title: Troubleshooting
description: Recover text from a PDF, reopen a case, or check whether a detector is available.
section: User guide
parent: overview
order: 2.5
revision: 1
previous: investigation#case
next: models#install
---

## The document yields no usable text {#empty-text}

In a PDF reader, try selecting and copying a sentence. If the document contains only images, use text recognition to create a PDF with a text layer, or paste the recognized text into CyTextLab. Check that the sentence appears in the document viewer and that **Overview** shows a word count above zero.

## A case document is missing or modified {#case-file}

Check the path shown in the case file. Restore the original file to that path and reopen the case. The **Verified** status confirms that the file fingerprint matches the saved fingerprint. [How case files work](doc:investigation#case).

## A detector is unavailable {#detector}

Open **Models → Manage detection models** and check the required revision. If it is missing, resume the download and confirm that the model is shown as installed before running detection again. [Install a detector](doc:models#install).

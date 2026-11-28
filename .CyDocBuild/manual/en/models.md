---
id: models
title: Model installation
description: Find and install shared detection models with CyModelHub.
section: User guide
parent: overview
order: 3
revision: 4
previous: troubleshooting
next:
---

## Install a detector {#install}

Detector management is available in the Windows distribution.

Install [CyModelHub](https://github.com/MrMybal/CyModelHub/releases/latest) and open **Models → Manage detection models**. CyTextLab shows whether the required ALMAnaCH or DetectRL-X revision is installed and displays its shared path. Choose **Download or resume** if a model is missing, or **Join installation** if another client is already downloading it. Each model uses about 1.12 GB for its weights and tokenizer. [ALMAnaCH model card](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy) · [DetectRL-X model card](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All)

CyTextLab opens shared files in place after CyModelHub has verified their sizes and SHA-256 hashes. The model panel requires XLM-R support. Previously installed models under `data/models/` remain available as a fallback. Both executables accept `--model-cache DIR` to select another local fallback folder.

## Choose download storage {#storage}

CyModelHub manages where it stores detector downloads. **Models → Installation storage** applies to the CyToolsCore download cache. If CyModelHub is installed in a custom location and its service cannot be found, set `CYMODELHUB_SERVICE` to the path to `CyModelHubService.exe` before starting CyTextLab.

Use **Pause download** to stop waiting for the transfer. CyModelHub continues the transfer for other waiting clients, or keeps the partial files for the next request.

## Interpret a detection result {#interpret}

Open **AI signals** after analyzing the document and run a detector, or **Run every detector**. A result includes the model revision, score, threshold and evaluated word count. The desktop tools abstain on texts below 50 words and divide long inputs into windows. Treat each score as a signal to review alongside the source and context. False positives and missed detections vary with the corpus and threshold.

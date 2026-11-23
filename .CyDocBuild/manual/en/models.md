---
id: models
title: Model installation
description: Install a detector, resume transfers and choose download storage.
section: User guide
parent: overview
order: 3
revision: 2
---

## Install a detector {#install}

Open **Models → Manage detection models**, choose **Download or resume** for ALMAnaCH or DetectRL-X, and wait for verification. Each model uses about 1.12 GB for its weights and tokenizer. The two models install independently. [ALMAnaCH model card](https://huggingface.co/almanach/xlmr-chatgptdetect-noisy) · [DetectRL-X model card](https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All)

Installed models live under `data/models/` in the application folder. For a temporary override, both executables accept `--model-cache DIR`. The model panel requires XLM-R support. Installation requires HTTPS download support.

## Choose download storage {#storage}

Open **Models → Installation storage**. Select **Local to CyTextLab** to use the application's `runtime/download-cache/`, or select **Shared folder** and choose a location. Save and restart the app. The shared setting controls the download cache. Installed weights stay in `data/models/`.

Use **Pause download** during transfer. **Download or resume** reuses compatible partial files in the same cache. The installer checks sizes and pinned SHA-256 values before publishing a model revision.

## Interpret a detection result {#interpret}

Open **AI signals** after analyzing the document and run a detector, or **Run every detector**. A result includes the model revision, score, threshold and evaluated word count. The desktop tools abstain on texts below 50 words and divide long inputs into windows. Treat each score as a signal to review alongside the source and context. False positives and missed detections vary with the corpus and threshold.

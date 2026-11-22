---
id: analysis
title: Analysis and reports
description: Read frequencies, document structure, Unicode findings and readability results.
section: User guide
parent: overview
order: 1
revision: 1
---

## Explore the results {#results}

- **Frequencies** shows counts and rates per 1,000 words.
- **Structure** shows blocks and their byte ranges in the extracted UTF-8 text. Markdown headings, lists, quotations and code blocks appear as separate block types.
- **Unicode** shows character findings with their code points and byte positions.
- **Tools** runs a registered tool. On a Windows package with the French readability plugin, choose Kandel–Moles, Gunning–Conquet or LIX. A higher Kandel–Moles score suggests easier reading. Higher Gunning–Conquet and LIX scores suggest greater difficulty.

## Save a report {#report}

The JSON report records the source SHA-256, analysis parameters, engine versions and results. Import a file before analyzing if you want the report to identify those original bytes. Editing the text creates a new source for the next analysis. Keep the original file if you need to reproduce the analysis later.

---
id: overview
title: CyTextLab manual
description: Start the desktop application and examine a document.
section: User guide
order: 0
revision: 4
previous:
next: analysis#explore
---

CyTextLab is a local workbench for examining texts: hidden characters, conversion traces, style shifts, shared passages, authorship and classical ciphers. Every finding points to its exact position in the document. The desktop application offers English and French labels under **View → Language**.

## Examine a document {#getting-started}

Before you start, have a short text or a document with selectable text ready.

```steps
{"items": [{"title": "Open a sample text", "body": "Launch `bin/CyTextLab.exe` on Windows. On Ubuntu, run `cytextlab` after installing the Debian package, or `bin/CyTextLab` from the extracted archive. Press **Ctrl+O**, drop a file on the window, or paste text with **Ctrl+Shift+V**. Supported formats include text, Markdown, PDF, Word (DOCX), OpenDocument (ODT), e-mail (EML) and HTML.", "result": "Analysis starts and **Overview** shows counts and alerts. Available metadata, such as encoding or mail relays, depends on the file.", "troubleshooting": "If no usable text appears, see [troubleshooting](doc:troubleshooting#empty-text)."}, {"title": "Find an occurrence", "body": "Open **Frequencies** and select a row. Click a character in the document viewer to read its code point and bytes. Press **Ctrl+F** to find another passage.", "result": "The occurrences for the selected row are highlighted in the document viewer."}]}
```

## Keep and share your work {#saving}

- **Ctrl+S** saves the JSON report, with every value and its byte offsets.
- **Ctrl+P** exports the expert report as an HTML page that you can print to PDF.
- The case file keeps the documents of an investigation and your annotations. See [investigations](doc:investigation).

Continue with [analysis views](doc:analysis), [investigations](doc:investigation), [model installation](doc:models) or [MCP clients](doc:mcp).

```diagram
{"type": "flow", "title": "From document to report", "description": "The report brings together reviewed results and case annotations.", "nodes": [{"id": "open", "label": "Open the text", "x": 0, "y": 0}, {"id": "review", "label": "Review findings", "x": 240, "y": 0}, {"id": "report", "label": "Export the report", "x": 480, "y": 0}], "edges": [{"to": "review", "from": "open"}, {"to": "report", "from": "review"}]}
```

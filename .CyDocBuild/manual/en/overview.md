---
id: overview
title: CyTextLab manual
description: Start the desktop application and examine a document.
section: User guide
order: 0
revision: 2
---

CyTextLab is a local workbench for examining texts: hidden characters, conversion traces, style shifts, shared passages, authorship and classical ciphers. Every finding points to its exact position in the document. The Windows application offers English and French labels under **View → Language**.

## Examine a document {#getting-started}

1. Run `bin/CyTextLab.exe` from the installed package.
2. Open a file with **Ctrl+O**, drop it on the window, or paste text with **Ctrl+Shift+V**. CyTextLab reads text, Markdown, PDF, Word (DOCX), OpenDocument (ODT), e-mail (EML) and HTML files.
3. The analysis runs at once. **Overview** shows the counts, the forensic alerts and the file's provenance: SHA-256, encoding, author, dates or mail relays when the file records them.
4. Choose a view in the left column. Select a row to highlight it in the **document viewer** on the right. Click a character there to inspect its code point and bytes, and press **Ctrl+F** to search.

## Keep and share your work {#saving}

- **Ctrl+S** saves the JSON report, with every value and its byte offsets.
- **Ctrl+P** exports the expert report as an HTML page that you can print to PDF.
- The case file keeps the documents of an investigation and your annotations. See [investigations](doc:investigation).

Continue with [analysis views](doc:analysis), [investigations](doc:investigation), [model installation](doc:models) or [MCP clients](doc:mcp).

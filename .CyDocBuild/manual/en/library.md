---
id: library
title: C++20 library
description: Embed the text engine and locate the public APIs.
section: Integrations
order: 4
revision: 1
previous: mcp#connect
next:
---

## Embed the engine {#embed}

Link `CyTextLab::CyTextLab` and include `<cytextlab/cytextlab.hpp>`. Create a `Document` from text or a file. The original bytes and their SHA-256 remain available. The native file reader accepts UTF-8, UTF-8 with a byte order mark and UTF-16 with a byte order mark.

```cpp
#include <cytextlab/cytextlab.hpp>

auto document = cytextlab::Document::from_text("The museum opens on Tuesday.", {"en"});
auto summary = cytextlab::statistics(document);
auto json = cytextlab::report_json(document);
```

## Find an API {#api}

| Task | Public API |
| --- | --- |
| Count and explore terms | `statistics`, `frequencies`, `ngrams`, `concordance`, `collocates` |
| Compare texts | `diff`, `shared_passages`, `style_profile`, `style_distance`, `burrows_delta` |
| Inspect or export | `inspect_unicode`, `sha256`, `report_json`, `frequencies_csv` |
| Manage standalone analysis tools | `ToolRegistry`, `ToolInfo`, Windows plug-in ABI |

A `Span` is a half-open byte range in the extracted UTF-8 text. Use the document API to recover the matching passage. The optional `CyTextLab::UI` target provides a CyUI workspace for an existing ImGui host.

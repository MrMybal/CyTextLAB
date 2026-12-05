---
id: mcp
title: Connect an MCP client
description: Discover tools, filter results, and run text analysis through a local MCP client.
section: Integrations
order: 3
revision: 3
previous:
next: library#embed
---

## Connect over stdio {#connect}

Configure your client to run the installed `bin/CyTextLabNativeMCP.exe` on Windows
or `bin/CyTextLabNativeMCP` on Linux with `--stdio`. Use the absolute executable path.

Use `cy_tools_search` with `view:"categories"` to browse the API, or with
`view:"documentation"` to find the AI guide and manual. Load a tool schema with
`cy_tools_describe` and invoke it with `cy_tools_call`. Code Mode is available
through `cy_tools_execute`. Use `--no-code-mode` or `--no-documentation` to disable either option.

## Submit and read an analysis {#jobs}

Call `text.analyze` via `cy_tools_call`.

```json
{"name":"text.analyze","arguments":{"text":"The museum opens on Tuesday.","locale":"en"}}
```

For long results, pass `grep` to `cy_tools_call`. Continue searching the retained
result with `cy_resources_grep` using its URI and the returned cursor.

The Windows CyToolsCore companion, `CyTextLabMCP.exe`, also remains available for
job-based integrations that use `op_cytextlab_analyze` and `cy_get_job`.

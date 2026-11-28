---
id: mcp
title: Connect an MCP client
description: Start the local MCP companion and read the output of an analysis job.
section: Integrations
order: 3
revision: 2
previous:
next: library#embed
---

## Connect over stdio {#connect}

The bundled MCP companion is available on Windows.

Configure the client to run the installed `bin/CyTextLabMCP.exe` with the `--stdio` argument. Use the absolute path on your machine. Discover the available tools with `tools/list`.

## Submit and read an analysis {#jobs}

Call `op_cytextlab_analyze` with a `parameters` object.

```json
{"parameters":{"text":"The museum opens on Tuesday.","locale":"en"}}
```

Read the returned `jobId` and query `cy_get_job` until the job reaches a terminal state. On `Completed`, read `outputs`. On failure, read the job error.

Use `op_cytextlab_compare` for style distance and shared passages. Use `op_cytextlab_list_tools` to discover the native tool IDs accepted by `op_cytextlab_run_tool`. The companion uses CyToolsCore to manage jobs and temporary sessions.

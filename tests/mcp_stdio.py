"""Exercise the CyTextLab gateway through the actual MCP stdio entry point."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


PRIVATE_TEXT = "CyTextLab-private-text-0410"
PRIVATE_LINK = "CyTextLab-private-document-0410"


def verify(process, code_mode, plugins):
    request_id = 0

    def send(message):
        process.stdin.write(json.dumps({"jsonrpc": "2.0", **message}) + "\n")
        process.stdin.flush()

    def request(method, params=None):
        nonlocal request_id
        request_id += 1
        send({"id": request_id, "method": method, "params": params or {}})
        response = json.loads(process.stdout.readline())
        assert response["id"] == request_id and "error" not in response, response
        return response["result"]

    def tool(tool_name, **arguments):
        response = request("tools/call", {"name": tool_name, "arguments": arguments})
        assert not response.get("isError"), response
        return response["structuredContent"]

    request("initialize", {"protocolVersion": "2025-11-25", "capabilities": {},
                           "clientInfo": {"name": "CyTextLab tests", "version": "1"}})
    send({"method": "notifications/initialized"})
    exposed = {entry["name"] for entry in request("tools/list")["tools"]}
    expected = {"cy_tools_search", "cy_tools_describe", "cy_tools_call",
                "cy_resources_read", "cy_resources_grep"}
    assert exposed == (expected | {"cy_tools_execute"} if code_mode else expected), exposed

    categories = tool("cy_tools_search", view="categories")
    assert categories["total_functions"] == 4, categories
    assert {row["name"]: row["functions"] for row in categories["categories"]} == {"text": 2, "native": 2}
    tools = tool("cy_tools_search", category="text", query="Unicode")["tools"]
    assert [entry["name"] for entry in tools] == ["text.analyze"], tools
    assert "inputSchema" not in tools[0]
    schema = tool("cy_tools_describe", name="text.analyze")
    assert '"required": ["text"]' in json.dumps(schema), schema

    entries = tool("cy_tools_search", view="documentation")["documentation"]
    docs = {entry["format"]: entry for entry in entries}
    assert docs["markdown"]["readable"] and not docs["cydoc"]["readable"], docs
    resource = tool("cy_resources_read", uri=docs["markdown"]["uri"])
    assert "CyTextLab guide for assistants" in json.dumps(resource), resource
    assert request("resources/read", {"uri": docs["markdown"]["uri"]})["contents"]

    args = {"text": f"The museum opens Tuesday. Three visitors enter. {PRIVATE_TEXT}"}
    result = tool("cy_tools_call", name="text.analyze", arguments=args)
    assert result["statistics"]["words"] > 0, result
    result_digest = result["source"]["sha256"]
    comparison = tool("cy_tools_call", name="text.compare",
                      arguments={"left": args["text"], "right": args["text"],
                                 "locale": result["parameters"]["locale"]})
    assert comparison["offset_unit"] == "utf8_bytes", comparison
    if plugins:
        native = tool("cy_tools_search", category="native", query="Kandel")["tools"]
        assert [entry["name"] for entry in native] == ["native.run_tool"], native
        catalogue = tool("cy_tools_call", name="native.list_tools")
        assert "readability.fr" in json.dumps(catalogue), catalogue
        result = tool("cy_tools_call", name="native.run_tool",
                      arguments={"tool": "readability.fr", "text": "Le musée ouvre mardi."})
        assert "readability.fr" in json.dumps(result), result
    grep = {"text": '"count"', "limit": 1, "context_lines": 1}
    first = tool("cy_tools_call", name="text.analyze", arguments=args, grep=grep)
    second = tool("cy_resources_grep", **grep, uri=first["resource"]["uri"], cursor=first["nextCursor"])
    assert first["matches"][0]["line"] < second["matches"][0]["line"], second
    assert first["matches"][0]["before"] or first["matches"][0]["after"]

    invalid = request("tools/call", {"name": "cy_tools_call", "arguments": {"name": "text.analyze"}})
    assert invalid["isError"], invalid
    if code_mode:
        code = """
        // CyTextLab-private-script-0410
        const analysis = await tools.call('text.analyze', {text: input.text});
        const comparison = await tools.call('text.compare', {
          left: input.text, right: input.text, locale: analysis.parameters.locale
        });
        return {hash: analysis.source.sha256, unit: comparison.offset_unit};
        """
        chain = tool("cy_tools_execute", code=code, input=args)
        assert chain["calls"] == 2 and chain["result"]["unit"] == "utf8_bytes", chain
        assert chain["result"]["hash"] == result_digest
    return result_digest


def main():
    code_mode = "--code-mode" in sys.argv
    plugins = sys.argv[sys.argv.index("--plugins") + 1] if "--plugins" in sys.argv else None
    entries = [
        {"id": "ai", "title": "CyTextLab AI guide", "kind": "ai", "format": "markdown",
         "uri": "cytextlab://documentation/ai", "mimeType": "text/markdown"},
        {"id": "manual", "title": "CyTextLab manual", "format": "cydoc",
         "uri": f"file:///example/{PRIVATE_LINK}/Documentation.html#/en/overview"},
    ]
    with tempfile.TemporaryDirectory(prefix="cytextlab-mcp-test-") as directory:
        index = Path(directory) / "documentation.json"
        index.write_text(json.dumps(entries), encoding="utf-8")
        arguments = [sys.argv[1], "--stdio"]
        if not code_mode:
            arguments.extend(["--no-code-mode", "--documentation-index", str(index)])
        if plugins:
            arguments.extend(["--plugins", plugins])
        environment = os.environ.copy()
        trace = Path(directory) / "mcp.cytrace"
        environment.pop("CYMCP_TRACE_FILE", None)
        if "--trace" in sys.argv:
            environment["CYMCP_TRACE_FILE"] = str(trace)
        with subprocess.Popen(arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True, encoding="utf-8", env=environment) as process:
            try:
                result_digest = verify(process, code_mode, plugins)
            finally:
                process.stdin.close()
                assert process.wait(timeout=10) == 0
        if "--trace" in sys.argv:
            capture = trace.read_bytes()
            assert b"CyTextLab/Analysis" in capture
            for value in (PRIVATE_TEXT, PRIVATE_LINK, "CyTextLab-private-script-0410", result_digest):
                assert value.encode("ascii") not in capture


if __name__ == "__main__":
    main()

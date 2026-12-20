#!/usr/bin/env python3
"""Verify the API example and HTTP transport locally without a provider key."""

import asyncio
import contextlib
import json
import os
import secrets
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
import httpx

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "examples" / "mcp"))
import openai_client

operations = [
    {"op": "sketch", "plane": "XY", "entities": [
        {"type": "circle", "center": [x, y], "radius_mm": radius}
        for x, y, radius in [(0, 0, 50), (0, 0, 20), (35, 0, 5), (0, 35, 5), (-35, 0, 5), (0, -35, 5)]
    ]},
    {"op": "extrude", "sketch": 1, "distance_mm": 15},
]


def api_example(executable, workspace):
    calls = iter([
        ("apply_operations", {"operations": operations}),
        ("measure_body", {"body": 2}),
        ("apply_operations", {"operations": [{"op": "edit_extrude", "id": 2, "distance_mm": 20}]}),
        ("save_model", {"path": "api-flange.graph3d"}),
        ("export_body", {"body": 2, "format": "step", "path": "api-flange.step"}),
        ("export_body", {"body": 2, "format": "pdf", "path": "api-flange.pdf"}),
    ])
    round_number = 0

    def fake_responses(_key, payload):
        nonlocal round_number
        if round_number:
            answer = json.loads(payload["input"][-1]["output"])
            assert "error" not in answer, answer
            if round_number == 2:
                assert answer["solid_count"] == 1
                assert abs(answer["volume_mm3"] - 94247.7796) < 0.01
        round_number += 1
        call = next(calls, None)
        if call is None:
            return {"status": "completed", "output": []}
        return {"status": "completed", "output": [
            {"type": "function_call", "name": call[0], "arguments": json.dumps(call[1]),
             "call_id": f"test-{round_number}"}
        ]}

    openai_client.respond = fake_responses
    with openai_client.Graph3D(executable, workspace) as cad:
        tools = cad.request("tools/list")["tools"]
        openai_client.model_session(cad, tools, "mock-key", "mock-model", "Build the flange.")
    assert (workspace / "api-flange.graph3d").is_file()
    assert (workspace / "api-flange.pdf").read_bytes().startswith(b"%PDF-")
    assert (workspace / "api-flange.step").read_bytes().startswith(b"ISO-10303-21")


@contextlib.asynccontextmanager
async def connect(url, token):
    async with httpx.AsyncClient(headers={"Authorization": f"Bearer {token}"}, timeout=30) as http:
        async with streamable_http_client(url, http_client=http) as (read, write, _):
            async with ClientSession(read, write) as session:
                await session.initialize()
                yield session


async def verify_http(url, token):
    async with connect(url, token) as cad, connect(url, token) as other:
        assert len((await cad.list_tools()).tools) == 9
        created = await cad.call_tool("apply_operations", {"operations": operations})
        assert not created.isError and created.structuredContent["next_id"] == 3, created
        isolated = await other.call_tool("inspect_model")
        assert isolated.structuredContent["next_id"] == 1
        preview = await cad.call_tool("preview_body", {"body": 2})
        assert not preview.isError and preview.content[0].mimeType == "image/png"
        result = await cad.call_tool("save_model", {"path": "http-flange.graph3d"})
        assert not result.isError, result


def http_gateway(executable, workspace):
    with socket.socket() as binding:
        binding.bind(("127.0.0.1", 0))
        port = binding.getsockname()[1]
    token = secrets.token_urlsafe(32)
    command = [sys.executable, str(root / "examples/mcp/http_gateway.py"),
               "--server", str(executable), "--workspace", str(workspace), "--port", str(port)]
    process = subprocess.Popen(command, env={**os.environ, "GRAPH3D_MCP_TOKEN": token},
                               creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    url = f"http://127.0.0.1:{port}/mcp"
    try:
        for _ in range(50):
            try:
                urllib.request.urlopen(url, timeout=1)
            except urllib.error.HTTPError as error:
                assert error.code == 401
                break
            except urllib.error.URLError:
                time.sleep(0.1)
        else:
            raise RuntimeError("The gateway did not start.")
        asyncio.run(verify_http(url, token))
        assert (workspace / "http-flange.graph3d").is_file()
    finally:
        process.terminate()
        process.wait(timeout=10)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        executable = Path(sys.argv[1]).resolve()
        api_example(executable, Path(work))
        http_gateway(executable, Path(work))
    print("API bridge and authenticated, isolated HTTP sessions passed.")

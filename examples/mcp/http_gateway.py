#!/usr/bin/env python3
"""Expose Graph3D through authenticated MCP Streamable HTTP."""

import argparse
import hmac
import os
from contextlib import asynccontextmanager
from pathlib import Path

import anyio
import uvicorn
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from mcp.server.lowlevel import Server
from mcp.server.streamable_http_manager import StreamableHTTPSessionManager
from mcp.server.transport_security import TransportSecuritySettings
from mcp.types import CallToolResult
from starlette.applications import Starlette
from starlette.responses import Response
from starlette.routing import Mount


def gateway(executable, workspace, token, hosts, origins):
    child_env = dict(os.environ)
    for key in ("GRAPH3D_MCP_TOKEN", "OPENAI_API_KEY", "ANTHROPIC_API_KEY"):
        child_env.pop(key, None)
    process = StdioServerParameters(
        command=str(executable), args=["--workspace", str(workspace)], env=child_env,
    )

    @asynccontextmanager
    async def session(_server):
        async with stdio_client(process) as streams:
            async with ClientSession(*streams) as cad:
                await cad.initialize()
                yield cad, anyio.Lock()

    server = Server("Graph3D", lifespan=session)

    @server.list_tools()
    async def list_tools():
        cad, lock = server.request_context.lifespan_context
        async with lock:
            return (await cad.list_tools()).tools

    @server.call_tool()
    async def call_tool(name, arguments) -> CallToolResult:
        cad, lock = server.request_context.lifespan_context
        async with lock:
            return await cad.call_tool(name, arguments)

    manager = StreamableHTTPSessionManager(
        app=server, json_response=True,
        security_settings=TransportSecuritySettings(
            enable_dns_rebinding_protection=True, allowed_hosts=hosts, allowed_origins=origins,
        ),
    )

    @asynccontextmanager
    async def lifespan(_app):
        async with manager.run():
            yield

    async def authenticated(scope, receive, send):
        if scope["type"] != "http":
            await send({"type": "websocket.close", "code": 1008})
            return
        authorization = [
            value for name, value in scope["headers"] if name.lower() == b"authorization"
        ]
        if len(authorization) != 1 or not hmac.compare_digest(authorization[0], b"Bearer " + token):
            await Response(status_code=401, headers={"WWW-Authenticate": "Bearer"})(scope, receive, send)
            return
        if scope.get("path", "").rstrip("/") != "/mcp":
            await Response(status_code=404)(scope, receive, send)
            return
        await manager.handle_request(scope, receive, send)

    return Starlette(routes=[Mount("/", app=authenticated)], lifespan=lifespan)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", required=True, type=Path)
    parser.add_argument("--workspace", required=True, type=Path)
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--allow-host", action="append", default=[])
    parser.add_argument("--allow-origin", action="append", default=[])
    options = parser.parse_args()
    token = os.environ.get("GRAPH3D_MCP_TOKEN", "")
    if len(token) < 32 or not token.isascii() or any(char.isspace() for char in token):
        parser.error("Set GRAPH3D_MCP_TOKEN to a random ASCII token of at least 32 characters.")
    if not options.server.is_file() or not options.workspace.is_dir():
        parser.error("Specify an existing Graph3D MCP executable and workspace.")
    hosts = [f"localhost:{options.port}", f"127.0.0.1:{options.port}", *options.allow_host]
    origins = [f"http://{host}" for host in hosts[:2]] + options.allow_origin
    app = gateway(options.server.resolve(), options.workspace.resolve(), token.encode("ascii"), hosts, origins)
    uvicorn.run(app, host="127.0.0.1", port=options.port, proxy_headers=False)


if __name__ == "__main__":
    main()

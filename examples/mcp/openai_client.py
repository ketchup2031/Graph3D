#!/usr/bin/env python3
"""Use the OpenAI Responses API with a local Graph3D MCP process."""

import argparse
import json
import os
import subprocess
import sys
import urllib.request
from pathlib import Path


class Graph3D:
    def __init__(self, executable, workspace):
        self.command = [str(executable.resolve()), "--workspace", str(workspace.resolve())]
        self.process = None
        self.request_id = 0

    def __enter__(self):
        self.process = subprocess.Popen(
            self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            encoding="utf-8", text=True,
        )
        try:
            init = self.request("initialize", {
                "protocolVersion": "2025-11-25",
                "clientInfo": {"name": "graph3d-openai-example", "version": "1"},
                "capabilities": {},
            })
            if init.get("protocolVersion") != "2025-11-25":
                raise RuntimeError("Graph3D did not negotiate the requested version.")
            self.send({"method": "notifications/initialized"})
            return self
        except BaseException:
            self.__exit__(None, None, None)
            raise

    def __exit__(self, *_):
        if self.process is None:
            return
        self.process.stdin.close()
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        finally:
            self.process.stdout.close()

    def send(self, message):
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", **message}) + "\n")
        self.process.stdin.flush()

    def request(self, method, params=None):
        self.request_id += 1
        self.send({"id": self.request_id, "method": method, "params": params or {}})
        line = self.process.stdout.readline()
        if not line:
            raise RuntimeError("Graph3D closed the connection.")
        reply = json.loads(line)
        if reply.get("id") != self.request_id or "error" in reply:
            raise RuntimeError(reply.get("error", "Unexpected MCP response ID."))
        return reply["result"]


def respond(key, payload):
    request = urllib.request.Request(
        "https://api.openai.com/v1/responses",
        data=json.dumps(payload).encode(),
        headers={"Authorization": f"Bearer {key}", "Content-Type": "application/json"},
    )
    with urllib.request.urlopen(request, timeout=120) as response:
        return json.load(response)


def model_session(cad, tools, key, model, prompt):
    instructions = (
        "Model mechanical parts using the Graph3D tools. All lengths are in millimetres. "
        "Batch related steps and review the model and measurements before saving. "
        "Use workspace-relative file names. Only save or export files the user requests."
    )
    inputs = [{"role": "user", "content": prompt}]
    for _ in range(20):
        response = respond(key, {
            "model": model, "input": inputs, "instructions": instructions,
            "tools": tools, "parallel_tool_calls": False, "store": False,
            "include": ["reasoning.encrypted_content"],
        })
        if response["status"] != "completed":
            raise RuntimeError(f"OpenAI response status: {response['status']}")
        calls = [item for item in response["output"] if item["type"] == "function_call"]
        if not calls:
            for item in response["output"]:
                for content in item.get("content", []):
                    if content["type"] == "output_text":
                        print(content["text"])
            return
        inputs.extend(item for item in response["output"] if item["type"] in ("function_call", "message", "reasoning"))
        for call in calls:
            result = cad.request("tools/call", {
                "name": call["name"], "arguments": json.loads(call["arguments"]),
            })
            if "structuredContent" in result:
                output = json.dumps(result["structuredContent"], ensure_ascii=False)
            else:
                output = [
                    {"type": "input_image", "image_url": f"data:{item['mimeType']};base64,{item['data']}"}
                    for item in result["content"] if item["type"] == "image"
                ]
            inputs.append({"type": "function_call_output", "call_id": call["call_id"], "output": output})
    raise RuntimeError("Stopped after 20 model responses.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", required=True, type=Path)
    parser.add_argument("--workspace", required=True, type=Path)
    parser.add_argument("--model")
    parser.add_argument("--list-tools", action="store_true")
    parser.add_argument("prompt", nargs="?")
    options = parser.parse_args()
    key = os.environ.get("OPENAI_API_KEY")
    if not options.list_tools and (not key or not options.model or not options.prompt):
        parser.error("Pass --model, a prompt and OPENAI_API_KEY, or use --list-tools.")
    with Graph3D(options.server, options.workspace) as cad:
        tools = cad.request("tools/list")["tools"]
        if options.list_tools:
            print("\n".join(tool["name"] for tool in tools))
            return
        functions = [
            {"type": "function", "name": tool["name"], "description": tool["description"],
             "parameters": tool["inputSchema"], "strict": False}
            for tool in tools
        ]
        model_session(cad, functions, key, options.model, options.prompt)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(str(error))

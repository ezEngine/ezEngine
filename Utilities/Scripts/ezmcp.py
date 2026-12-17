#!/usr/bin/env python3
"""Calls tools of a running ezEditor or ezPlayer over MCP, several in one go.

  ezmcp.py <port> <tool> [json-arguments] [<tool> [json-arguments] ...]
  ezmcp.py <port> --list [tool ...]     names of all tools, or description and input schema of the named ones

Options, before the port:
  --wait <seconds>   wait until the server answers (after the launch of the editor or the game)
  --timeout <s>      how long each call may take (default 60). Only builds, exports and transforms of many assets need more
  --max <chars>      cut each result after this many characters (default 6000, 0: no limit)

The calls run in order. The first one that fails ends the run with exit code 1, the rest is not called.
"""

import json
import sys
import time
import urllib.error
import urllib.request


def request(port, method, params, timeout):
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": method, "params": params}).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{port}/mcp", body, {"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as response:
        reply = json.load(response)
    if "error" in reply:
        raise RuntimeError(reply["error"].get("message", reply["error"]))
    return reply["result"]


def wait_for_server(port, seconds):
    end = time.monotonic() + seconds
    while True:
        try:
            request(port, "tools/list", {}, 5)
            return
        except (OSError, ValueError):
            if time.monotonic() > end:
                sys.exit(f"No answer on port {port} after {seconds} seconds.")
            time.sleep(0.5)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    args = sys.argv[1:]
    wait = 0
    limit = 6000
    timeout = 60
    while len(args) > 1 and args[0] in ("--wait", "--timeout", "--max"):
        if args[0] == "--wait":
            wait = int(args[1])
        elif args[0] == "--timeout":
            timeout = int(args[1])
        else:
            limit = int(args[1])
        args = args[2:]

    if len(args) < 2 or not args[0].isdigit():
        sys.exit(__doc__)

    port, args = args[0], args[1:]
    if wait > 0:
        wait_for_server(port, wait)

    if args[0] == "--list":
        tools = request(port, "tools/list", {}, 30)["tools"]
        if len(args) == 1:
            print(" ".join(t["name"] for t in tools))
        for tool in tools:
            if tool["name"] in args[1:]:
                print(f"{tool['name']}: {tool.get('description', '')}\n{json.dumps(tool['inputSchema'])}\n")
        unknown = [name for name in args[1:] if name not in {t["name"] for t in tools}]
        if unknown:
            sys.exit(f"Unknown tools: {' '.join(unknown)}")
        return

    calls = []
    for arg in args:
        if arg.lstrip().startswith("{"):
            if not calls or calls[-1][1] is not None:
                sys.exit(f"Arguments without a tool name: {arg}")
            calls[-1][1] = json.loads(arg)
        else:
            calls.append([arg, None])

    for name, arguments in calls:
        try:
            result = request(port, "tools/call", {"name": name, "arguments": arguments or {}}, timeout)
        except TimeoutError:
            sys.exit(f"== {name} FAILED\nNo answer after {timeout} seconds. The host may still work on it: app_ping answers when it is done. "
                     "If it stays silent, the host hangs. For a call that is known to be slow, use --timeout.")
        text = "\n".join(c.get("text", "") for c in result.get("content", []))
        if limit and len(text) > limit:
            text = text[:limit] + f"\n... cut, {len(text)} characters in total (--max)"
        failed = result.get("isError", False)
        print(f"== {name}{' FAILED' if failed else ''}\n{text}")
        if failed:
            sys.exit(1)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as e:
        sys.exit(f"Error: {e}")

#!/usr/bin/env python3
# A stand-in for `claude -p --input-format stream-json --output-format stream-json`: for each user message it
# streams a short reply; a message "perm" makes it ask permission to run Bash first; "die" exits with an error.
# SDK-hosted MCP servers (initialize.sdkMcpServers) are reached over stdin/stdout: "mcp" replies with their tools
# ("server:tool,…"), "mcpcall <tool> <json args>" calls that tool of the first one and replies with its text.
import json, os, sys

def out(o):
    sys.stdout.write(json.dumps(o) + "\n"); sys.stdout.flush()

if os.environ.get("FAKE_CLAUDE_ARGS"):
    with open(os.environ["FAKE_CLAUDE_ARGS"], "a") as f:
        f.write(json.dumps({"argv": sys.argv[1:], "cwd": os.getcwd(), "env": {k: v for k, v in os.environ.items() if k.startswith("ANTHROPIC_") or k in ("CLAUDE_CODE_OAUTH_TOKEN", "CLAUDE_CODE_SUBAGENT_MODEL")}}) + "\n")
session = "fake-session"
for i, a in enumerate(sys.argv):
    if a in ("--session-id", "--resume"):
        session = sys.argv[i + 1]
cost = 0.0
inited = False
sdk_servers = []
rpc_seq = 0

def mcp(server, message):
    global rpc_seq
    rpc_seq += 1
    out({"type": "control_request", "request_id": "mcp%d" % rpc_seq,
         "request": {"subtype": "mcp_message", "server_name": server, "message": message}})
    return json.loads(sys.stdin.readline())["response"]["response"]["mcp_response"]

for line in sys.stdin:
    msg = json.loads(line)
    if msg.get("type") == "control_request":
        if msg["request"].get("subtype") == "initialize":
            sdk_servers = msg["request"].get("sdkMcpServers", [])
            out({"type": "control_response", "response": {"subtype": "success", "request_id": msg["request_id"], "response": {}}})
        continue
    if msg.get("type") == "control_response":
        continue
    if msg.get("type") != "user":
        continue
    text = msg["message"]["content"]
    if not inited:
        out({"type": "system", "subtype": "init", "session_id": session, "model": "fake-model"})
        inited = True
    if text == "die":
        sys.stderr.write("boom\n"); sys.exit(3)
    reply = "Hello"
    if text == "mcp":
        names = []
        for server in sdk_servers:
            mcp(server, {"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {"protocolVersion": "2025-06-18"}})
            mcp(server, {"jsonrpc": "2.0", "method": "notifications/initialized"})
            names += [server + ":" + t["name"] for t in mcp(server, {"jsonrpc": "2.0", "id": 1, "method": "tools/list"})["result"]["tools"]]
        reply = ",".join(names)
    elif text.startswith("mcpcall "):
        _, tool, args = text.split(" ", 2)
        res = mcp(sdk_servers[0], {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": tool, "arguments": json.loads(args)}})
        reply = res["result"]["content"][0]["text"]
    out({"type": "stream_event", "event": {"type": "message_start", "message": {"id": "m1", "usage": {"input_tokens": 10}}}})
    out({"type": "stream_event", "event": {"type": "content_block_start", "index": 0, "content_block": {"type": "text"}}})
    out({"type": "stream_event", "event": {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": reply[:3]}}})
    out({"type": "stream_event", "event": {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": reply[3:]}}})
    out({"type": "stream_event", "event": {"type": "content_block_stop", "index": 0}})
    out({"type": "assistant", "message": {"id": "m1", "content": [{"type": "text", "text": reply}]}})
    if text == "perm":
        out({"type": "assistant", "message": {"id": "m2", "content": [{"type": "tool_use", "id": "t1", "name": "Bash", "input": {"command": "ls"}}]}})
        out({"type": "control_request", "request_id": "p1", "request": {"subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "ls"}}})
        answer = json.loads(sys.stdin.readline())
        ok = answer["response"]["response"]["behavior"] == "allow"
        out({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "t1", "content": "file.txt" if ok else "denied", "is_error": not ok}]}})
    cost += 0.01
    out({"type": "result", "subtype": "success", "is_error": False, "result": reply, "total_cost_usd": cost, "num_turns": 1, "duration_ms": 5})

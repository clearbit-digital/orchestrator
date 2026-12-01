#!/usr/bin/env python3
# A stand-in for `pi --mode rpc`: a prompt streams a short reply; "slow" streams until an abort arrives; "die" exits
# with an error; "tool" runs a bash tool call first; "fail" ends the run with a model error.
import json, os, sys, threading

def out(o):
    sys.stdout.write(json.dumps(o) + "\n"); sys.stdout.flush()

if os.environ.get("FAKE_PI_ARGS"):
    with open(os.environ["FAKE_PI_ARGS"], "a") as f:
        f.write(json.dumps({"argv": sys.argv[1:], "cwd": os.getcwd()}) + "\n")

aborted = threading.Event()
usage = {"input": 10, "output": 2, "cacheRead": 0, "cacheWrite": 0, "totalTokens": 12, "cost": {"total": 0.01}}

def reply(text, msg_id):
    out({"type": "message_start", "message": {"role": "assistant"}})
    out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_start", "contentIndex": 0}})
    out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_delta", "contentIndex": 0, "delta": text}})
    out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_end", "contentIndex": 0, "content": text}})
    out({"type": "message_end", "message": {"role": "assistant", "usage": usage, "stopReason": "stop", "model": "fake-model"}})

def run(text):
    out({"type": "agent_start"})
    if text == "slow":
        out({"type": "message_start", "message": {"role": "assistant"}})
        out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_start", "contentIndex": 0}})
        out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_delta", "contentIndex": 0, "delta": "working"}})
        aborted.wait(30)
        out({"type": "message_end", "message": {"role": "assistant", "usage": usage, "stopReason": "aborted"}})
        out({"type": "agent_end", "messages": [], "willRetry": False})
        out({"type": "agent_settled", "aborted": True})
        aborted.clear()
        return
    if text == "fail":
        out({"type": "message_end", "message": {"role": "assistant", "usage": usage, "stopReason": "error", "errorMessage": "401 bad key"}})
        out({"type": "agent_settled", "aborted": False})
        return
    if text == "stream":
        import time
        out({"type": "message_start", "message": {"role": "assistant"}})
        out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_start", "contentIndex": 0}})
        for w in ("one ", "two ", "three"):
            out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_delta", "contentIndex": 0, "delta": w}})
            time.sleep(0.3)
        out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "text_end", "contentIndex": 0, "content": "one two three"}})
        out({"type": "message_end", "message": {"role": "assistant", "usage": usage, "stopReason": "stop"}})
        out({"type": "agent_settled", "aborted": False})
        return
    if text == "nokey":
        out({"type": "message_end", "message": {"role": "assistant", "usage": usage, "stopReason": "error", "errorMessage": "No API key found for the selected model."}})
        out({"type": "agent_settled", "aborted": False})
        return
    if text == "tool":
        out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "toolcall_start", "contentIndex": 0, "id": "c1", "toolName": "bash"}})
        out({"type": "message_update", "usage": usage, "assistantMessageEvent": {"type": "toolcall_end", "contentIndex": 0, "toolCall": {"id": "c1", "name": "bash", "arguments": {"command": "ls"}}}})
        out({"type": "tool_execution_start", "toolCallId": "c1", "toolName": "bash", "args": {"command": "ls"}})
        out({"type": "tool_execution_end", "toolCallId": "c1", "toolName": "bash", "result": {"content": [{"type": "text", "text": "a.txt"}]}, "isError": False})
    reply("Hello", "m1")
    out({"type": "agent_end", "messages": [], "willRetry": False})
    out({"type": "agent_settled", "aborted": False})

for line in sys.stdin:
    msg = json.loads(line)
    t = msg.get("type")
    if t == "prompt":
        out({"type": "response", "command": "prompt", "success": True, "data": {"disposition": "started"}})
        text = msg["message"]
        if text == "die":
            sys.stderr.write("boom\n"); sys.exit(3)
        threading.Thread(target=run, args=(text,), daemon=True).start()
    elif t == "abort":
        aborted.set()
        out({"type": "response", "command": "abort", "success": True})

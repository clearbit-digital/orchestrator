#!/usr/bin/env python3
# Stands in for `claude -p` / `cmd -p` as the code index's cheap model (ORCH_CHEAP_MODEL_PROGRAM).
# argv[1] is the engine. Summary prompts get a JSON summary per file ("zebracorn" marks stub text);
# questions get "ANSWER (stub): <question>". Every call is appended to $STUB_LOG.
# STUB_FAIL=1: fail like a missing CLI; STUB_SKIP=<text>: leave matching files out of summary replies.
import json, os, re, sys

engine = sys.argv[1] if len(sys.argv) > 1 else "claude"
prompt = sys.stdin.read()
skip = os.environ.get("STUB_SKIP", "")  # leave files whose path contains this out of the reply
log = os.environ.get("STUB_LOG")
if log:
    with open(log, "a") as f:
        f.write(json.dumps({"engine": engine, "args": sys.argv[2:], "chars": len(prompt)}) + "\n")
if os.environ.get("STUB_FAIL"):  # the CLI is broken / missing: no result line at all
    sys.stderr.write("stub: failing on purpose\n")
    sys.exit(1)

if '{"files"' in prompt:
    files = []
    for m in re.finditer(r"^=== (\S+) \(([^)]*)\) ===\n(?:Definitions: (.*)\n)?", prompt, re.M):
        path, defs = m.group(1), m.group(3) or ""
        symbols = []
        for d in defs.split("; "):
            dm = re.match(r"L(\d+)(?:-(\d+))? (\S+) (.+)$", d.strip())
            if not dm:
                continue
            start = int(dm.group(1))
            symbols.append({"name": dm.group(4), "about": "Does the frobnicate step for " + dm.group(4) + ".",
                            "crux": "%d-%d" % (start, start + 1)})
        if skip and skip in path:
            continue
        files.append({"path": path, "summary": "Stub summary of %s: handles zebracorn logistics." % path, "symbols": symbols})
    text = json.dumps({"files": files})
else:
    q = re.search(r"^Question: (.*)$", prompt, re.M)
    text = "ANSWER (stub): " + (q.group(1) if q else "?") + " — see src/billing/discount.cpp:3"

if engine == "cmd":
    print(json.dumps({"type": "result", "subtype": "success", "finalText": text,
                      "usage": {"inputTokens": len(prompt) // 4, "outputTokens": len(text) // 4, "cacheReadTokens": 0, "cacheWriteTokens": 0}}))
else:
    print(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": text, "total_cost_usd": 0.001,
                      "usage": {"input_tokens": len(prompt) // 4, "output_tokens": len(text) // 4,
                                "cache_read_input_tokens": 0, "cache_creation_input_tokens": 0}}))

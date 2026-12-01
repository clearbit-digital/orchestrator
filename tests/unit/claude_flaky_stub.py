#!/usr/bin/env python3
# Stand-in for Claude Code in stream-json mode that misbehaves on request. Each user message takes
# the next line of MODE (consumed): "ok" (default), "outage" (the API is down: an error turn),
# "hang" (reads it, then never answers again — interrupts included), "crash" (exits mid-turn).
# Logs "start" per process and every message it gets to LOG.
import json, os, sys, time, uuid
if '--version' in sys.argv:
    print('9.9.9 (Claude Code)'); sys.exit(0)
sid = str(uuid.uuid4())
def out(o):
    sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
def log(s):
    with open(LOG, 'a') as f:
        f.write(s + '\n')
def next_mode():
    try:
        with open(MODE) as f:
            lines = f.read().splitlines()
    except OSError:
        return 'ok'
    if not lines:
        return 'ok'
    with open(MODE, 'w') as f:
        f.write('\n'.join(lines[1:]))
    return lines[0].strip() or 'ok'
log('start')
hung = False
while True:
    line = sys.stdin.readline()
    if not line:
        if hung:
            time.sleep(3600)  # really stuck: only a signal ends it
        break
    try:
        o = json.loads(line)
    except ValueError:
        continue
    if hung:
        continue
    if o.get('type') == 'control_request':
        out({'type': 'control_response', 'response': {'subtype': 'success', 'request_id': o.get('request_id'), 'response': {'commands': []}}})
        if o.get('request', {}).get('subtype') == 'initialize':
            out({'type': 'system', 'subtype': 'init', 'session_id': sid, 'model': 'stub'})
        continue
    if o.get('type') != 'user':
        continue
    text = o['message']['content']
    log('msg ' + text)
    out({'type': 'user', 'isReplay': True, 'message': {'role': 'user', 'content': text}, 'uuid': str(uuid.uuid4()), 'session_id': sid})
    mode = next_mode()
    if mode == 'hang':
        hung = True
        continue
    if mode == 'crash':
        sys.exit(3)
    if mode == 'outage':
        reply = 'API Error: 529 {"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}}'
        out({'type': 'assistant', 'error': 'overloaded', 'message': {'id': str(uuid.uuid4()), 'role': 'assistant', 'content': [{'type': 'text', 'text': reply}]}, 'parent_tool_use_id': None, 'session_id': sid})
        out({'type': 'result', 'subtype': 'success', 'is_error': True, 'result': reply, 'num_turns': 1, 'session_id': sid, 'total_cost_usd': 0})
        continue
    reply = 'ok: ' + text[:40]
    out({'type': 'assistant', 'message': {'id': str(uuid.uuid4()), 'role': 'assistant', 'content': [{'type': 'text', 'text': reply}]}, 'parent_tool_use_id': None, 'session_id': sid})
    out({'type': 'result', 'subtype': 'success', 'is_error': False, 'result': reply, 'num_turns': 1, 'session_id': sid, 'total_cost_usd': 0})

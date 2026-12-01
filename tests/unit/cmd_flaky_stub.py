#!/usr/bin/env python3
# Stand-in for Command Code (`cmd -p --output-format json`, one process per run): each run takes the
# next line of MODE (consumed): "ok" (default), "outage" (can't reach the API), or "limit" (usage limit).
# Logs every prompt it gets to LOG.
import json, sys
prompt = sys.stdin.read()
with open(LOG, 'a') as f:
    f.write('run ' + prompt.replace('\n', ' ') + '\n')
try:
    with open(MODE) as f:
        lines = f.read().splitlines()
except OSError:
    lines = []
mode = lines[0].strip() if lines else 'ok'
if lines:
    with open(MODE, 'w') as f:
        f.write('\n'.join(lines[1:]))
if mode == 'outage':
    print(json.dumps({'type': 'result', 'subtype': 'error', 'sessionId': 'cmd-s1', 'finalText': '',
                      'error': 'Error: Unable to connect to the API. Please check your network connection.'}))
    sys.exit(6)
if mode == 'limit':
    print(json.dumps({'type': 'result', 'subtype': 'error', 'sessionId': 'cmd-s1',
                      'finalText': 'partial: renamed the parser',
                      'error': "You've hit your usage limit"}))
    sys.exit(0)
print(json.dumps({'type': 'result', 'subtype': 'success', 'sessionId': 'cmd-s1', 'finalText': 'ok: ' + prompt[:40]}))

#!/usr/bin/env python3
# Stand-in for Claude Code in stream-json mode: at the 5-hour limit unless started with the
# low-priority header (as Claude Code's /low-priority sends it), until the window resets
# (STUB_RESET_AT, seconds since the epoch; default an hour from start). Logs each message it gets.
# Started with CLAUDE_CODE_OAUTH_TOKEN = STUB_FRESH_TOKEN: another Claude account, one with usage left.
import json, os, sys, time, uuid
if '--version' in sys.argv:
    print('9.9.9 (Claude Code)'); sys.exit(0)
with open(LOG + '.args', 'a') as f:  # how it was launched, one JSON line per start
    f.write(json.dumps(sys.argv[1:]) + '\n')
with open(LOG + '.env', 'a') as f:  # the API and credentials it was given, one JSON line per start
    f.write(json.dumps({k: v for k, v in os.environ.items() if k.startswith(('ANTHROPIC_', 'CLAUDE_CODE_')) or k in ('NO_PROXY', 'no_proxy')}) + '\n')
slow = 'anthropic-usage-limit: slow' in os.environ.get('ANTHROPIC_CUSTOM_HEADERS', '')
fresh = bool(os.environ.get('STUB_FRESH_TOKEN')) and os.environ.get('CLAUDE_CODE_OAUTH_TOKEN') == os.environ.get('STUB_FRESH_TOKEN')
sid = str(uuid.uuid4())
reset_at = int(os.environ.get('STUB_RESET_AT') or time.time() + 3600)
def out(o):
    sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()
while True:
    line = sys.stdin.readline()
    if not line:
        break
    try:
        o = json.loads(line)
    except ValueError:
        continue
    if o.get('type') == 'control_request':
        out({'type': 'control_response', 'response': {'subtype': 'success', 'request_id': o.get('request_id'), 'response': {'commands': []}}})
        if o.get('request', {}).get('subtype') == 'initialize':
            out({'type': 'system', 'subtype': 'init', 'session_id': sid, 'model': 'stub'})
    elif o.get('type') == 'user':
        text = o['message']['content']
        with open(LOG, 'a') as f:
            f.write(('fresh ' if fresh else 'slow ' if slow else 'normal ') + text + '\n')
        out({'type': 'user', 'isReplay': True, 'message': {'role': 'user', 'content': text}, 'uuid': str(uuid.uuid4()), 'session_id': sid})
        busy = LOG + '.busy'  # test switch: the next lower-priority request finds no capacity
        if text.startswith(('[refused] ', '[overloaded] ')):  # test switches: Claude Code moves off the model
            if text.startswith('[refused] '):  # Opus 5.5's safeguards refuse it: Opus 4.8 for the rest of the session
                out({'type': 'system', 'subtype': 'model_refusal_fallback', 'trigger': 'refusal', 'direction': 'retry', 'scope': 'session',
                     'original_model': 'claude-opus-5-5', 'fallback_model': 'claude-opus-4-8', 'request_id': None,
                     'api_refusal_category': 'cyber', 'content': "Opus 5.5's safeguards flagged this session. Opus 4.8 is answering instead.",
                     'uuid': str(uuid.uuid4()), 'session_id': sid})
            else:  # overloaded: this turn only
                out({'type': 'system', 'subtype': 'model_fallback', 'trigger': 'overloaded', 'original_model': 'claude-opus-5-5',
                     'fallback_model': 'claude-sonnet-5-5', 'content': 'Opus 5.5 is overloaded', 'uuid': str(uuid.uuid4()), 'session_id': sid})
            reply, err = 'answered by the fallback model', None
        elif fresh:
            out({'type': 'rate_limit_event', 'rate_limit_info': {'status': 'allowed', 'unifiedWindows': {'five_hour': {'utilization': 0.1, 'resetsAt': reset_at}}}, 'session_id': sid})
            reply, err = 'done on the other account', None
        elif slow and os.path.exists(busy):
            os.remove(busy)
            reply, err = "You've hit your session limit", 'rate_limit'
        elif slow:
            reply, err = 'done at lower priority', None
        elif time.time() >= reset_at:
            reply, err = 'done at normal priority', None
        else:
            out({'type': 'rate_limit_event', 'rate_limit_info': {'status': 'rejected', 'rateLimitType': 'five_hour', 'resetsAt': reset_at}, 'session_id': sid})
            reply, err = "You've hit your session limit", 'rate_limit'
        msg = {'type': 'assistant', 'message': {'id': str(uuid.uuid4()), 'role': 'assistant', 'content': [{'type': 'text', 'text': reply}]}, 'parent_tool_use_id': None, 'session_id': sid}
        if err:
            msg['error'] = err
        out(msg)
        out({'type': 'result', 'subtype': 'success', 'is_error': err is not None, 'result': reply, 'num_turns': 1, 'session_id': sid, 'total_cost_usd': 0})

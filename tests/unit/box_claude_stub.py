#!/usr/bin/env python3
# Stand-in for Claude Code in a sealed basebox box (tst_boxes): stream-json like claude_stub.py; it records its
# environment and arguments (LOG.env, one JSON line per start) and answers each message with what its API (the
# gateway, $ANTHROPIC_BASE_URL) says, and whether $HTTPS_PROXY lets it reach 127.0.0.1.
import json, os, socket, sys, urllib.parse, uuid

if '--version' in sys.argv:
    print('9.9.9 (Claude Code)'); sys.exit(0)
keys = ['CLAUDE_CODE_OAUTH_TOKEN', 'ANTHROPIC_BASE_URL', 'HTTPS_PROXY', 'NO_PROXY', 'ANTHROPIC_API_KEY', 'ORCH_TOKEN', 'ORCH_SOCKET',
        'ORCH_AGENT_ID', 'CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC', 'BASEBOX_PROJECT']
with open(LOG + '.env', 'a') as f:
    f.write(json.dumps({'env': {k: os.environ.get(k) for k in keys}, 'args': sys.argv[1:], 'cwd': os.getcwd()}) + '\n')
sid = str(uuid.uuid4())


def out(o):
    sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()


def http(raw):
    u = urllib.parse.urlparse(os.environ['ANTHROPIC_BASE_URL'])
    s = socket.create_connection((u.hostname, u.port), timeout=10)
    s.sendall(raw)
    data = b''
    while True:
        c = s.recv(65536)
        if not c:
            break
        data += c
    return data.decode('utf-8', 'replace')


while True:
    line = sys.stdin.readline()
    if not line:
        break
    try:
        o = json.loads(line)
    except ValueError:
        continue
    if o.get('type') == 'control_response' and o.get('response', {}).get('request_id') == 'ask-1':
        # The answer to its AskUserQuestion (tst_clientapi): echoed as the turn's result.
        r = o['response'].get('response', {})
        reply = 'answers=%s' % json.dumps(r.get('updatedInput', {}).get('answers'), sort_keys=True)
        out({'type': 'assistant', 'message': {'id': str(uuid.uuid4()), 'role': 'assistant', 'content': [{'type': 'text', 'text': reply}]},
             'parent_tool_use_id': None, 'session_id': sid})
        out({'type': 'result', 'subtype': 'success', 'is_error': False, 'result': reply, 'num_turns': 1, 'session_id': sid, 'total_cost_usd': 0})
    elif o.get('type') == 'user' and str(o['message']['content']).find('ASK THE USER') >= 0:
        out({'type': 'user', 'isReplay': True, 'message': {'role': 'user', 'content': o['message']['content']}, 'uuid': str(uuid.uuid4()), 'session_id': sid})
        out({'type': 'control_request', 'request_id': 'ask-1', 'request': {'subtype': 'can_use_tool', 'tool_name': 'AskUserQuestion', 'input': {
            'questions': [{'question': 'Which colour?', 'header': 'Colour', 'multiSelect': False,
                           'options': [{'label': 'red', 'description': 'warm'}, {'label': 'blue', 'description': 'cool'}]}]}}})
    elif o.get('type') == 'control_request':
        out({'type': 'control_response', 'response': {'subtype': 'success', 'request_id': o.get('request_id'), 'response': {'commands': []}}})
        if o.get('request', {}).get('subtype') == 'initialize':
            out({'type': 'system', 'subtype': 'init', 'session_id': sid, 'model': 'stub'})
    elif o.get('type') == 'user':
        text = o['message']['content']
        out({'type': 'user', 'isReplay': True, 'message': {'role': 'user', 'content': text}, 'uuid': str(uuid.uuid4()), 'session_id': sid})
        body = '{"model":"x"}'
        api = http(('POST /v1/messages HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer %s\r\nx-api-key: %s\r\nContent-Length: %d\r\n\r\n%s'
                    % (os.environ.get('CLAUDE_CODE_OAUTH_TOKEN'), os.environ.get('ANTHROPIC_API_KEY'), len(body), body)).encode())
        tunnel = http(b'CONNECT 127.0.0.1:443 HTTP/1.1\r\nHost: 127.0.0.1:443\r\n\r\n').split('\r\n')[0]
        reply = 'api=%s tunnel=%s' % (api.split('\r\n\r\n', 1)[-1], tunnel)
        out({'type': 'assistant', 'message': {'id': str(uuid.uuid4()), 'role': 'assistant', 'content': [{'type': 'text', 'text': reply}]},
             'parent_tool_use_id': None, 'session_id': sid})
        out({'type': 'result', 'subtype': 'success', 'is_error': False, 'result': reply, 'num_turns': 1, 'session_id': sid, 'total_cost_usd': 0})

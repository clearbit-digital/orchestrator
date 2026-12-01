#!/usr/bin/env python3
# Stand-in for basebox (tests that set ORCH_BASEBOX to it): the project boxes are records in $BASEBOX_STUB_STATE
# (JSON: {"boxes": {id: {"files": path | "private", "services": [...], "folders": [...]}}}); `project run` logs its
# command line to $BASEBOX_STUB_STATE.runs (one JSON line each) and runs the command right here, as basebox would in
# the box: only the variables it is given (--env, --pass-env) plus PATH/HOME, in --cwd. The service directory of a box
# is the same path outside and "inside".
import json, os, sys

STATE = os.environ['BASEBOX_STUB_STATE']


def load():
    try:
        with open(STATE) as f:
            return json.load(f)
    except FileNotFoundError:
        return {'boxes': {}}


def save(s):
    with open(STATE + '.tmp', 'w') as f:
        json.dump(s, f)
    os.replace(STATE + '.tmp', STATE)


def esc(v):
    return str(v).replace('\\', '\\\\').replace('\t', '\\t').replace('\n', '\\n')


def rec(*fields):
    print('\t'.join(esc(f) for f in fields))


def fail(msg, code=1):
    print('error - ' + msg, file=sys.stderr)
    sys.exit(code)


def data_dir(i):
    return os.path.join(os.environ.get('XDG_DATA_HOME', os.path.expanduser('~/.local/share')), 'basebox', 'projects', i)


def service_dir(i):
    return os.path.join(os.environ['XDG_RUNTIME_DIR'], 'basebox', 'services', 'orchestrator', i)


a = sys.argv[1:]
if a[:2] == ['software', 'list']:
    if not os.environ.get('BASEBOX_STUB_NO_CLAUDE'):
        rec('claude-code', 'script', 'https://claude.ai/install.sh', 'host', '1000', 'claude', '0', '/opt/basebox/software/claude-code', 'claude-code')
    sys.exit(0)
if a[:1] != ['project']:
    fail('stub: only `project` and `software list` commands')
sub, rest = a[1], a[2:]
s = load()
boxes = s['boxes']

if sub == 'list':
    for i, b in sorted(boxes.items()):
        files = b.get('files', 'private')
        attached = files != 'private'
        rec(i, i, 'fedora', '1' if b.get('running') else '0', 'attached' if attached else 'private',
            # private: shown at ~/Projects/<id> in the box, kept in <data>/files (as basebox has it)
            files if attached else os.path.join(os.environ.get('HOME', ''), 'Projects', i),
            files if attached else os.path.join(data_dir(i), 'files'), '', '', '', '', '', '', 'box')
elif sub == 'show':
    i = rest[0]
    if i not in boxes:
        fail('no project box ' + i)
    rec('id', i)
    rec('data', data_dir(i))
    for f in boxes[i].get('folders', []):
        rec('folder', f)
elif sub == 'services':
    i = rest[0]
    if i not in boxes:
        fail('no project box ' + i)
    for name in boxes[i].get('services', []):
        d = service_dir(i)
        os.makedirs(d, mode=0o700, exist_ok=True)
        rec(name, d, d)
elif sub == 'set':
    i = rest[0]
    if i not in boxes:
        fail('no project box ' + i)
    if '--add-service' in rest:
        name = rest[rest.index('--add-service') + 1]
        boxes[i].setdefault('services', [])
        if name not in boxes[i]['services']:
            boxes[i]['services'].append(name)
    save(s)
elif sub == 'new':
    i = rest[0]
    if i in boxes:
        fail('project box %s exists already' % i)
    files = rest[rest.index('--files') + 1] if '--files' in rest else 'private'
    boxes[i] = {'files': files, 'services': [], 'folders': [], 'new_args': rest[1:]}
    os.makedirs(os.path.join(data_dir(i), 'home'), exist_ok=True)
    save(s)
    print(i)
elif sub == 'run':
    i = rest[0]
    if i not in boxes:
        fail('no project box ' + i)
    with open(STATE + '.runs', 'a') as f:
        f.write(json.dumps(a) + '\n')
    env = {'PATH': os.environ.get('PATH', ''), 'HOME': os.environ.get('HOME', ''), 'BASEBOX_PROJECT': i}
    cwd, exe, k = None, None, 1
    while k < len(rest):
        opt = rest[k]
        if opt == '--':
            k += 1
            break
        val = rest[k + 1]
        if opt == '--cwd':
            cwd = val
        elif opt == '--env':
            key, _, value = val.partition('=')
            env[key] = value
        elif opt == '--pass-env':
            if val not in os.environ:
                fail('--pass-env %s: not set' % val)
            env[val] = os.environ[val]
        elif opt == '--exec':
            exe = val
        elif opt not in ('--net', '--app', '--mode'):
            fail('stub: unknown option ' + opt)
        k += 2
    cmd = rest[k:]
    if exe:
        cmd = [exe] + cmd
    if not cmd:
        fail('stub: no command')
    if cwd:
        os.chdir(cwd)
    os.execvpe(cmd[0], cmd, env)
else:
    fail('stub: unknown project command ' + sub)

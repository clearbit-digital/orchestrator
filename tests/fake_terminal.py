#!/usr/bin/env python3
"""Run a command inside a pseudo-terminal, like a terminal emulator would (used to test session grabbing)."""
import os, pty, select, sys, time

pid, fd = pty.fork()
if pid == 0:
    os.execvp(sys.argv[1], sys.argv[1:])
log = open(os.environ.get("FAKE_TERM_LOG", "/dev/null"), "ab")
fifo = os.environ.get("FAKE_TERM_INPUT")
inp = None
if fifo:
    if not os.path.exists(fifo):
        os.mkfifo(fifo)
    inp = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)  # RDWR: never sees EOF
while True:
    try:
        r, _, _ = select.select([fd] + ([inp] if inp is not None else []), [], [], 0.5)
        if inp is not None and inp in r:
            os.write(fd, os.read(inp, 4096))
        if fd in r:
            data = os.read(fd, 65536)
            if not data:
                break
            log.write(data)
            log.flush()
    except OSError:
        break
    done, status = os.waitpid(pid, os.WNOHANG)
    if done:
        print(f"child exited status={status}", flush=True)
        break

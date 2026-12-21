#!/usr/bin/env python3
"""Send a command to the Odin USB CDC-ACM serial shell and print its output.

Usage: serial_cmd.py "cmd1; cmd2" [timeout_seconds]
"""
import glob
import os
import re
import select
import sys
import termios
import time

ANSI_RE = re.compile(rb'\x1b\][^\x07\x1b]*(?:\x07|\x1b\\\\)|\x1b\[[0-9;?]*[A-Za-z]')


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else 'uname -a'
    timeout = float(sys.argv[2]) if len(sys.argv) > 2 else 15.0
    devs = sorted(glob.glob('/dev/cu.usbmodem*'))
    if not devs:
        print('no serial device', file=sys.stderr)
        return 1
    dev = devs[0]
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
    except Exception as e:
        print('termios:', e, file=sys.stderr)
    # Let the remote shell settle, then drain any pending output.
    time.sleep(0.3)
    while True:
        r, _, _ = select.select([fd], [], [], 0.15)
        if not r:
            break
        try:
            if not os.read(fd, 65536):
                break
        except OSError:
            break
    marker = 'ODIN_CMD_%d' % (int(time.time() * 1000) % 100000000)
    line = f"echo {marker}_BEGIN; {cmd}; echo {marker}_END\n"
    os.write(fd, line.encode())
    buf = bytearray()
    end = time.time() + timeout
    begin_re = re.compile(rb'(?m)^' + marker.encode() + rb'_BEGIN\r?$')
    end_re = re.compile(rb'(?m)^' + marker.encode() + rb'_END\r?$')
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                data = os.read(fd, 65536)
            except OSError:
                continue
            if data:
                buf.extend(data)
                if end_re.search(buf):
                    break
    os.close(fd)
    text = bytes(buf).replace(b'\r', b'')
    bm = begin_re.search(text)
    em = end_re.search(text)
    if bm and em and em.start() > bm.start():
        text = text[bm.end():em.start()]
    text = ANSI_RE.sub(b'', text)
    lines = text.decode('utf-8', 'replace').split('\n')
    # Trim blank lines and the prompt echo remnant.
    while lines and lines[0].strip() == '':
        lines.pop(0)
    while lines and lines[-1].strip() == '':
        lines.pop()
    print('\n'.join(lines))
    return 0


if __name__ == '__main__':
    sys.exit(main())

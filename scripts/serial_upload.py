#!/usr/bin/env python3
"""Upload a small local file to the Odin serial shell via gzip+base64 heredoc."""
import base64
import gzip
import glob
import os
import re
import select
import sys
import termios
import time

ANSI_RE = re.compile(rb'\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b\[[0-9;?]*[A-Za-z]')


def main():
    if len(sys.argv) not in (3, 4):
        print('usage: serial_upload.py LOCAL_FILE REMOTE_PATH [timeout_seconds]', file=sys.stderr)
        return 2
    local_path, remote_path = sys.argv[1], sys.argv[2]
    timeout = float(sys.argv[3]) if len(sys.argv) == 4 else 120.0
    data = open(local_path, 'rb').read()
    gz = gzip.compress(data, 9)
    b64 = base64.b64encode(gz).decode('ascii')
    lines = [b64[i:i + 76] for i in range(0, len(b64), 76)]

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

    time.sleep(0.2)
    while True:
        r, _, _ = select.select([fd], [], [], 0.1)
        if not r:
            break
        try:
            if not os.read(fd, 65536):
                break
        except OSError:
            break

    marker = 'ODIN_UP_%d' % (int(time.time() * 1000) % 100000000)
    tag = marker + '_EOF'
    script = []
    script.append('stty -echo 2>/dev/null || true')
    # Use a temporary file plus mv so a failed upload cannot clobber the destination.
    script.append("base64 -d <<'%s' | gzip -dc > %s.tmp && mv %s.tmp %s" % (tag, remote_path, remote_path, remote_path))
    script.extend(lines)
    script.append(tag)
    script.append('stty echo 2>/dev/null || true')
    script.append('echo %s_BEGIN; ls -l %s; wc -c %s; echo %s_END' % (marker, remote_path, remote_path, marker))
    payload = ('\n'.join(script) + '\n').encode('ascii')
    # Send in chunks to avoid overrunning tty input buffering.
    for i in range(0, len(payload), 512):
        chunk = payload[i:i + 512]
        while chunk:
            try:
                n = os.write(fd, chunk)
                chunk = chunk[n:]
            except BlockingIOError:
                select.select([], [fd], [], 1.0)
        time.sleep(0.002)
    buf = bytearray()
    end_re = re.compile(rb'(?m)^' + marker.encode() + rb'_END\r?$')
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if not r:
            continue
        try:
            chunk = os.read(fd, 65536)
        except OSError:
            continue
        if chunk:
            buf.extend(chunk)
            if end_re.search(buf):
                break
    os.close(fd)
    text = ANSI_RE.sub(b'', bytes(buf).replace(b'\r', b''))
    print(text.decode('utf-8', 'replace')[-2000:])
    return 0


if __name__ == '__main__':
    sys.exit(main())

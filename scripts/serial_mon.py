#!/usr/bin/env python3
"""Send a command to the USB serial shell and stream all output to a file."""
import glob
import os
import select
import sys
import termios
import time


def main():
    if len(sys.argv) < 2:
        print("usage: serial_mon.py <cmd> [duration] [outfile]", file=sys.stderr)
        return 2
    cmd = sys.argv[1]
    duration = float(sys.argv[2]) if len(sys.argv) > 2 else 60.0
    outpath = sys.argv[3] if len(sys.argv) > 3 else "out/logs/serial-mon.log"
    devs = sorted(glob.glob("/dev/cu.usbmodem*"))
    if not devs:
        print("no serial device", file=sys.stderr)
        return 1
    fd = os.open(devs[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
    except Exception as e:
        print("termios:", e, file=sys.stderr)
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
    os.write(fd, (cmd + "\n").encode())
    end = time.time() + duration
    with open(outpath, "wb", buffering=0) as out:
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.2)
            if not r:
                continue
            try:
                data = os.read(fd, 65536)
            except OSError:
                continue
            if data:
                out.write(data)
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
    os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())

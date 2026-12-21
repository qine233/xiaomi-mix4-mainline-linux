#!/usr/bin/env python3
"""Capture USB CDC-ACM serial output from Odin onto the host."""
import glob
import os
import select
import sys
import termios
import time

def main():
    duration = float(sys.argv[1]) if len(sys.argv) > 1 else 50.0
    outpath = sys.argv[2] if len(sys.argv) > 2 else 'out/logs/usb-serial.log'
    end = time.time() + duration
    fd = None
    devname = None
    opened_at = 0.0
    sent_stage = 0
    out = open(outpath, 'wb', buffering=0)
    print(f'[serial] watching for {duration}s -> {outpath}', flush=True)
    while time.time() < end:
        if fd is None:
            devs = sorted(glob.glob('/dev/cu.usbmodem*') + glob.glob('/dev/tty.usbmodem*'))
            if devs:
                devname = devs[0]
                try:
                    fd = os.open(devname, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                    try:
                        attrs = termios.tcgetattr(fd)
                        attrs[0] = 0
                        attrs[1] = 0
                        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
                        attrs[3] = 0
                        termios.tcsetattr(fd, termios.TCSANOW, attrs)
                    except Exception as e:
                        print('[serial] termios:', e, flush=True)
                    opened_at = time.time()
                    sent_stage = 0
                    print(f'[serial] opened {devname}', flush=True)
                    out.write(f'\n=== opened {devname} at {time.strftime("%H:%M:%S")} ===\n'.encode())
                except OSError as e:
                    print('[serial] open failed:', e, flush=True)
                    fd = None
                    time.sleep(0.2)
                    continue
            else:
                time.sleep(0.1)
                continue
        # service the opened port
        try:
            age = time.time() - opened_at
            if age > 0.8 and sent_stage < 1:
                os.write(fd, b'\n')
                sent_stage = 1
            elif age > 2.0 and sent_stage < 2:
                os.write(fd, b'dmesg\n')
                sent_stage = 2
            elif age > 6.0 and sent_stage < 3:
                os.write(fd, b'\ncat /proc/meminfo\nls -l /dev/sd*\n')
                sent_stage = 3
            r, _, _ = select.select([fd], [], [], 0.2)
            if r:
                data = os.read(fd, 65536)
                if data:
                    out.write(data)
                    out.flush()
        except OSError:
            print(f'[serial] closed {devname}', flush=True)
            try:
                os.close(fd)
            except OSError:
                pass
            fd = None
            time.sleep(0.2)
    if fd is not None:
        os.close(fd)
    out.close()
    print('[serial] done', flush=True)

if __name__ == '__main__':
    main()

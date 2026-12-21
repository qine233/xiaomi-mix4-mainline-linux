#!/usr/bin/env python3
"""Print Linux input events from a device node (default /dev/input/event0)."""
import os
import struct
import sys
import time

path = "/dev/input/event0"
want_ts = False
for arg in sys.argv[1:]:
    if arg == "--ts":
        want_ts = True
    else:
        path = arg

fmt = struct.Struct("<qqHHi")
fd = os.open(path, os.O_RDONLY)
names = {0: "SYN", 1: "KEY", 2: "REL", 3: "ABS", 4: "MSC"}
abs_codes = {
    0: "ABS_X", 1: "ABS_Y",
    47: "SLOT", 48: "MT_TOUCH_MAJOR", 49: "MT_TOUCH_MINOR",
    50: "MT_WIDTH_MAJOR", 51: "MT_WIDTH_MINOR", 52: "MT_ORIENTATION",
    53: "MT_POSITION_X", 54: "MT_POSITION_Y", 57: "TRACKING_ID",
    58: "MT_PRESSURE",
}
key_codes = {330: "BTN_TOUCH"}
syn_codes = {0: "SYN_REPORT", 1: "SYN_CONFIG", 2: "SYN_MT_REPORT", 3: "SYN_DROPPED"}
t0 = time.monotonic()
prefix = ""
try:
    while True:
        data = os.read(fd, fmt.size)
        if len(data) < fmt.size:
            break
        sec, usec, etype, code, value = fmt.unpack(data)
        if want_ts:
            prefix = "%.6f " % (sec + usec / 1000000.0)
        if etype == 0:
            print("%s%-3s %s=%d" % (prefix, names.get(etype, etype),
                                    syn_codes.get(code, code), value), flush=True)
        elif etype == 3:
            print("%sABS %s=%d" % (prefix, abs_codes.get(code, code), value), flush=True)
        elif etype == 1:
            print("%sKEY %s=%d" % (prefix, key_codes.get(code, code), value), flush=True)
except KeyboardInterrupt:
    pass
finally:
    os.close(fd)

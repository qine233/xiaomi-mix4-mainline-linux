#!/usr/bin/env python3
"""Ensure Qualcomm MPSS UIM has a primary-gw-provisioning session active."""
import re
import subprocess
import sys
import time


def run_qmi(*args):
    p = subprocess.run(
        ["qmicli", "-d", "qrtr://0", *args],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        timeout=15,
    )
    return p.returncode, p.stdout, p.stderr


def parse_card_status(out):
    if re.search(r"Primary GW:\s+slot\s+'(\d+)',\s+application\s+'(\d+)'", out):
        return True, None
    cur_slot = None
    in_usim = False
    for line in out.splitlines():
        m = re.match(r"Slot \[(\d+)\]:", line.strip())
        if m:
            cur_slot = m.group(1)
            in_usim = False
            continue
        if "Application type:" in line and "usim" in line.lower():
            in_usim = True
            continue
        if in_usim and cur_slot:
            m = re.match(r"([0-9A-Fa-f]{2}(?::[0-9A-Fa-f]{2})+)$", line.strip())
            if m:
                return False, (cur_slot, m.group(1))
    return False, None


def main():
    for _ in range(30):
        try:
            rc, out, _ = run_qmi("--uim-get-card-status")
        except Exception:
            time.sleep(1)
            continue
        if rc == 0:
            active, candidate = parse_card_status(out)
            if active:
                return 0
            if candidate:
                slot, aid = candidate
                arg = (
                    f"session-type=primary-gw-provisioning,activate=yes,"
                    f"slot={slot},aid={aid}"
                )
                rc2, _, _ = run_qmi(f"--uim-change-provisioning-session={arg}")
                if rc2 == 0:
                    return 0
        time.sleep(1)
    return 0


if __name__ == "__main__":
    sys.exit(main())

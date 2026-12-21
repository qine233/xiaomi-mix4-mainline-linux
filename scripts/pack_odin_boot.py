#!/usr/bin/env python3
"""Pack a RAM-bootable Android boot v1 image for Odin ABL.

ABL takes the v1 kernel field as gzip(Image) immediately followed by the base
DTB, then applies the Odin dtbo overlay to the appended DTB.
"""
import argparse
import gzip
import subprocess
import sys
from pathlib import Path

MKBOOTIMG = Path('/Users/zhouzhou/.gemini/antigravity/scratch/unixnu-odin/Mu-Silicium/Resources/Scripts/mkbootimg.py')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', required=True, type=Path)
    ap.add_argument('--dtb', required=True, type=Path)
    ap.add_argument('--cmdline', default='console=tty0 console=ttyMSM0,115200n8 loglevel=7 ignore_loglevel androidboot.dtbo_idx=17')
    ap.add_argument('--output', required=True, type=Path)
    args = ap.parse_args()

    img = args.image.read_bytes()
    if img[:4] == b'\x1f\x8b\x08\x00':
        # Already compressed (e.g. Image.gz); keep stream but normalize header.
        gz_img = img
    else:
        gz_img = gzip.compress(img, compresslevel=6, mtime=0)
    dtb = args.dtb.read_bytes()
    if dtb[:4] != b'\xd0\x0d\xfe\xed':
        raise SystemExit(f'{args.dtb} is not an FDT blob')
    kfield = gz_img + dtb
    tmp = args.output.with_suffix('.gz-dtb')
    tmp.write_bytes(kfield)
    cmd = [
        sys.executable, str(MKBOOTIMG),
        '--kernel', str(tmp),
        '--cmdline', args.cmdline,
        '--base', '0',
        '--kernel_offset', '0x8000',
        '--tags_offset', '0x1e00000',
        '--pagesize', '4096',
        '--header_version', '1',
        '--output', str(args.output),
    ]
    subprocess.run(cmd, check=True)
    print(f'packed {args.output}: kernel field {len(kfield)} bytes '
          f'(gz {len(gz_img)} + dtb {len(dtb)}), file {args.output.stat().st_size} bytes')


if __name__ == '__main__':
    main()

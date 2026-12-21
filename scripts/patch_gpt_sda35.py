#!/usr/bin/env python3
"""Add partition 35 (win) to the stock GPT of /dev/block/sda without touching
any existing partition entry.

The stock Odin GPT (restored by EDL) has 64 entries with entry 33 (userdata)
as a zero-length placeholder and ~224.6 GiB free.  We add only entry 35 in the
same region the previous WoW install used (sectors 7292928..61844474,
4K sectors), named 'win', type 0700 (Microsoft basic data).

Inputs (dumped read-only from /dev/block/sda with 4096-byte sectors):
  .cache/sda_gpt_prim.bin  : sectors 0..3 (MBR, primary header, entries)
  .cache/sda_gpt_tail.bin  : sectors 61844473..61844479

Outputs:
  out/gpt_new_prim_entries.bin  : 8192 bytes for LBA 2
  out/gpt_new_prim_header.bin   : 4096 bytes for LBA 1
  out/gpt_new_backup_entries.bin: 8192 bytes for LBA 61844475
  out/gpt_new_backup_header.bin : 4096 bytes for LBA 61844479
"""
import struct
import uuid
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PRIM = (REPO / '.cache/sda_gpt_prim.bin').read_bytes()
TAIL = (REPO / '.cache/sda_gpt_tail.bin').read_bytes()
TAIL_BASE_LBA = 61844473

FIRST_LBA = 7292928
LAST_LBA = 61844474
TYPE_WIN = uuid.UUID('ebd0a0a2-b9e5-4433-87c0-68b6b72699c7').bytes_le
UNIQUE_WIN = uuid.UUID('7a4ec793-f839-427b-9695-54c8ae6be8dc').bytes_le


def parse_hdr(sec):
    vals = struct.unpack('<8sIIIIQQQQ16sQIII', sec[:92])
    keys = ['sig', 'rev', 'hs', 'crc', 'res', 'my', 'alt', 'first', 'last',
            'guid', 'pe_lba', 'nent', 'esz', 'pecrc']
    return dict(zip(keys, vals))


def set_crcs(sec, arr):
    h = bytearray(sec[:4096])
    nent = struct.unpack('<I', h[80:84])[0]
    esz = struct.unpack('<I', h[84:88])[0]
    hs = struct.unpack('<I', h[12:16])[0]
    assert len(arr) == nent * esz
    h[88:92] = struct.pack('<I', zlib.crc32(arr) & 0xffffffff)
    hh = bytearray(h[:hs])
    hh[16:20] = b'\0\0\0\0'
    h[16:20] = struct.pack('<I', zlib.crc32(hh) & 0xffffffff)
    return bytes(h)


def main():
    prim_mbr = bytearray(PRIM[:4096])
    prim_hdr = PRIM[4096:8192]
    prim_arr = bytearray(PRIM[8192:16384])
    ph = parse_hdr(prim_hdr)
    assert ph['sig'] == b'EFI PART' and ph['pe_lba'] == 2
    assert ph['nent'] == 64 and ph['esz'] == 128

    # Locate backup header and entries in the tail dump.
    back_hdr = None
    back_lba = None
    for i in range(0, len(TAIL), 4096):
        if TAIL[i:i + 8] == b'EFI PART':
            back_hdr = TAIL[i:i + 4096]
            back_lba = TAIL_BASE_LBA + i // 4096
            break
    assert back_hdr is not None
    bh = parse_hdr(back_hdr)
    back_arr_off = bh['pe_lba'] * 4096 - TAIL_BASE_LBA * 4096
    back_arr = bytearray(TAIL[back_arr_off:back_arr_off + 8192])
    assert len(back_arr) == 8192
    assert bytes(prim_arr) == bytes(back_arr), 'primary/backup entry arrays differ'

    # Build entry 35 (index 34).
    ent = bytearray(128)
    ent[0:16] = TYPE_WIN
    ent[16:32] = UNIQUE_WIN
    ent[32:40] = struct.pack('<Q', FIRST_LBA)
    ent[40:48] = struct.pack('<Q', LAST_LBA)
    ent[48:56] = struct.pack('<Q', 0)
    name = 'win'.encode('utf-16-le')
    ent[56:56 + len(name)] = name
    prim_arr[34 * 128:35 * 128] = ent
    back_arr[34 * 128:35 * 128] = ent

    new_prim_hdr = set_crcs(prim_hdr, prim_arr)
    new_back_hdr = set_crcs(back_hdr, back_arr)

    out = REPO / 'out'
    (out / 'gpt_new_prim_entries.bin').write_bytes(prim_arr)
    (out / 'gpt_new_prim_header.bin').write_bytes(new_prim_hdr)
    (out / 'gpt_new_backup_entries.bin').write_bytes(back_arr)
    (out / 'gpt_new_backup_header.bin').write_bytes(new_back_hdr)
    print(f'primary entries crc={zlib.crc32(prim_arr)&0xffffffff:#x} '
          f'header crc={struct.unpack("<I", new_prim_hdr[16:20])[0]:#x}')
    print(f'backup entries crc={zlib.crc32(back_arr)&0xffffffff:#x} '
          f'header crc={struct.unpack("<I", new_back_hdr[16:20])[0]:#x}')
    print(f'backup header written for LBA {back_lba}, entries for LBA {bh["pe_lba"]}')


if __name__ == '__main__':
    main()

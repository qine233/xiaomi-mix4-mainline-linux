#!/usr/bin/env python3
"""Give a mainline Odin DTB the symbol table stock ABL wants for its dtbo overlay.

Xiaomi's ABL always applies the board dtbo (dtbo_a, selected by androidboot.dtbo_idx)
to any base DTB appended to a v1 boot image. The Odin overlay (entry 17) carries 123
fragments whose targets are resolved through /__symbols__ in the base tree by name.

Our mainline DTB has none of those vendor labels. Rather than letting ABL fail with
"Dtb overlay failed" (or letting vendor fragments mutate real mainline nodes), this
script appends a harmless placeholder subtree and a /__symbols__ table that maps every
label the overlay needs to a placeholder node with a fresh phandle. The overlay then
applies cleanly into /__odin_dtbo_placeholder__ and mainline nodes stay untouched.

Usage: make_abl_dtb.py <input.dtb> <dtbo.img or overlay.dtbo> <output.dtb> [--dtbo-index N]
"""
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

DTC = '/opt/homebrew/bin/dtc'
FDT_MAGIC = b'\xd0\x0d\xfe\xed'


def extract_overlays(dtbo_path: Path, index: int) -> list[bytes]:
    """Return the selected overlay (index >= 0) or every entry (index == -1)."""
    data = dtbo_path.read_bytes()
    if data[:4] == FDT_MAGIC:
        return [data]
    magic, total, hdrsz, entsz, entcnt, entoff, pagesz, ver = struct.unpack_from('>8I', data, 0)
    if magic != 0xd7b7ab1e:
        raise SystemExit(f'not an FDT or dtbo table: {dtbo_path}')
    if index == -1:
        indices = range(entcnt)
    else:
        if index >= entcnt:
            raise SystemExit(f'dtbo index {index} out of range ({entcnt} entries)')
        indices = [index]
    blobs = []
    for i in indices:
        dtsize, dtoff = struct.unpack_from('>2I', data, entoff + i * entsz)
        blob = data[dtoff:dtoff + dtsize]
        if blob[:4] == FDT_MAGIC:
            blobs.append(blob)
    if not blobs:
        raise SystemExit(f'dtbo entry {index} is not an FDT')
    return blobs


def fixup_labels(overlay: bytes) -> list[str]:
    """Parse root-level /__fixups__ property names from an FDT blob."""
    totalsize, off_struct, off_strings = struct.unpack_from('>3I', overlay, 4)
    strings = overlay[off_strings:totalsize]
    def cstr(off):
        end = strings.find(b'\0', off)
        return strings[off:end].decode('latin1')
    pos = off_struct
    depth = 0
    node_stack = []
    labels = []
    while pos + 4 <= totalsize:
        tok, = struct.unpack_from('>I', overlay, pos)
        pos += 4
        if tok == 1:
            name_end = overlay.find(b'\0', pos)
            node_stack.append(overlay[pos:name_end].decode('latin1'))
            pos = (name_end + 1 + 3) & ~3
            depth += 1
        elif tok == 2:
            node_stack.pop()
            depth -= 1
        elif tok == 3:
            ln, noff = struct.unpack_from('>II', overlay, pos)
            pos += 8
            if depth == 2 and node_stack and node_stack[-1] == '__fixups__':
                labels.append(cstr(noff))
            pos = (pos + ln + 3) & ~3
        elif tok == 4:
            continue
        elif tok == 9:
            break
        else:
            raise SystemExit(f'bad FDT token {tok} at {pos}')
    return sorted(set(labels))


def main():
    args = sys.argv[1:]
    index = 17
    if '--dtbo-index' in args:
        i = args.index('--dtbo-index')
        index = int(args[i + 1], 0)
        del args[i:i + 2]
    if len(args) != 3:
        raise SystemExit(__doc__)
    src, overlay_src, dst = map(Path, args)
    overlays = extract_overlays(overlay_src, index)
    labels = sorted(set().union(*(fixup_labels(o) for o in overlays)))
    if not labels:
        raise SystemExit('overlay has no /__fixups__ labels')
    with tempfile.TemporaryDirectory() as td:
        dts = Path(td) / 'base.dts'
        subprocess.run([DTC, '-q', '-I', 'dtb', '-O', 'dts', '-o', str(dts), str(src)], check=True)
        text = dts.read_text()
        phandles = [int(x, 16) for x in re.findall(r'phandle = <0x([0-9a-fA-F]+)>', text)]
        phandles += [int(x, 16) for x in re.findall(r'linux,phandle = <0x([0-9a-fA-F]+)>', text)]
        nxt = (max(phandles) if phandles else 0) + 1
        if 'odin_dtbo_placeholder' in text or '__symbols__' in text:
            raise SystemExit('input DTB already has placeholder symbols')
        syms = []
        nodes = []
        for i, label in enumerate(labels):
            node = f'node_{i}'
            ph = nxt + i
            syms.append(f'\t\t{label} = "/__odin_dtbo_placeholder__/{node}";')
            nodes.append(f'\t\t{node} {{\n\t\t\tphandle = <0x{ph:x}>;\n\t\t}};')
        block = (
            '\n\t__symbols__ {\n' + '\n'.join(syms) +
            '\n\t};\n\n\t__odin_dtbo_placeholder__ {\n\t\t#address-cells = <2>;\n\t\t#size-cells = <2>;\n' +
            '\n'.join(nodes) + '\n\t};\n'
        )
        idx = text.rstrip().rfind('};')
        text = text[:idx] + block + '};\n'
        merged_dts = Path(td) / 'merged.dts'
        merged_dts.write_text(text)
        subprocess.run([DTC, '-q', '-I', 'dts', '-O', 'dtb', '-o', str(dst), str(merged_dts)], check=True)
    print(f'make_abl_dtb: {dst} ({dst.stat().st_size} bytes), {len(labels)} placeholder symbols '
          f'for dtbo {"all entries" if index == -1 else f"entry {index}"}')


if __name__ == '__main__':
    main()

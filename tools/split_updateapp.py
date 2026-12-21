#!/usr/bin/env python3
"""Extract partition images from a Huawei UPDATE.APP. Pure Python, no deps.

UPDATE.APP is a concatenation of entries. Each entry:
  magic   : 4 bytes 0x55AA5AA5 (little-endian a5 5a aa 55)
  hdrlen  : u32  (total header length)
  ...     : version/flags
  blklen  : u32  (payload size)           @ offset 16
  type    : 16 bytes partition name       @ offset 24
  ...     : date/time/crc
  payload : blklen bytes, 4-byte aligned after header
We pull the partition name and dump payload as <NAME>.img.
"""
import os, sys, struct

MAGIC = b"\xa5\x5a\xaa\x55"


def extract(app_path, outdir, only=None):
    only = set(x.upper() for x in only) if only else None
    os.makedirs(outdir, exist_ok=True)
    got = []
    with open(app_path, "rb") as f:
        while True:
            # scan to next magic (entries are 4-byte aligned, padded with 0)
            pos = f.tell()
            chunk = f.read(4)
            if len(chunk) < 4:
                break
            if chunk != MAGIC:
                # realign: step back 3 and advance 1 until magic or EOF
                f.seek(pos + 1)
                continue
            hdr = chunk + f.read(94 - 4)  # standard header is 98 bytes incl magic
            if len(hdr) < 98:
                break
            hdrlen = struct.unpack_from("<I", hdr, 4)[0]
            blklen = struct.unpack_from("<I", hdr, 16)[0]
            name = hdr[24:24+16].split(b"\0")[0].decode("latin1", "ignore").strip()
            # header may be longer than 98; seek to end of declared header
            f.seek(pos + hdrlen)
            data = f.read(blklen)
            # pad to 4-byte boundary
            rem = (4 - (blklen % 4)) % 4
            f.read(rem)
            if not name:
                continue
            if only and name.upper() not in only:
                continue
            safe = "".join(c for c in name if c.isalnum() or c in "._-")
            out = os.path.join(outdir, safe + ".img")
            with open(out, "wb") as o:
                o.write(data)
            got.append((name, blklen, out))
            print(f"  {name:16s} {blklen:>12,} B -> {os.path.basename(out)}")
    if not got:
        print("no entries found (wrong file or lz4-wrapped UPDATE.APP?)", file=sys.stderr)
    return got


if __name__ == "__main__":
    if len(sys.argv) < 3:
        print("usage: split_updateapp.py UPDATE.APP OUTDIR [ONLY_NAME ...]")
        print("  e.g. split_updateapp.py UPDATE.APP out KERNEL RAMDISK RECOVERY_RAMDISK")
        sys.exit(1)
    extract(sys.argv[1], sys.argv[2], sys.argv[3:] or None)

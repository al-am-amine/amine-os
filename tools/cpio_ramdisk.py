#!/usr/bin/env python3
"""Pack/unpack an Android ramdisk (newc cpio, optionally gzip). Pure Python.

Supports raw cpio and gzip-wrapped cpio (the common Huawei/EMUI case).
lz4-wrapped ramdisks are detected and reported (need the `lz4` tool); we do
not silently mishandle them.

  unpack RAMDISK.img  DIR
  pack   DIR  RAMDISK.new  [--gzip]
Self-test: `python3 cpio_ramdisk.py selftest`.
"""
import os, sys, io, gzip, struct, stat as statmod

NEWC = b"070701"
TRAILER = "TRAILER!!!"


def _detect(data):
    if data[:2] == b"\x1f\x8b":
        return "gzip"
    if data[:4] == b"\x02\x21\x4c\x18":
        return "lz4"
    if data[:6] == NEWC:
        return "cpio"
    return "unknown"


def unpack(img, outdir):
    data = open(img, "rb").read()
    kind = _detect(data)
    if kind == "gzip":
        data = gzip.decompress(data)
    elif kind == "lz4":
        raise SystemExit("ramdisk is lz4-compressed: decompress with `lz4 -d` first")
    elif kind != "cpio":
        raise SystemExit(f"unrecognized ramdisk format ({data[:4]!r})")
    os.makedirs(outdir, exist_ok=True)
    manifest = []
    i = 0
    while i < len(data):
        if data[i:i+6] != NEWC:
            break
        f = [int(data[i+6+j*8:i+6+j*8+8], 16) for j in range(13)]
        (ino, mode, uid, gid, nlink, mtime, fsize, dmaj, dmin,
         rmaj, rmin, nsize, chk) = f
        name = data[i+110:i+110+nsize-1].decode("latin1")
        hdr = 110 + nsize
        hdr += (-hdr) % 4
        body = data[i+hdr:i+hdr+fsize]
        step = hdr + fsize
        step += (-step) % 4
        i += step
        if name == TRAILER:
            break
        manifest.append(f"{mode:o} {uid} {gid} {name}")
        # path-traversal guard: a hostile ramdisk must not escape outdir.
        if name in (".", "") or name.startswith("/") or name.startswith("\\") \
           or (len(name) > 1 and name[1] == ":") \
           or any(p in ("..",) for p in name.replace("\\", "/").split("/")):
            raise SystemExit(f"unsafe cpio entry name, refusing: {name!r}")
        base = os.path.realpath(outdir)
        path = os.path.realpath(os.path.join(base, name))
        if path != base and not path.startswith(base + os.sep):
            raise SystemExit(f"cpio entry escapes outdir, refusing: {name!r}")
        if os.path.islink(path):  # never write through a pre-existing symlink
            raise SystemExit(f"refusing to write through existing symlink: {path}")
        if statmod.S_ISDIR(mode):
            os.makedirs(path, exist_ok=True)
        elif statmod.S_ISLNK(mode):
            manifest[-1] += " -> " + body.decode("latin1")
        else:
            os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
            with open(path, "wb") as o:
                o.write(body)
    open(os.path.join(outdir, ".cpio_manifest"), "w").write("\n".join(manifest) + "\n")
    print(f"unpacked {len(manifest)} entries ({kind}) -> {outdir}")
    return manifest


def _ent(name, mode, body=b"", ino=0):
    out = io.BytesIO()
    nm = name.encode("latin1") + b"\0"
    fields = [ino, mode, 0, 0, 1, 0, len(body), 0, 0, 0, 0, len(nm), 0]
    out.write(NEWC)
    for v in fields:
        out.write(b"%08X" % (v & 0xFFFFFFFF))
    out.write(nm)
    while out.tell() % 4:
        out.write(b"\0")
    out.write(body)
    while out.tell() % 4:
        out.write(b"\0")
    return out.getvalue()


def pack(srcdir, out, use_gzip=True):
    buf = io.BytesIO()
    ino = 300000
    entries = []
    for root, dirs, files in os.walk(srcdir):
        for d in sorted(dirs):
            p = os.path.join(root, d)
            rel = os.path.relpath(p, srcdir).replace("\\", "/")
            entries.append((rel, statmod.S_IFDIR | 0o755, b""))
        for fn in sorted(files):
            if fn == ".cpio_manifest":
                continue
            p = os.path.join(root, fn)
            rel = os.path.relpath(p, srcdir).replace("\\", "/")
            with open(p, "rb") as fh:
                body = fh.read()
            _exe = (rel in ("init",) or rel.endswith(".sh")
                    or os.path.basename(rel).startswith("alm-")
                    or rel.replace("\\", "/").startswith("system/bin/"))  # adbd, linker64
            mode = statmod.S_IFREG | (0o755 if _exe else 0o644)
            entries.append((rel, mode, body))
    for rel, mode, body in entries:
        buf.write(_ent(rel, mode, body, ino)); ino += 1
    buf.write(_ent(TRAILER, 0, b"", 0))
    raw = buf.getvalue()
    if use_gzip:
        g = io.BytesIO()
        with gzip.GzipFile(fileobj=g, mode="wb", mtime=0) as gz:
            gz.write(raw)
        raw = g.getvalue()
    with open(out, "wb") as o:
        o.write(raw)
    print(f"packed {len(entries)} entries -> {out} ({'gzip' if use_gzip else 'raw'}, {len(raw):,} B)")


def selftest():
    import tempfile, shutil
    t = tempfile.mkdtemp()
    try:
        src = os.path.join(t, "rd"); os.makedirs(os.path.join(src, "sbin"))
        open(os.path.join(src, "init"), "wb").write(b"#!/init\n")
        open(os.path.join(src, "sbin", "amine.sh"), "wb").write(b"echo amine\n")
        img = os.path.join(t, "rd.img"); pack(src, img, True)
        d = os.path.join(t, "u"); unpack(img, d)
        assert open(os.path.join(d, "init"), "rb").read() == b"#!/init\n"
        assert open(os.path.join(d, "sbin", "amine.sh"), "rb").read() == b"echo amine\n"
        print("selftest PASSED")
    finally:
        shutil.rmtree(t, ignore_errors=True)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("usage: cpio_ramdisk.py unpack IMG DIR | pack DIR OUT [--gzip|--raw] | selftest")
        sys.exit(1)
    cmd = sys.argv[1]
    if cmd == "unpack":
        unpack(sys.argv[2], sys.argv[3])
    elif cmd == "pack":
        pack(sys.argv[2], sys.argv[3], "--raw" not in sys.argv)
    elif cmd == "selftest":
        selftest()

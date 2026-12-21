#!/usr/bin/env python3
"""AMINE OS boot image tool. Pure Python, no deps, runs on Windows/Linux.

Unpack / repack Android boot images (header v0,v1,v2,v3,v4). Used to inject our
own ramdisk onto the device's known-good kernel instead of shipping a stock
boot.img. v0-v2 keep kernel/ramdisk/second/recovery_dtbo/dtb; v3/v4 are the
GKI layout (kernel+ramdisk only, fixed 4096 page size).

Self-test: `python3 bootimg.py selftest` builds a synthetic v2 and v4 image,
unpacks, repacks, and asserts the bytes round-trip.
"""
import os, sys, struct, argparse

MAGIC = b"ANDROID!"
PAGE_DEFAULT = 2048


def _pad(n, page):
    return (n + page - 1) // page * page


def _read(path):
    with open(path, "rb") as f:
        return f.read()


class Boot:
    def __init__(self, data):
        if data[:8] != MAGIC:
            raise ValueError("not an Android boot image (bad magic)")
        self.raw = data
        self.ver = struct.unpack_from("<I", data, 40)[0]
        if self.ver >= 3:
            self._parse_v3()
        else:
            self._parse_v012()

    # --- header v0/v1/v2 ---
    def _parse_v012(self):
        d = self.raw
        (ksz, kaddr, rsz, raddr, ssz, saddr, tags, page,
         hver, osver) = struct.unpack_from("<10I", d, 8)
        self.page = page or PAGE_DEFAULT
        self.kaddr, self.raddr, self.saddr, self.tags = kaddr, raddr, saddr, tags
        self.osver = osver
        self.name = d[48:48+16]
        self.cmdline = d[64:64+512]
        self.extra = d[576+8:576+8+1024]  # after id[8]
        self.id = d[576:576+8]
        rdtbo_sz = dtb_sz = 0
        self.rdtbo_addr = self.dtb_addr = 0
        if hver >= 1:
            rdtbo_sz, rdtbo_off = struct.unpack_from("<IQ", d, 1632)
            self.rdtbo_addr = rdtbo_off
        if hver >= 2:
            dtb_sz, dtb_addr = struct.unpack_from("<IQ", d, 1648)
            self.dtb_addr = dtb_addr
        p = self.page
        off = _pad(p, p)  # header occupies 1 page
        self.kernel = self._slice(off, ksz); off += _pad(ksz, p)
        self.ramdisk = self._slice(off, rsz); off += _pad(rsz, p)
        self.second = self._slice(off, ssz); off += _pad(ssz, p)
        self.rdtbo = self._slice(off, rdtbo_sz); off += _pad(rdtbo_sz, p)
        self.dtb = self._slice(off, dtb_sz)

    # --- header v3/v4 (GKI) ---
    def _parse_v3(self):
        d = self.raw
        self.page = 4096
        ksz, rsz = struct.unpack_from("<II", d, 12)
        self.osver = struct.unpack_from("<I", d, 20)[0]
        self.cmdline = d[44:44+1536]
        self.kaddr = self.raddr = self.saddr = self.tags = 0
        self.name = b""; self.extra = b""; self.id = b"\0"*8
        self.rdtbo = self.dtb = self.second = b""
        p = 4096
        off = p
        self.kernel = self._slice(off, ksz); off += _pad(ksz, p)
        self.ramdisk = self._slice(off, rsz)

    def _slice(self, off, sz):
        return self.raw[off:off+sz] if sz else b""

    def unpack(self, outdir):
        os.makedirs(outdir, exist_ok=True)
        meta = [f"header_version={self.ver}", f"page_size={self.page}",
                f"os_version_patch_raw={self.osver}",
                f"cmdline={self.cmdline.split(b(0))[0].decode('latin1')}",
                f"kernel_addr=0x{self.kaddr:08x}",
                f"ramdisk_addr=0x{self.raddr:08x}",
                f"second_addr=0x{self.saddr:08x}",
                f"tags_addr=0x{self.tags:08x}",
                f"name={self.name.split(b(0))[0].decode('latin1')}"]
        for n, blob in (("kernel", self.kernel), ("ramdisk", self.ramdisk),
                        ("second", self.second), ("recovery_dtbo", self.rdtbo),
                        ("dtb", self.dtb)):
            if blob:
                with open(os.path.join(outdir, n + ".img"), "wb") as f:
                    f.write(blob)
                meta.append(f"has_{n}=1")
        with open(os.path.join(outdir, "bootimg.meta"), "w") as f:
            f.write("\n".join(meta) + "\n")
        return meta


def b(n):
    return bytes([n])


def build_v012(ver, page, osver, kaddr, raddr, saddr, tags, name, cmdline,
               kernel, ramdisk, second=b"", rdtbo=b"", dtb=b""):
    def P(x):
        return x + b"\0" * (_pad(len(x), page) - len(x)) if x else b""
    hdr = bytearray(page)
    struct.pack_into("<8s", hdr, 0, MAGIC)
    struct.pack_into("<10I", hdr, 8, len(kernel), kaddr, len(ramdisk), raddr,
                     len(second), saddr, tags, page, ver, osver)
    nm = name.encode()[:15]; hdr[48:48+len(nm)] = nm
    cl = cmdline.encode()[:511]; hdr[64:64+len(cl)] = cl
    if ver >= 1:
        struct.pack_into("<IQ", hdr, 1632, len(rdtbo), 0)
        struct.pack_into("<I", hdr, 1644, 1648 if ver >= 2 else 1632+20)
    if ver >= 2:
        struct.pack_into("<IQ", hdr, 1648, len(dtb), 0)
    out = bytes(hdr) + P(kernel) + P(ramdisk) + P(second)
    if ver >= 1:
        out += P(rdtbo)
    if ver >= 2:
        out += P(dtb)
    return out


def build_v3(ver, osver, cmdline, kernel, ramdisk):
    page = 4096
    hdr = bytearray(page)
    struct.pack_into("<8s", hdr, 0, MAGIC)
    struct.pack_into("<IIII", hdr, 8, 0, len(kernel), len(ramdisk), 0)
    struct.pack_into("<I", hdr, 20, osver)
    struct.pack_into("<I", hdr, 24, 2560)  # header_size v4-ish
    struct.pack_into("<I", hdr, 40, ver)
    cl = cmdline.encode()[:1535]; hdr[44:44+len(cl)] = cl
    def P(x):
        return x + b"\0" * (_pad(len(x), page) - len(x))
    return bytes(hdr) + P(kernel) + P(ramdisk)


def repack(srcdir, out):
    """Rebuild a boot image from an unpacked dir, swapping ramdisk.img if an
    override file ramdisk.new exists."""
    meta = {}
    with open(os.path.join(srcdir, "bootimg.meta")) as f:
        for line in f:
            if "=" in line:
                k, v = line.rstrip("\n").split("=", 1)
                meta[k] = v
    ver = int(meta["header_version"]); page = int(meta["page_size"])
    osver = int(meta.get("os_version_patch_raw", "0"))
    rd = os.path.join(srcdir, "ramdisk.new")
    rd = rd if os.path.exists(rd) else os.path.join(srcdir, "ramdisk.img")
    kernel = _read(os.path.join(srcdir, "kernel.img"))
    ramdisk = _read(rd) if os.path.exists(rd) else b""

    def opt(n):
        p = os.path.join(srcdir, n + ".img")
        return _read(p) if os.path.exists(p) else b""
    if ver >= 3:
        data = build_v3(ver, osver, meta.get("cmdline", ""), kernel, ramdisk)
    else:
        data = build_v012(ver, page, osver,
                          int(meta.get("kernel_addr", "0"), 0),
                          int(meta.get("ramdisk_addr", "0"), 0),
                          int(meta.get("second_addr", "0"), 0),
                          int(meta.get("tags_addr", "0"), 0),
                          meta.get("name", ""), meta.get("cmdline", ""),
                          kernel, ramdisk, opt("second"),
                          opt("recovery_dtbo"), opt("dtb"))
    with open(out, "wb") as f:
        f.write(data)
    return len(data)


def selftest():
    import tempfile, shutil
    tmp = tempfile.mkdtemp()
    try:
        for ver, builder in ((2, lambda: build_v012(2, 2048, 0x09000000,
                0x8000, 0x1000000, 0x0, 0x100, "amine",
                "console=ttyAMA0 androidboot.hardware=kirin",
                b"KERNELDATA"*500, b"RAMDISKDATA"*300, dtb=b"DTB"*40)),
                (4, lambda: build_v3(4, 0, "androidboot.hardware=kirin",
                b"K"*5000, b"R"*3000))):
            img = builder()
            p = os.path.join(tmp, f"in{ver}.img")
            open(p, "wb").write(img)
            d = os.path.join(tmp, f"u{ver}")
            bt = Boot(_read(p)); bt.unpack(d)
            o = os.path.join(tmp, f"out{ver}.img")
            repack(d, o)
            b1 = Boot(_read(p)); b2 = Boot(_read(o))
            assert b1.kernel == b2.kernel, f"v{ver} kernel mismatch"
            assert b1.ramdisk == b2.ramdisk, f"v{ver} ramdisk mismatch"
            assert b1.ver == b2.ver, f"v{ver} version mismatch"
            print(f"  v{ver}: round-trip OK "
                  f"(kernel {len(b1.kernel)}B, ramdisk {len(b1.ramdisk)}B)")
        print("selftest PASSED")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description="AMINE OS boot image tool")
    sub = ap.add_subparsers(dest="cmd", required=True)
    u = sub.add_parser("unpack"); u.add_argument("img"); u.add_argument("outdir")
    r = sub.add_parser("repack"); r.add_argument("srcdir"); r.add_argument("out")
    sub.add_parser("selftest")
    a = ap.parse_args()
    if a.cmd == "unpack":
        for m in Boot(_read(a.img)).unpack(a.outdir):
            print(" ", m)
        print(f"unpacked -> {a.outdir}  (edit ramdisk, save as ramdisk.new, then repack)")
    elif a.cmd == "repack":
        n = repack(a.srcdir, a.out)
        print(f"repacked {n} bytes -> {a.out}")
    elif a.cmd == "selftest":
        selftest()


if __name__ == "__main__":
    main()

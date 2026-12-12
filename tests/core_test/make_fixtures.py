import io, os, sys, tarfile, zlib, struct
w = sys.argv[1]
src = os.path.join(w, "src_tree")
os.makedirs(os.path.join(src, "mods", "m\u00f6d"), exist_ok=True)
open(os.path.join(src, "mods", "m\u00f6d", "readme.txt"), "w").write("hello")
open(os.path.join(src, "top.txt"), "w").write("top")
open(os.path.join(w, "bogus.zip"), "wb").write(b"this is not a zip")
t = tarfile.open(os.path.join(w, "evil.tar"), "w")
data = b"escaped"
ti = tarfile.TarInfo("../escaped.txt"); ti.size = len(data); t.addfile(ti, io.BytesIO(data))
ti = tarfile.TarInfo("ok.txt"); ti.size = 2; t.addfile(ti, io.BytesIO(b"ok"))
t.close()
# 8x8 PNG RGBA: left half transparent red, right half opaque blue
def chunk(k, d): return struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d) & 0xffffffff)
raw = b"".join(b"\0" + b"".join((b"\xff\0\0\0" if x < 4 else b"\0\0\xff\xff") for x in range(8)) for y in range(8))
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
open(os.path.join(w, "alpha.png"), "wb").write(png)

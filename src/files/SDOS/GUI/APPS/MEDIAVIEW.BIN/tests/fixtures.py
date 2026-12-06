"""Generate small local fixtures. Never download media."""
from pathlib import Path
import subprocess
import sys
import os
import shutil
import struct
import zlib
from PIL import Image, ImageOps

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
image = Image.new("RGB", (64, 48), (255, 0, 0))
image.save(out / "sample.PNG")
image.save(out / "sample.jpg", quality=95)
image.save(out / "progressive.jpeg", progressive=True)
image.convert("L").save(out / "gray.jpg")
image.convert("CMYK").save(out / "cmyk.jpg")
for orientation in range(1, 9):
    flags = Image.Exif(); flags[274] = orientation
    corners = image.copy()
    corners.paste((0, 255, 0), (32, 0, 64, 24))
    corners.paste((0, 0, 255), (0, 24, 32, 48))
    corners.paste((255, 255, 0), (32, 24, 64, 48))
    corners.save(out / f"orientation-{orientation}.jpg", exif=flags, quality=100, subsampling=0)
sample = Path(os.environ.get("MV_JPEG_SAMPLE", "research/media-samples/DSC_0001.JPG"))
if sample.is_file():
    shutil.copyfile(sample, out / "camera.jpg")
    with Image.open(sample) as photo:
        oriented = ImageOps.exif_transpose(photo)
        oriented.thumbnail((1920, 1080), Image.Resampling.NEAREST)
        oriented.convert("RGB").save(out / "camera-reference.ppm")
(out / "truncated.jpg").write_bytes((out / "sample.jpg").read_bytes()[:-10])
jpeg = bytearray((out / "sample.jpg").read_bytes())
sof = jpeg.index(b"\xff\xc0")
jpeg[sof + 4] = 12
(out / "unsupported.jpg").write_bytes(jpeg)
jpeg[sof + 4] = 8
jpeg[sof + 5:sof + 9] = b"\x7f\xff\x7f\xff"
(out / "dimension-limit.jpg").write_bytes(jpeg)
image.save(out / "sample.webp", lossless=True)
image.save(out / "lossy.webp", quality=90)
alpha = Image.new("RGBA", (32, 16), (0, 255, 0, 128))
alpha.save(out / "alpha.png")
alpha.save(out / "alpha.webp", lossless=True)
(out / "broken.webp").write_bytes(b"RIFF\x10\x00\x00\x00WEBPVP8L")
(out / "broken.png").write_bytes(b"not a PNG")
(out / "empty.jpg").write_bytes(b"")
(out / "truncated.mov").write_bytes(bytes.fromhex("000001006d6f6f76"))
for name, codec in [("sample.mov", "libx264"), ("sample.mp4", "libx264"),
                    ("unsupported.mov", "mjpeg")]:
    cmd = ["ffmpeg", "-v", "error", "-f", "lavfi", "-i",
           "testsrc2=size=64x48:rate=5", "-t", "1", "-an", "-c:v", codec]
    if codec == "libx264":
        cmd += ["-profile:v", "high", "-bf", "2", "-pix_fmt", "yuv420p"]
    cmd += ["-y", str(out / name)]
    subprocess.run(cmd, check=True, timeout=30)

for name, extra in [("quicktime-aac.mov", []), ("faststart.mov", ["-movflags", "+faststart"])]:
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=64x48:rate=5",
                    "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100", "-t", "1",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p", "-bf", "2", "-c:a", "aac",
                    *extra, "-y", str(out / name)], check=True, timeout=30)

def box(tag, payload, extended=False):
    return (struct.pack(">I4sQ", 1, tag, len(payload) + 16) if extended else
            struct.pack(">I4s", len(payload) + 8, tag)) + payload

def atoms(data):
    at = 0
    while at < len(data):
        size, tag = struct.unpack_from(">I4s", data, at)
        header = 8
        if size == 1:
            size, = struct.unpack_from(">Q", data, at + 8); header = 16
        if size == 0: size = len(data) - at
        assert header <= size <= len(data) - at
        yield tag, data[at + header:at + size]
        at += size

containers = {b"moov", b"trak", b"mdia", b"minf", b"stbl", b"edts", b"dinf"}
def rewrite(data, extended=False, co64=False):
    result = b""
    for tag, payload in atoms(data):
        if tag in containers:
            payload = rewrite(payload, extended, co64)
        elif tag == b"stco" and co64:
            count, = struct.unpack_from(">I", payload, 4)
            payload = payload[:8] + b"".join(struct.pack(">Q", struct.unpack_from(">I", payload, 8 + i*4)[0]) for i in range(count))
            tag = b"co64"
        result += box(tag, payload, extended)
    return result

data = (out / "quicktime-aac.mov").read_bytes()
top = list(atoms(data))
assert top[-1][0] == b"moov"  # Keeping moov last preserves absolute mdat offsets.
prefix = data[:-len(top[-1][1]) - 8]
moov = top[-1][1]
(out / "co64.mov").write_bytes(prefix + rewrite(box(b"moov", moov), co64=True))
(out / "extended.mov").write_bytes(prefix + rewrite(box(b"moov", moov), extended=True, co64=True))
(out / "large-moov.mov").write_bytes(prefix + box(b"moov", moov + box(b"free", bytes(9*1024*1024))))
cmov = box(b"cmov", box(b"dcom", b"zlib") + box(b"cmvd", struct.pack(">I", len(moov)) + zlib.compress(moov)))
(out / "compressed.mov").write_bytes(prefix + box(b"moov", cmov))
for name in ["sample.mov", "sample.mp4", "quicktime-aac.mov", "faststart.mov", "co64.mov", "extended.mov", "large-moov.mov"]:
    subprocess.run(["ffmpeg", "-v", "error", "-i", str(out / name), "-map", "0:v:0", "-f", "null", "-"], check=True, timeout=30)
print("PASS native FFmpeg validation of generated QuickTime variants")

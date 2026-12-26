"""Compare displayed palette colors, not fictional uniform-cube RGB values."""
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw

out = Path("research/media-jpeg")
reference = np.array(Image.open(out / "ffmpeg.ppm"), dtype=np.int16)
result = {}
steps = np.array([0, 95, 135, 175, 215, 255], dtype=np.float64)
ref_float = reference.astype(np.float64)
cube = steps[np.argmin(np.abs(ref_float[..., None] - steps), axis=-1)]
gray = np.clip(np.floor((ref_float.mean(axis=2) - 3) / 10), 0, 23) * 10 + 8
gray_cost = ((ref_float - gray[..., None]) ** 2).sum(axis=2)
cube_cost = ((ref_float - cube) ** 2).sum(axis=2)
ideal = np.where((gray_cost < cube_cost)[..., None], gray[..., None], cube)
for name in ("before", "after", "viewport"):
    ref = reference if name != "viewport" else np.array(Image.open(out / "ffmpeg-viewport.ppm"), dtype=np.int16)
    actual = np.array(Image.open(out / f"{name}.ppm"), dtype=np.int16)
    assert actual.shape == ref.shape
    error = actual.astype(np.float64) - ref
    result[name] = dict(mae=np.abs(error).mean(axis=(0, 1)).tolist(),
                        bias=error.mean(axis=(0, 1)).tolist(),
                        rmse=float(np.sqrt((error * error).mean())),
                        p95=float(np.percentile(np.abs(error), 95)))
print(json.dumps(result, indent=2))
(out / "color-metrics.json").write_text(json.dumps(result, indent=2) + "\n")
assert np.mean(result["after"]["mae"]) < np.mean(result["before"]["mae"]) * 0.65
assert result["after"]["rmse"] < 25
palette_error = ideal - ref_float
result["palette_floor"] = dict(rmse=float(np.sqrt((palette_error ** 2).mean())),
                               bias=palette_error.mean(axis=(0, 1)).tolist())
raw_path = out / "after.ppm.rgb.ppm"
if raw_path.exists():
    raw_error = np.array(Image.open(raw_path), dtype=np.float64) - ref_float
    result["before_quantization"] = dict(mae=np.abs(raw_error).mean(axis=(0, 1)).tolist(),
                                         bias=raw_error.mean(axis=(0, 1)).tolist())
    assert max(result["before_quantization"]["mae"]) < 3
assert result["after"]["rmse"] < result["palette_floor"]["rmse"] + 2
assert max(abs(np.array(result["after"]["bias"]) - np.array(result["palette_floor"]["bias"]))) < 2
print("PALETTE FLOOR / PRE-QUANTIZATION", json.dumps({k: v for k, v in result.items() if k not in ("before", "after", "viewport")}, indent=2))
(out / "color-metrics.json").write_text(json.dumps(result, indent=2) + "\n")
sheet = Image.new("RGB", (900, 478), "#202020")
draw = ImageDraw.Draw(sheet)
for x, name, label in ((0, "ffmpeg", "FFmpeg area reference"), (300, "before", "Before (actual palette)"), (600, "after", "After (actual palette)")):
    image = Image.open(out / f"{name}.ppm").convert("RGB")
    image.thumbnail((300, 450), Image.Resampling.LANCZOS)
    sheet.paste(image, (x, 28))
    draw.text((x + 8, 8), label, fill="white")
sheet.save(out / "comparison.png")
print("PASS real-photo color error and systematic color-bias regression bounds")

"""Independent GIF decoder oracle for native import verification (not runtime)."""
import json
from pathlib import Path
import struct
import sys

from PIL import Image, ImageDraw


def main():
    destination = Path(sys.argv[3])
    destination.mkdir(parents=True, exist_ok=True)
    cases = []
    for index, value in enumerate(sys.argv[1:3]):
        source = Path(value)
        with Image.open(source) as image:
            delays = []
            for frame in range(image.n_frames):
                image.seek(frame)
                rgba = image.convert("RGBA")
                pixels = bytearray(rgba.tobytes("raw", "BGRA"))
                for offset in range(0, len(pixels), 4):
                    alpha = pixels[offset + 3]
                    for channel in range(3):
                        pixels[offset + channel] = (pixels[offset + channel] * alpha + 127) // 255
                (destination / f"{index}-{frame}.bgra").write_bytes(pixels)
                delays.append(image.info.get("duration", 100))
            (destination / f"{index}-delays.bin").write_bytes(struct.pack(f"<{len(delays)}I", *delays))
            cases.append(dict(path=str(source), width=image.width, height=image.height,
                              frames=len(delays), delaysMs=delays))
    (destination / "reference.json").write_text(json.dumps(cases, ensure_ascii=False, indent=2), encoding="utf-8")


def preview(destination):
    destination = Path(destination)
    cases = json.loads((destination / "reference.json").read_text(encoding="utf-8"))
    sheet = Image.new("RGB", (768, 300), "#20242b")
    draw = ImageDraw.Draw(sheet)
    for case in range(2):
        for frame in range(6):
            x = case * 384 + (frame % 3) * 128
            y = 20 + (frame // 3) * 140
            for cy in range(0, 128, 16):
                for cx in range(0, 128, 16):
                    draw.rectangle((x+cx, y+cy, x+cx+15, y+cy+15),
                                   fill="#dce0e5" if (cx//16+cy//16)%2 else "#a6adb5")
            data = (destination / f"actual-{case}-{frame}.bgra").read_bytes()
            rgba = Image.frombytes("RGBA", (cases[case]["width"], cases[case]["height"]), data, "raw", "BGRA")
            sheet.paste(rgba, (x, y), rgba)
            draw.text((x+4, y+129), f"Frame {frame+1} / {cases[case]['delaysMs'][frame]} ms", fill="white")
    sheet.save(destination / "verified-frames.png")


if __name__ == "__main__":
    if sys.argv[1] == "--preview":
        preview(sys.argv[2])
    else:
        main()

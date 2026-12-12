"""Build the executable and tray icons from the program artwork."""
from pathlib import Path
import io
import struct
from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parents[1]
NATIVE = ROOT / "src/native"
TRAY_SIZES = (16, 20, 24, 32, 40, 48, 64)
APP_SIZES = (*TRAY_SIZES, 128, 256)


def write_icon(destination, artwork, sizes):
    blobs = []
    for size in sizes:
        fitted = ImageOps.contain(artwork, (size, size), Image.Resampling.LANCZOS)
        canvas = Image.new("RGBA", (size, size))
        canvas.alpha_composite(fitted, ((size-fitted.width)//2, (size-fitted.height)//2))
        stream = io.BytesIO()
        canvas.save(stream, format="PNG")
        blobs.append(stream.getvalue())
    # Pack target-size renderings without a second resize by the ICO writer.
    offset = 6 + 16*len(sizes)
    output = bytearray(struct.pack("<HHH", 0, 1, len(sizes)))
    for size, blob in zip(sizes, blobs):
        dimension = 0 if size == 256 else size
        output.extend(struct.pack("<BBBBHHII", dimension, dimension, 0, 0, 1, 32, len(blob), offset))
        offset += len(blob)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(output + b"".join(blobs))
    print(f"{destination.relative_to(ROOT)}: {', '.join(map(str, sizes))} px")


def main():
    with Image.open(ROOT / "icon.png") as image:
        source = image.convert("RGBA")
    bounds = source.getchannel("A").getbbox()
    if bounds is None:
        raise ValueError("The original program icon is fully transparent")
    write_icon(NATIVE / "app.ico", source, APP_SIZES)
    write_icon(NATIVE / "tray" / "tray.ico", source.crop(bounds), TRAY_SIZES)


if __name__ == "__main__":
    main()

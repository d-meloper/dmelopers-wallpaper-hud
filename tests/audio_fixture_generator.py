"""Create owned synthetic codec fixtures; FFmpeg is test tooling, not a product dependency."""
import argparse
import math
from pathlib import Path
import shutil
import struct
import subprocess
import wave


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        raise SystemExit("FFmpeg is required only to generate the isolated audio fixtures")
    args.output.mkdir(parents=True, exist_ok=True)
    source = args.output / "tone.wav"
    rate = 44100
    with wave.open(str(source), "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(b"".join(struct.pack("<h", int(8191 * math.sin(2 * math.pi * 440 * index / rate)))
                                    for index in range(int(rate * 0.4))))
    for extension, codec in ((".mp3", "libmp3lame"), (".flac", "flac"), (".aac", "aac"), (".m4a", "aac")):
        subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", str(source),
                        "-c:a", codec, str(args.output / ("tone" + extension))], check=True)
    subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-i", str(source),
                    "-c:a", "pcm_f32le", str(args.output / "tone-float.wav")], check=True)
    print("Generated six synthetic native-format fixtures.")


if __name__ == "__main__":
    main()

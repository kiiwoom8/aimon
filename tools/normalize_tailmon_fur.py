"""Match new Tailmon artwork to the original seated cel's white fur."""

import argparse
from pathlib import Path
from shutil import copyfile

import numpy as np
from PIL import Image

from patch_tailmon_quarters import rgba_samples, write_clip


def fur_weights(pixels):
    red, green, blue, alpha = np.moveaxis(pixels, -1, 0)
    lightness = 0.2126 * red + 0.7152 * green + 0.0722 * blue
    # Fade out into dark linework and the peach, yellow, blue, and purple
    # details, including their antialiased edges against the fur.
    weights = np.clip((lightness - 158) / 42, 0, 1)
    weights *= np.clip((25 - np.abs(red - green)) / 10, 0, 1)
    blue_chroma = blue - green
    weights *= np.clip((blue_chroma + 15) / 9, 0, 1)
    weights *= np.clip((23 - blue_chroma) / 10, 0, 1)
    return lightness, weights * (alpha > 0)


def fur_highlights(pixels, lightness, weights):
    fur = (weights >= 0.99) & (pixels[..., 3] >= 245) & (lightness >= 200)
    return lightness[fur], pixels[fur, :3]


def normalize_fur(frame, reference_level):
    pixels = np.asarray(frame, dtype=np.float32)
    lightness, weights = fur_weights(pixels)
    highlights, colors = fur_highlights(pixels, lightness, weights)
    if not len(highlights):
        return frame

    lift = np.clip(reference_level - np.quantile(highlights, 0.65), 0, 28)
    red_cast = np.median(colors[:, 0] - colors[:, 1])
    blue_cast = np.median(colors[:, 2] - colors[:, 1])
    # A few levels of natural variation around the source white are fine.
    if lift <= 3.5 and red_cast <= 2 and abs(blue_cast - 2) <= 2:
        return frame

    # Lift the highlights while keeping the range of the original shadows.
    lightness += lift * np.clip((lightness - 173) / 46, 0, 1)
    white_fur = lightness[..., None] + np.array([0, -1, 1], dtype=np.float32)
    rgb = pixels[..., :3]
    rgb += weights[..., None] * (white_fur - rgb)
    return Image.fromarray(np.rint(pixels).clip(0, 255).astype(np.uint8))


def normalize_artwork(assets, output):
    reference = rgba_samples(assets / "animations" / "air-swat.png", expected=None)[0]
    reference_pixels = np.asarray(reference, dtype=np.float32)
    highlights, _ = fur_highlights(reference_pixels, *fur_weights(reference_pixels))
    reference_level = np.quantile(highlights, 0.65)

    for group in ("animations", "handoffs"):
        destination = output / group
        destination.mkdir(parents=True, exist_ok=True)
        changed = total = 0
        for path in sorted((assets / group).glob("*.png")):
            target = destination / path.name
            if group == "animations":
                frames = rgba_samples(path, expected=None)
            else:
                with Image.open(path) as image:
                    frames = [image.convert("RGBA")]

            result = [normalize_fur(frame, reference_level) for frame in frames]
            updates = sum(after is not before for before, after in zip(frames, result))
            total += len(frames)
            changed += updates
            if not updates:
                if path.resolve() != target.resolve():
                    copyfile(path, target)
            elif group == "animations":
                write_clip(target, result)
            else:
                temporary = target.with_suffix(".png.tmp")
                result[0].save(temporary, format="PNG")
                temporary.replace(target)
        print(f"{group}: normalized fur on {changed} of {total} drawings")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assets", type=Path)
    parser.add_argument("output", type=Path)
    normalize_artwork(**vars(parser.parse_args()))

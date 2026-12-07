"""Fit the Silencer's body animation library from the original game data."""

from argparse import ArgumentParser
import base64
from concurrent.futures import ProcessPoolExecutor
from dataclasses import dataclass
from io import BytesIO
import json
import math
from pathlib import Path
import struct
from shutil import copyfile

import cv2
import numpy as np
from PIL import Image

from voxel_fit import fit_pose, surface_colors


CLIP_NAMES = {
    0x00: "Standing", 0x01: "Walk", 0x02: "Backstep with pistol", 0x03: "Run",
    0x04: "Pistol stance", 0x07: "Draw pistol", 0x08: "Fire pistol",
    0x0B: "Holster pistol", 0x0C: "Draw long gun", 0x0D: "Fire long gun",
    0x0F: "Reload long gun", 0x10: "Holster long gun", 0x12: "Fall backwards",
    0x14: "Fall forwards", 0x17: "Kneeling roll left", 0x18: "Kneeling roll right",
    0x19: "Stop running and draw long gun", 0x1A: "Fire while kneeling",
    0x1C: "Sidestep left", 0x1D: "Sidestep right", 0x1F: "Look right",
    0x22: "Start running with pistol", 0x23: "Start running with long gun",
    0x24: "Step forward with pistol", 0x25: "Long gun stance",
    0x26: "Start running", 0x27: "Stop running and draw pistol",
    0x28: "Kneel", 0x29: "Rise from kneeling", 0x2A: "Fire pistol while kneeling",
    0x2B: "Fire long gun while kneeling", 0x2C: "Step forward with long gun",
    0x2D: "Backstep with long gun", 0x2E: "Kneeling pistol stance",
    0x2F: "Kneeling long gun stance", 0x30: "Run with pistol", 0x31: "Run with long gun",
    0x32: "Kneeling long gun recoil", 0x33: "Kneeling backstep",
    0x34: "Kneeling step forward", 0x36: "Long gun recoil", 0x38: "Jump forward",
    0x3A: "Quick jump", 0x3B: "Jump landing", 0x3D: "Roll left", 0x3E: "Roll right",
    0x37: "Electric shock",
}
POSES_PER_PAGE = 12
MISSING_POSE = 0xffff


@dataclass
class SourceClip:
    action: int
    ticks: int
    loop: bool
    poses: list


def read_inputs(directory, *, include_references=False, actions=CLIP_NAMES):
    anim = (directory / "ANIM.DAT").read_bytes()
    shapes = (directory / "SHAPES.FLX").read_bytes()
    start, length = struct.unpack_from("<II", shapes, 0x88)
    shape = memoryview(shapes)[start:start + length]
    table = struct.unpack_from("<I", anim, 4)[0]
    palette = np.frombuffer((directory / "GAMEPAL.PAL").read_bytes()[:768], dtype=np.uint8).reshape(256, 3)
    palette = (palette << 2) | (palette >> 4)
    clips, sources, lookup = [], [], {}
    decoded = {}

    def decode(ref):
        if ref in decoded:
            return decoded[ref]
        offset = struct.unpack_from("<I", shape, 6 + 8 * (ref & 4095))[0] & 0xffffff
        compressed, width, height, xoff, yoff = struct.unpack_from("<5i", shape, offset + 8)
        pixels = np.full((height, width), -1, dtype=np.int16)
        for y in range(height):
            entry = offset + 28 + y * 4
            at = entry + struct.unpack_from("<I", shape, entry)[0]
            x = 0
            while x < width:
                x += shape[at]
                at += 1
                if x >= width:
                    break
                count = shape[at]
                at += 1
                run = count >> 1 if compressed else count
                if run <= 0 or x + run > width:
                    raise ValueError(f"Invalid sprite run for frame {ref & 4095}")
                if compressed and count & 1:
                    pixels[y, x:x + run] = shape[at]
                    at += 1
                else:
                    pixels[y, x:x + run] = list(shape[at:at + run])
                    at += run
                x += run
        if ref & 32768:
            xoff = width - 1 - xoff
            pixels = pixels[:, ::-1]
        decoded[ref] = (pixels, xoff, yoff)
        return decoded[ref]

    for action in actions:
        at = struct.unpack_from("<I", anim, table + action * 4)[0]
        if not at:
            continue
        count, flags, speed, format_flags = struct.unpack_from("4B", anim, at)
        directions = 16 if format_flags & 64 else 8
        poses = []
        for phase in range(count):
            refs = tuple(struct.unpack_from("<H", anim, at + 4 + 8 * (d * count + phase))[0] & 0x8fff
                         for d in range(directions))
            if refs not in lookup:
                lookup[refs] = len(sources)
                sources.append([decode(ref) for ref in refs])
            poses.append(lookup[refs])
        clips.append(SourceClip(action, max(1, speed & 15), bool(flags & 1), poses))
    if include_references:
        return palette, clips, sources, tuple(lookup)
    return palette, clips, sources


def fit_and_pack(job):
    index, views, standing, pitch, offset, step, allow_blank_view = job
    cv2.setNumThreads(1)
    visible = [j for j, (image, _, _) in enumerate(views) if np.count_nonzero(image >= 0) >= 12]
    if len(visible) < len(views) - int(allow_blank_view):
        return index, None, None
    best = None
    for passes, tolerance, restore in (
        ((1 if index == 0 else 3), .08, False), (5, .08, False),
        (3, .08, True), (5, .08, True), (5, .20, False),
    ):
        try:
            voxels, owners, sides, cameras, offsets, shifts = fit_pose(
                views, standing, pitch, offset, step, passes=passes, tolerance=tolerance, restore=restore,
                visible=visible)
        except ValueError as error:
            if str(error) != "No connected voxels survived the silhouette fit":
                raise
            continue
        colors, fit = surface_colors(voxels, owners, sides, cameras[visible], [views[i] for i in visible],
                                     offsets[visible], palette=_PALETTE)
        extra, missing, total = fit.sum(axis=0)
        error = (extra + 1.1 * missing) / total
        if best is None or error < best[0]:
            best = (error, voxels, owners, sides, shifts, colors, (extra / total, missing / total))
        if error <= .08:
            break
    if best is None:
        return index, None, None
    _, voxels, owners, sides, shifts, colors, fit = best
    return index, pack_pose(voxels, owners, sides, shifts, colors), fit


def pack_pose(voxels, owners, sides, shifts, colors, mirror_mask=0):
    bias = (voxels.min(axis=0) + voxels.max(axis=0)) // 2
    coordinates = voxels[owners] - bias
    shift_units = np.round(shifts * 4)
    if np.any((coordinates < -128) | (coordinates > 127)) or np.any(np.abs(shift_units) > 127):
        raise ValueError("Pose exceeds the voxel format range")
    faces = np.column_stack((coordinates, sides, colors)).astype(np.uint8)
    directions = len(shifts) | (0x80 if mirror_mask else 0)
    header = struct.pack("<IB3h", len(faces), directions, *bias)
    if mirror_mask:
        header += struct.pack("<H", mirror_mask)
    return header + shift_units.astype(np.int8).tobytes() + faces.tobytes()


def set_palette(palette):
    global _PALETTE
    _PALETTE = palette


def png_reference(image, palette):
    rgba = np.zeros((*image.shape, 4), dtype=np.uint8)
    rgba[:, :, :3] = palette[image.clip(0, 255)]
    rgba[:, :, 3] = (image >= 0) * 255
    buffer = BytesIO()
    Image.fromarray(rgba).save(buffer, format="PNG")
    return base64.b64encode(buffer.getvalue()).decode("ascii")


def write_javascript(path, assignment, data):
    path.write_text(assignment + " = " + json.dumps(data, separators=(",", ":")) + ";\n", encoding="utf-8")


def save_library(output, palette, clips, sources, results, pitch, offset, step):
    output.mkdir(exist_ok=True, parents=True)
    # Keep the generated browser data next to its viewer.
    for name in ("Silencer Voxel Viewer.html", "viewer.js", "viewer.css"):
        source = Path(__file__).with_name(name)
        destination = output / name
        if source.resolve() != destination.resolve():
            copyfile(source, destination)
    pages = output / "Viewer Poses"
    pages.mkdir(exist_ok=True)
    native_ids = {}
    magic = b"SVX5" if any(record is not None and record[4] & 0x80 for record in results) else b"SVX4"
    with (output / "Silencer.svx").open("wb") as stream:
        stream.write(struct.pack("<4sHh4f", magic, sum(record is not None for record in results),
                                 0, pitch, *offset, step))
        for i, record in enumerate(results):
            if record is not None:
                native_ids[i] = len(native_ids)
                stream.write(record)
        stream.write(struct.pack("<H", len(clips)))
        for clip in clips:
            stream.write(struct.pack("<HH", clip.action, len(clip.poses)))
            stream.write(struct.pack(f"<{len(clip.poses)}H", *(native_ids.get(i, MISSING_POSE) for i in clip.poses)))

    for start in range(0, len(sources), POSES_PER_PAGE):
        page = []
        for i in range(start, min(len(sources), start + POSES_PER_PAGE)):
            page.append({
                "data": base64.b64encode(results[i]).decode("ascii") if results[i] is not None else None,
                "references": [png_reference(image, palette) for image, _, _ in sources[i]],
            })
        write_javascript(pages / f"{start // POSES_PER_PAGE}.js",
                         f"window.silencerPages[{start // POSES_PER_PAGE}]", page)

    manifest = {
        "palette": palette.ravel().tolist(),
        "pitch": pitch, "step": step, "pageSize": POSES_PER_PAGE,
        "clips": [{"id": clip.action, "name": CLIP_NAMES[clip.action], "ticks": clip.ticks,
                   "loop": clip.loop or clip.action in (1, 3, 0x30, 0x31), "poses": clip.poses} for clip in clips],
    }
    write_javascript(output / "silencer-data.js", "window.silencerData", manifest)


def main(argv=None, report=print):
    args = ArgumentParser(description=__doc__)
    args.add_argument("static_dir", type=Path)
    args.add_argument("output_dir", type=Path)
    args.add_argument("--pitch", type=float, default=26)
    args.add_argument("--x", type=float, default=-.4)
    args.add_argument("--y", type=float, default=-12)
    args.add_argument("--step", type=float, default=.5)
    args.add_argument("--workers", type=int, default=4)
    args.add_argument("--standing", action="store_true")
    args.add_argument("--inspect", action="store_true")
    opts = args.parse_args(argv)
    pitch = math.radians(opts.pitch)
    if not (.5 <= opts.step <= 2 and 0 < pitch < 1.5 and opts.workers > 0):
        args.error("Use a step from 0.5 to 2, pitch between 0 and 85 degrees, and at least one worker")

    palette, clips, sources = read_inputs(opts.static_dir)
    if opts.inspect:
        for clip in clips:
            print(f"{clip.action:02X} {CLIP_NAMES[clip.action]}: {len(clip.poses)} frames, "
                  f"{len(sources[clip.poses[0]])} directions")
        return
    if opts.standing:
        clips, sources = clips[:1], sources[:1]
    offset = np.array((opts.x, opts.y), dtype=np.float32)
    standing = sources[clips[0].poses[0]]
    # One stock shock image is fully transparent. Its other seven views
    # reconstruct the pose without making the player blink at that angle.
    shock_poses = {p for clip in clips if clip.action == 0x37 for p in clip.poses}
    jobs = [(i, views, standing, pitch, offset, opts.step, i in shock_poses) for i, views in enumerate(sources)]
    results = [None] * len(jobs)
    report(f"Fitting {len(jobs)} unique poses for {len(clips)} actions", flush=True)
    with ProcessPoolExecutor(max_workers=opts.workers, initializer=set_palette, initargs=(palette,)) as pool:
        for index, record, fit in pool.map(fit_and_pack, jobs, chunksize=1):
            results[index] = record
            detail = f"{fit[0]:.1%} outside, {fit[1]:.1%} missing" if fit else "original only"
            report(f"Pose {index + 1:3}/{len(jobs)} {detail}", flush=True)
    save_library(opts.output_dir, palette, clips, sources, results, pitch, offset, opts.step)
    report(f"Saved {sum(record is not None for record in results)} voxel poses", flush=True)


if __name__ == "__main__":
    main()

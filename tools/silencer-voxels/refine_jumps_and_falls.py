"""Refit jump and fall poses while preserving the original sprite anchors."""

from argparse import ArgumentParser
from concurrent.futures import ProcessPoolExecutor
from itertools import combinations
from pathlib import Path
import struct

import cv2
import numpy as np

import reconstruct as archive
import voxel_fit as fit


MOTION_CLIPS = frozenset((0x12, 0x14, 0x38, 0x3A))
MIRROR = 0x8000
PACKED_MIRROR = 0x80


def pose_layout(data, start=0):
    count, flags, *origin = struct.unpack_from("<IB3h", data, start)
    directions = flags & 0x7f
    cursor = start + 11
    mirrors = 0
    if flags & PACKED_MIRROR:
        mirrors = struct.unpack_from("<H", data, cursor)[0]
        cursor += 2
    return count, directions, origin, mirrors, cursor


def read_library(path, clips, source_count):
    data = path.read_bytes()
    magic, count, _, pitch, x, y, step = struct.unpack_from("<4sHh4f", data)
    if magic not in (b"SVX4", b"SVX5"):
        raise ValueError("Expected a Silencer animation library")
    native_poses = []
    cursor = 24
    for _ in range(count):
        faces, directions, _, _, start = pose_layout(data, cursor)
        end = start + directions * 2 + faces * 5
        native_poses.append(data[cursor:end])
        cursor = end
    if struct.unpack_from("<H", data, cursor)[0] != len(clips):
        raise ValueError("Animation library and source action count differ")
    cursor += 2
    sources = [None] * source_count
    for clip in clips:
        action, frames = struct.unpack_from("<HH", data, cursor)
        cursor += 4
        if (action, frames) != (clip.action, len(clip.poses)):
            raise ValueError("Animation library and source frame counts differ")
        for source in clip.poses:
            index = struct.unpack_from("<H", data, cursor)[0]
            cursor += 2
            if index != archive.MISSING_POSE:
                sources[source] = native_poses[index]
    if cursor != len(data):
        raise ValueError("Unexpected bytes after animation library")
    return sources, pitch, np.array((x, y), dtype=np.float32), step


def source_views(references):
    originals = [i for i, ref in enumerate(references) if not ref & MIRROR]
    reflected = {}
    for i, ref in enumerate(references):
        if ref & MIRROR:
            # Reflection across the character's sagittal plane negates X.
            source = (-len(references) // 4 - i) % len(references)
            if references[source] != (ref & ~MIRROR):
                raise ValueError("Mirrored sprite has no matching original camera view")
            reflected[i] = source
    return originals, reflected


def align_original_views(views, cameras):
    outlines = []
    for image, ax, ay in views:
        y, x = np.where(image >= 0)
        outline = np.column_stack((x - ax, y - ay)).astype(np.float32)
        outlines.append(cv2.convexHull(outline).reshape(-1, 2))

    rows, deltas, differences = [], [], []
    for first, second in combinations(range(len(views)), 2):
        # The two cameras share this projection axis. The silhouette limits
        # along it must agree regardless of which limb forms the edge.
        axis = np.cross(cameras[first, 2], cameras[second, 2])
        length = np.linalg.norm(axis)
        if length < 1e-6:
            continue
        a = cameras[first, :2] @ (axis / length)
        b = cameras[second, :2] @ (axis / length)
        left = outlines[first] @ a
        right = outlines[second] @ b
        limits = (left.min() - right.min(), left.max() - right.max())
        row = np.zeros((len(views), 2), dtype=np.float32)
        row[first], row[second] = a, -b
        rows.append(row.ravel())
        deltas.append(sum(limits) * .5)
        differences.append(limits[1] - limits[0])
    matrix = np.asarray(rows)
    target = np.asarray(deltas)
    width_weight = 1 / (1 + (np.asarray(differences) / 2) ** 2)
    weights = width_weight.copy()
    for _ in range(4):
        scale = np.sqrt(weights)
        shifts = np.linalg.lstsq(matrix * scale[:, None], target * scale, rcond=1e-5)[0]
        weights = width_weight / (1 + (matrix @ shifts - target) ** 2)
    return shifts.reshape(-1, 2).astype(np.float32)


def measure_pose(views, cameras, offsets, geometry, mirror_mask=0):
    voxels, owners, sides = geometry
    result = np.zeros(3, dtype=np.int64)
    for i, (image, _, _) in enumerate(views):
        camera = cameras[i].copy()
        if mirror_mask & (1 << i):
            camera[:, 0] *= -1
        face = fit.projected_faces(voxels, owners, sides, camera, offsets[i], image.shape, 4)
        target = np.pad(image >= 0, 3)
        coverage = (face >= 0).reshape(target.shape[0], 4, target.shape[1], 4).mean(axis=(1, 3))
        found = coverage >= .5
        result += np.count_nonzero(found & ~target), np.count_nonzero(target & ~found), target.sum()
    return result[:2] / result[2]


def unpack_pose(record):
    faces, directions, origin, mirrors, start = pose_layout(record)
    shifts = np.frombuffer(record, np.int8, count=2 * directions, offset=start).reshape(-1, 2) * .25
    raw = np.frombuffer(record, np.uint8, count=faces * 5, offset=start + 2 * directions).reshape(-1, 5)
    voxels, owners = np.unique(raw[:, :3].view(np.int8), axis=0, return_inverse=True)
    return (voxels + np.asarray(origin), owners, raw[:, 3]), shifts, mirrors


def clean_forward_landing(record, views, references, pitch, base, step, terminal):
    geometry, shifts, mirrors = unpack_pose(record)
    points, owners, sides = geometry
    lower = points.min(axis=0)
    cells = points - lower
    dims = cells.max(axis=0) + 1
    # Recover the original solid from its bottom and top faces. This also
    # preserves separated intervals in a column where one limb crosses another.
    events = np.zeros((*dims[:2], dims[2] + 1), dtype=np.int16)
    for side, dz, delta in ((5, 0, 1), (4, 1, -1)):
        x, y, z = cells[owners[sides == side]].T
        np.add.at(events, (x, y, z + dz), delta)
    volume = np.cumsum(events, axis=2)[:, :, :-1] > 0

    # The late fall is already on the ground. Use the low part of the
    # original boots to locate that plane and trim the hull below it.
    boots = points[points[:, 1] > np.quantile(points[:, 1], .90), 2]
    floor = float(np.quantile(boots, .035)) - (2.0 if terminal else 3.0) / step
    volume[:, :, np.arange(dims[2]) + lower[2] < floor] = False
    if terminal:
        # The original five independent silhouettes hide a spurious high
        # branch alongside the right thigh. Taper its height from the hip
        # down to the shin, retaining both legs and their splayed boots.
        y = (np.arange(dims[1]) + lower[1]) * step
        z = (np.arange(dims[2]) + lower[2]) * step
        maximum = np.interp(y, (-5, 2, 8, 13, 20, 27, 33), (32, 22, 15, 11, 8, 7, 32))
        volume &= ~(((np.arange(dims[0]) + lower[0])[:, None, None] >= 0) &
                    (z[None, None, :] > maximum[None, :, None]))

    fit.keep_largest(volume)
    revised = fit.surface(volume, lower)
    originals, _ = source_views(references)
    originals = np.asarray(originals)
    cameras = np.stack([fit.camera(i, pitch, len(views)) for i in originals]) * step
    offsets = np.asarray([(x, y) for _, x, y in views], dtype=np.float32) + base + shifts
    colors, _ = fit.surface_colors(*revised, cameras, [views[i] for i in originals], offsets[originals],
                                  archive._PALETTE)
    # Keep the colours of existing faces and use the refit for cuts.
    count, directions, _, _, start = pose_layout(record)
    original_colors = np.frombuffer(record, np.uint8, 5 * count, start + 2 * directions).reshape(-1, 5)[:, 4]
    def face_keys(voxels, indices, normals):
        return np.ravel_multi_index((voxels[indices] - lower).T, dims) * 6 + normals

    old_keys = face_keys(points, owners, sides)
    new_keys = face_keys(*revised)
    order = np.argsort(old_keys)
    ordered = old_keys[order]
    match = np.minimum(np.searchsorted(ordered, new_keys), len(order) - 1)
    keep = ordered[match] == new_keys
    colors[keep] = original_colors[order[match[keep]]]
    return archive.pack_pose(*revised, shifts, colors, mirror_mask=mirrors)


def refit(job):
    index, views, references, record, pitch, base, step = job
    cv2.setNumThreads(1)
    originals, reflected = source_views(references)
    if not reflected or record is None:
        return index, record, None, None
    cameras = np.stack([fit.camera(i, pitch, len(views)) for i in range(len(views))])
    scaled_cameras = cameras * step
    anchors = np.array([(x, y) for _, x, y in views], dtype=np.float32) + base
    old_points, old_shifts, old_mirrors = unpack_pose(record)
    before = measure_pose(views, scaled_cameras, anchors + old_shifts, old_points, old_mirrors)

    originals = np.array(originals)
    originals_views = [views[i] for i in originals]
    originals_cameras = scaled_cameras[originals]
    fields = [fit.distance_field(image) for image, _, _ in originals_views]
    order = fit.carving_order(fields)
    initial = align_original_views(originals_views, cameras[originals])
    lower, shape, grid = fit.silhouette_grid(step, cameras[originals], originals_views, anchors[originals] + initial)
    shifts = initial.copy()
    for _ in range(4):
        shifts = fit.snap_registration(grid, originals_cameras, originals_views, fields, anchors[originals] + shifts,
                                       shifts, order)
    # A change common to the cameras represents real root translation. Keep
    # the original ground and jump motion, and correct view registration only.
    projection = cameras[originals, :2].reshape(-1, 3)
    translation = np.linalg.lstsq(projection, (shifts - initial).ravel(), rcond=None)[0]
    shifts -= (projection @ translation).reshape(-1, 2)
    mirrors = sum(1 << i for i in reflected)
    best = None
    for registration in (shifts, initial):
        aligned = np.zeros((len(views), 2), dtype=np.float32)
        aligned[originals] = registration
        for direction, source in reflected.items():
            aligned[direction] = (-aligned[source, 0] - 2 * base[0], aligned[source, 1])
        aligned = np.round(aligned * 4) / 4
        offsets = anchors + aligned
        for tolerance in (.03, .08):
            core = fit.carve_samples(grid, originals_cameras, fields, offsets[originals], tolerance, order)
            if not core.size:
                continue
            volume = np.zeros(shape, dtype=bool)
            volume.ravel()[core] = True
            fit.keep_largest(volume)
            geometry = fit.surface(volume, lower)
            score = measure_pose(views, scaled_cameras, offsets, geometry, mirrors)
            error = score[0] + 1.15 * score[1]
            if best is None or error < best[0]:
                best = error, geometry, aligned, score
    if best is None or best[0] >= before[0] + 1.15 * before[1]:
        return index, record, before, before
    _, geometry, aligned, score = best
    offsets = anchors[originals] + aligned[originals]
    colors, _ = fit.surface_colors(*geometry, originals_cameras, originals_views, offsets, archive._PALETTE)
    packed = archive.pack_pose(*geometry, aligned, colors, mirror_mask=mirrors)
    return index, packed, before, score


def main(argv=None, report=print):
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("static_dir", type=Path)
    parser.add_argument("base_library", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--workers", type=int, default=4)
    args = parser.parse_args(argv)
    palette, clips, views, references = archive.read_inputs(args.static_dir, include_references=True)
    poses, pitch, base, step = read_library(args.base_library, clips, len(views))
    targets = sorted({index for clip in clips if clip.action in MOTION_CLIPS for index in clip.poses})
    jobs = [(index, views[index], references[index], poses[index], pitch, base, step) for index in targets]
    changes = 0
    with ProcessPoolExecutor(max_workers=args.workers, initializer=archive.set_palette, initargs=(palette,)) as pool:
        for index, replacement, before, after in pool.map(refit, jobs):
            if poses[index] != replacement:
                changes += 1
                poses[index] = replacement
            if before is not None:
                report(f"Pose {index}: outside/missing {before[0]:.1%}/{before[1]:.1%} "
                       f"to {after[0]:.1%}/{after[1]:.1%}", flush=True)
    archive.set_palette(palette)
    forward_fall = next((clip for clip in clips if clip.action == 0x14), None)
    if forward_fall:
        for index in forward_fall.poses[-5:]:
            if poses[index]:
                poses[index] = clean_forward_landing(poses[index], views[index], references[index], pitch, base,
                                                     step, terminal=index == forward_fall.poses[-1])
    archive.save_library(args.output_dir, palette, clips, views, poses, pitch, base, step)
    report(f"Updated {changes} poses across the jump and fall clips", flush=True)


if __name__ == "__main__":
    main()

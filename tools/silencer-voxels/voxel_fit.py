"""Fit sprite silhouettes and transfer colours to a shared voxel surface."""

import math

import cv2
import numpy as np


NORMALS = np.array(((1, 0, 0), (-1, 0, 0), (0, 1, 0),
                    (0, -1, 0), (0, 0, 1), (0, 0, -1)))
MASK_SCALE = 4
MASK_PAD = 4


def camera(direction, pitch, directions=8):
    azimuth = math.pi / 4 + direction * (2 * math.pi / directions)
    right = np.array((math.cos(azimuth), -math.sin(azimuth), 0))
    away = np.array((-right[1], right[0], 0))
    up = np.array((0, 0, 1))
    return np.stack((right, away * math.sin(pitch) - up * math.cos(pitch),
                     away * math.cos(pitch) + up * math.sin(pitch))).astype(np.float32)


def apply_projection(points, projection):
    return (points[:, 0, None] * projection[:, 0] + points[:, 1, None] * projection[:, 1]
            + points[:, 2, None] * projection[:, 2])


def distance_field(image):
    mask = np.pad((image >= 0).astype(np.uint8), MASK_PAD)
    expanded = mask.repeat(MASK_SCALE, axis=0).repeat(MASK_SCALE, axis=1)
    inside = cv2.distanceTransform(expanded, cv2.DIST_L2, cv2.DIST_MASK_PRECISE)
    outside = cv2.distanceTransform(1 - expanded, cv2.DIST_L2, cv2.DIST_MASK_PRECISE)
    return (inside - outside - np.sign(inside - outside) * .5) / MASK_SCALE


def sample_distances(field, pixels):
    samples = (pixels + MASK_PAD + .5) * MASK_SCALE - .5
    u = samples[:, 0].clip(0, field.shape[1] - 1.01)
    v = samples[:, 1].clip(0, field.shape[0] - 1.01)
    x, y = u.astype(np.int32), v.astype(np.int32)
    a, b = u - x, v - y
    return ((field[y, x] * (1 - a) + field[y, x + 1] * a) * (1 - b)
            + (field[y + 1, x] * (1 - a) + field[y + 1, x + 1] * a) * b)


def silhouette_grid(step, cameras=None, views=None, offsets=None):
    lower = np.array((-24, -24, -10), dtype=float)
    upper = np.array((24, 24, 108), dtype=float)
    if views is not None:
        # The axis-aligned views bound the body even when it lies flat or leaps
        # well outside the standing envelope. Leave room for anchor refinement.
        extents = np.array([(image.shape[1] - 1, image.shape[0] - 1)
                            for image, _, _ in views])
        for axis in (0, 1):
            facing = np.flatnonzero(np.abs(cameras[:, 0, axis]) > .99)
            edges = np.stack((-offsets[facing, 0], extents[facing, 0] - offsets[facing, 0]))
            points = edges * cameras[facing, 0, axis]
            lower[axis] = points.min() - 4
            upper[axis] = points.max() + 4
        corners = np.array([[x, y] for x in (lower[0], upper[0]) for y in (lower[1], upper[1])])
        vertical = cameras[:, 1, :2] @ corners.T
        depth_scale = -cameras[:, 1, 2]
        lower[2] = np.max((vertical.min(axis=1) - extents[:, 1] + offsets[:, 1]) / depth_scale) - 5
        upper[2] = np.min((vertical.max(axis=1) + offsets[:, 1]) / depth_scale) + 5
    lower = np.floor(lower / step).astype(int)
    upper = np.ceil(upper / step).astype(int)
    axes = [np.arange(a, b, dtype=np.float32) for a, b in zip(lower, upper)]
    grid = np.stack(np.meshgrid(*axes, indexing="ij"), axis=-1)
    return lower, grid.shape[:3], grid.reshape(-1, 3)


def initial_registration(views, standing, cameras):
    bounds = []
    for image, x, y in views:
        row, col = np.where(image >= 0)
        bounds.append((col.min() + col.max() - 2 * x, row.min() - y))
    bounds = np.asarray(bounds)
    # Opposite cameras see the same horizontal extrema in mirror order.
    horizontal = (bounds[:, 0] + np.roll(bounds[:, 0], len(views) // 2)) * .25
    vertical = bounds[:, 1].astype(float)
    if views is not standing:
        reference_top = np.array([np.where(img >= 0)[0].min() - y for img, _, y in standing], dtype=float)
        if len(views) != len(standing):
            reference_top = np.column_stack((reference_top, (reference_top + np.roll(reference_top, -1)) / 2)).ravel()
        motion = np.linalg.lstsq(cameras[:, 1], vertical - reference_top, rcond=None)[0]
        vertical -= cameras[:, 1] @ motion
    vertical -= vertical.mean()
    return np.column_stack((horizontal, vertical)).astype(np.float32)


def carving_order(fields):
    return sorted(range(len(fields)), key=lambda direction: fields[direction].size)


def carve_samples(grid, cameras, fields, offsets, tolerance, order):
    active = np.arange(len(grid), dtype=np.int32)
    for direction in order:
        projected = apply_projection(grid[active], cameras[direction, :2]) + offsets[direction]
        distance = sample_distances(fields[direction], projected)
        active = active[distance >= -tolerance]
    return active


def restore_silhouette_details(grid, cameras, views, fields, offsets, order, core):
    # Fast poses can disagree around a foot or hand. Admit nearby voxels only
    # when they explain gaps in more source views than they spill outside.
    support = np.zeros(len(grid), dtype=np.uint8)
    far = np.zeros(len(grid), dtype=np.uint8)
    active = np.arange(len(grid), dtype=np.int32)
    for direction in order:
        pixels = apply_projection(grid[active], cameras[direction, :2]) + offsets[direction]
        distances = sample_distances(fields[direction], pixels)
        support[active] += distances < -.10
        far[active] += distances < -2.5
        active = active[(far[active] <= 1) & (support[active] <= len(views) // 4 + 1)]
    candidates = active[support[active] != 0]
    missing = np.zeros(len(candidates), dtype=np.int16)
    spills = np.zeros(len(candidates), dtype=np.int16)
    for direction, (image, _, _) in enumerate(views):
        height, width = image.shape
        projection = cameras[direction, :2]
        old = np.floor(apply_projection(grid[core], projection) + offsets[direction] + .5).astype(np.int32)
        valid = ((old >= 0) & (old < (width, height))).all(axis=1)
        seen = np.zeros((height, width), dtype=bool)
        x, y = old[valid].T
        seen[y, x] = True
        proposed = np.floor(apply_projection(grid[candidates], projection) + offsets[direction] + .5).astype(np.int32)
        valid = ((proposed >= 0) & (proposed < (width, height))).all(axis=1)
        u, v = proposed.T
        u, v = u.clip(0, width - 1), v.clip(0, height - 1)
        inside = valid & (image[v, u] >= 0)
        missing += inside & ~seen[v, u]
        spills += ~inside
    supported = (missing >= max(2, len(views) // 6)) & (missing > spills)
    return np.union1d(core, candidates[supported])


def leave_one_out_samples(grid, cameras, fields, offsets, order):
    active = np.arange(len(grid), dtype=np.int32)
    missed = np.full(len(grid), -1, dtype=np.int8)
    for direction in order:
        projected = apply_projection(grid[active], cameras[direction, :2]) + offsets[direction]
        outside = sample_distances(fields[direction], projected) < -.12
        survives = ~outside | (missed[active] < 0)
        active = active[survives]
        missed[active[outside[survives]]] = direction
    return active, missed[active]


def snap_registration(grid, cameras, views, fields, offsets, shifts, order):
    """Register each silhouette against a volume fitted from the other seven."""
    increments = range(-3, 4)
    corrections = np.zeros_like(shifts)
    active, missed = leave_one_out_samples(grid, cameras, fields, offsets, order)
    for direction, (image, _, _) in enumerate(views):
        hull = active[(missed == -1) | (missed == direction)]
        pixels = apply_projection(grid[hull], cameras[direction, :2]) + offsets[direction]
        reference = np.pad(image >= 0, 3)
        height, width = reference.shape
        inset = 4
        fine = np.zeros((height * 4 + inset * 2, width * 4 + inset * 2), dtype=bool)
        location = np.floor((pixels + 3.5) * 4).astype(np.int32) + inset
        valid = ((location >= 0) & (location < fine.shape[::-1])).all(axis=1)
        u, v = location[valid].T
        fine[v, u] = True
        four_pixel_windows = cv2.boxFilter(fine.astype(np.uint8), -1, (4, 4),
                                           anchor=(0, 0), normalize=False, borderType=cv2.BORDER_CONSTANT)
        best = float("inf")
        for dy in increments:
            for dx in increments:
                x, y = inset - dx, inset - dy
                mask = four_pixel_windows[y:y + height * 4:4, x:x + width * 4:4] != 0
                cost = np.count_nonzero(mask ^ reference) + 1.25 * (dx * dx + dy * dy)
                if cost < best:
                    best = cost
                    corrections[direction] = dx / 4, dy / 4
    return shifts + corrections


def keep_largest(volume):
    # Label each slice, then join components sharing a voxel face.
    slices = np.moveaxis(volume, 2, 0)
    labels = np.empty(slices.shape, dtype=np.int32)
    total = 1
    for z, mask in enumerate(slices):
        count, layer = cv2.connectedComponents(np.ascontiguousarray(mask, dtype=np.uint8), connectivity=4)
        labels[z] = np.where(layer, layer + total - 1, 0)
        total += count - 1
    if total == 1:
        raise ValueError("No connected voxels survived the silhouette fit")
    parent = np.arange(total)

    def root(label):
        while parent[label] != label:
            parent[label] = parent[parent[label]]
            label = parent[label]
        return label

    for a, b in zip(labels, labels[1:]):
        shared = (a != 0) & (b != 0)
        pairs = np.unique(a[shared].astype(np.int64) * total + b[shared])
        for pair in pairs:
            first, second = divmod(pair, total)
            parent[root(second)] = root(first)
    components = np.asarray([root(label) for label in range(total)])
    connected = components[labels]
    mass = np.bincount(connected.ravel(), minlength=total)
    slices[:] = connected == (1 + mass[1:].argmax())


def surface(volume, lower):
    owners, sides = [], []
    padded = np.pad(volume, 1)
    occupied = np.argwhere(volume)
    for side, normal in enumerate(NORMALS):
        exposed = ~padded[tuple((occupied + 1 + normal).T)]
        owners.extend(np.flatnonzero(exposed))
        sides.extend([side] * int(exposed.sum()))
    return occupied + lower, np.asarray(owners), np.asarray(sides)


def projected_faces(voxels, owners, sides, camera_pixels, offset, shape, samples, region_pad=3):
    """Rasterize exposed cubes and return the visible face ID at every sample."""
    width = (shape[1] + region_pad * 2) * samples
    height = (shape[0] + region_pad * 2) * samples
    front_depth = np.full(width * height, -np.inf, dtype=np.float32)
    front_face = np.full(width * height, -1, dtype=np.int32)
    screen_offset = (offset + region_pad + .5) * samples - .5
    screen_camera = camera_pixels.copy()
    screen_camera[:2] *= samples
    projected = apply_projection(voxels.astype(np.float32), screen_camera)
    projected[:, :2] += screen_offset
    hits = []
    for side, normal in enumerate(NORMALS):
        if camera_pixels[2] @ normal <= 1e-5:
            continue
        face = np.flatnonzero(sides == side)
        center = projected[owners[face]] + screen_camera @ (normal.astype(np.float32) * .5)
        axis = side // 2
        tangents = screen_camera[:, [(axis + 1) % 3, (axis + 2) % 3]]
        inverse = np.linalg.inv(tangents[:2])
        extent = (np.abs(tangents[:2]).sum(axis=1) * .5)
        origin = np.ceil(center[:, :2] - extent).astype(np.int32)
        for dy in range(int(extent[1] * 2) + 1):
            for dx in range(int(extent[0] * 2) + 1):
                x, y = (origin + (dx, dy)).T
                pixel_x, pixel_y = x - center[:, 0], y - center[:, 1]
                u = pixel_x * inverse[0, 0] + pixel_y * inverse[0, 1]
                v = pixel_x * inverse[1, 0] + pixel_y * inverse[1, 1]
                valid = ((np.abs(u) <= .50001) & (np.abs(v) <= .50001) & (x >= 0) & (x < width)
                         & (y >= 0) & (y < height))
                index = y[valid] * width + x[valid]
                depth = (center[valid, 2] + u[valid] * tangents[2, 0] + v[valid] * tangents[2, 1]).astype(np.float32)
                np.maximum.at(front_depth, index, depth)
                hits.append((index, depth, face[valid]))
    for index, depth, face in hits:
        visible = depth >= front_depth[index]
        front_face[index[visible]] = face[visible]
    return front_face.reshape(height, width)


def surface_colors(voxels, owners, sides, cameras, views, offsets, palette, samples=4):
    # Accumulate samples by surface voxel instead of picking a different, often
    # occluded, sprite pixel for each of the cube's six sides.
    count = np.zeros(len(voxels), dtype=np.float32)
    color = np.zeros((len(voxels), 3), dtype=np.float32)
    fit = []
    for direction, (image, _, _) in enumerate(views):
        projected = projected_faces(voxels, owners, sides, cameras[direction],
                                    offsets[direction], image.shape, samples)
        original = np.pad(image, 3, constant_values=-1)
        reference = original.repeat(samples, axis=0).repeat(samples, axis=1)
        visible = (projected >= 0) & (reference >= 0)
        face = projected[visible]
        voxel = owners[face]
        facing = (NORMALS[sides[face]] @ cameras[direction, 2]) / np.linalg.norm(cameras[direction, 2])
        weight = (.12 + facing ** 2).astype(np.float32)
        sample_color = palette[reference[visible]].astype(np.float32)
        np.add.at(count, voxel, weight)
        np.add.at(color, voxel, sample_color * weight[:, None])
        coverage = (projected >= 0).reshape(len(original), samples, original.shape[1], samples).mean(axis=(1, 3))
        found = coverage >= .5
        target = original >= 0
        fit.append((np.count_nonzero(found & ~target), np.count_nonzero(target & ~found), int(target.sum())))

    surface_ids = np.unique(owners)
    surface_points = voxels[surface_ids]
    indexed = {tuple(point): index for index, point in zip(surface_ids, surface_points)}
    neighbors = np.empty((len(surface_ids), len(NORMALS)), dtype=np.int32)
    for column, normal in enumerate(NORMALS):
        neighbors[:, column] = [indexed.get(tuple(point + normal), index)
                                for index, point in zip(surface_ids, surface_points)]
    color /= np.maximum(.001, count[:, None])
    known = count > 0
    # Fill unseen underside voxels from the closest known surface without
    # pulling black into the seams between armour and the backpack.
    for _ in range(5):
        adjacent = known[neighbors]
        fill = ~known[surface_ids] & adjacent.any(axis=1)
        ids = surface_ids[fill]
        valid = adjacent[fill]
        color[ids] = (color[neighbors[fill]] * valid[..., None]).sum(axis=1) / valid.sum(axis=1)[:, None]
        known[ids] = True
    color[~known] = palette[118]
    # Keep colour boundaries while reducing one-voxel palette noise.
    current = color[surface_ids]
    nearby = color[neighbors]
    weights = np.exp(-((nearby - current[:, None]) ** 2).sum(axis=2) / (2 * 24 ** 2)) * .22
    color[surface_ids] = (current + (nearby * weights[..., None]).sum(axis=1)) / (1 + weights.sum(axis=1)[:, None])
    candidates = np.unique(palette, axis=0, return_index=True)[1]
    differences = np.square(color[surface_ids, None] - palette[candidates]).sum(axis=2)
    indices = np.zeros(len(voxels), dtype=np.uint8)
    indices[surface_ids] = candidates[differences.argmin(axis=1)]
    return indices[owners], np.array(fit)


def fit_pose(views, standing, pitch, offset, step, passes=3, tolerance=.08, restore=False, visible=None):
    cameras = np.stack([camera(i, pitch, len(views)) for i in range(len(views))])
    pixel_cameras = cameras * step
    anchors = np.array([(x, y) for _, x, y in views], dtype=np.float32)
    visible = np.arange(len(views)) if visible is None else np.asarray(visible)
    used = [views[i] for i in visible]
    fields = [distance_field(image) for image, _, _ in used]
    order = carving_order(fields)
    registration_views = views
    missing = sorted(set(range(len(views))) - set(visible))
    if missing:
        registration_views = list(views)
        for i in missing:
            registration_views[i] = standing[i * len(standing) // len(views)]
    shifts = initial_registration(registration_views, standing, cameras)
    lower, shape, grid = silhouette_grid(step, cameras[visible], used, anchors[visible] + offset + shifts[visible])
    # Moving limbs leave weaker landmarks and benefit from extra alignment passes.
    for _ in range(passes):
        current = shifts[visible]
        current = snap_registration(grid, pixel_cameras[visible], used, fields, anchors[visible] + offset + current,
                                    current, order)
        shifts[visible] = np.round(current * 4) / 4
    for i in missing:
        before = next((i - j) % len(views) for j in range(1, len(views)) if (i - j) % len(views) in visible)
        after = next((i + j) % len(views) for j in range(1, len(views)) if (i + j) % len(views) in visible)
        shifts[i] = np.round((shifts[before] + shifts[after]) * 2) / 4
    view_offsets = anchors + offset + shifts
    active = carve_samples(grid, pixel_cameras[visible], fields, view_offsets[visible], tolerance, order)
    if restore:
        active = restore_silhouette_details(grid, pixel_cameras[visible], used, fields, view_offsets[visible], order,
                                            active)
    volume = np.zeros(shape, dtype=bool)
    volume.ravel()[active] = True
    keep_largest(volume)
    voxels, owners, sides = surface(volume, lower)
    return voxels, owners, sides, pixel_cameras, view_offsets, shifts

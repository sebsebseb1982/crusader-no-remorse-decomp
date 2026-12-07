"""Add No Regret's forward roll to a reconstructed No Remorse library."""

from argparse import ArgumentParser
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np

import reconstruct as archive
from refine_jumps_and_falls import read_library


FORWARD_ROLL = 0x05


def main(argv=None, report=print):
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("remorse_static", type=Path)
    parser.add_argument("regret_static", type=Path)
    parser.add_argument("base_library", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--workers", type=int, default=5)
    args = parser.parse_args(argv)

    palette, clips, sources = archive.read_inputs(args.remorse_static)
    records, pitch, base, step = read_library(args.base_library, clips, len(sources))
    regret_palette, [roll], roll_sources = archive.read_inputs(args.regret_static, actions=(FORWARD_ROLL,))
    if not np.array_equal(regret_palette, palette) or any(len(views) != 8 for views in roll_sources):
        raise ValueError("Forward roll requires the shared palette and eight source directions")
    first = len(sources)
    jobs = [(first + i, views, sources[0], pitch, base, step, False) for i, views in enumerate(roll_sources)]
    with ProcessPoolExecutor(max_workers=args.workers, initializer=archive.set_palette, initargs=(palette,)) as pool:
        for index, record, score in pool.map(archive.fit_and_pack, jobs):
            if record is None:
                raise RuntimeError(f"Could not fit roll pose {index - first + 1}")
            records.append(record)
            report(f"Roll pose {index - first + 1}: {score[0]:.1%} outside, {score[1]:.1%} missing", flush=True)

    archive.CLIP_NAMES[roll.action] = "Forward roll"
    roll.poses = [first + i for i in roll.poses]
    clips.append(roll)
    archive.save_library(args.output_dir, palette, clips, sources + roll_sources, records, pitch, base, step)


if __name__ == "__main__":
    main()

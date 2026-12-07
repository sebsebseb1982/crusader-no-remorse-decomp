from pathlib import Path
from PyInstaller.utils.hooks import copy_metadata
from PyInstaller.utils.hooks.tcl_tk import tcltk_info


if not tcltk_info.available:
    raise SystemExit("Building the voxel helper requires a working Tk installation.")

tool_dir = Path(SPECPATH)
viewer = [(str(tool_dir / name), ".") for name in ("Silencer Voxel Viewer.html", "viewer.css", "viewer.js")]
metadata = copy_metadata("numpy") + copy_metadata("opencv-python-headless") + copy_metadata("Pillow")
analysis = Analysis(
    [str(tool_dir / "generate_voxels.py")],
    pathex=[str(tool_dir)],
    datas=viewer + metadata,
)
archive = PYZ(analysis.pure)
exe = EXE(
    archive,
    analysis.scripts,
    analysis.binaries,
    analysis.datas,
    [],
    name="Generate Silencer Voxels",
    console=False,
    upx=False,
)

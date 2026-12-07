"""Generate a local Silencer voxel library from unpacked Crusader game data."""

from argparse import ArgumentParser
from contextlib import nullcontext
from multiprocessing import freeze_support
from pathlib import Path
from queue import Empty, SimpleQueue
from tempfile import TemporaryDirectory
from threading import Thread
import sys
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

import add_forward_roll
import reconstruct
import refine_jumps_and_falls


INPUT_FILES = ("ANIM.DAT", "GAMEPAL.PAL", "SHAPES.FLX")
TITLE = "Generate Silencer Voxels"


def static_folder(folder):
    for candidate in (folder / "STATIC", folder):
        if all((candidate / name).is_file() for name in INPUT_FILES):
            return candidate.resolve()
    raise ValueError(f"{folder}\nChoose the game data folder containing STATIC, or its STATIC folder. "
                     "It must contain ANIM.DAT, GAMEPAL.PAL and SHAPES.FLX.")


def default_port_data():
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent / "data"
    return Path(__file__).resolve().parents[2] / "data"


def generate(remorse, regret, port_data, report):
    source = str(static_folder(remorse))
    optional_source = str(static_folder(regret)) if regret is not None else None
    output = port_data / "voxels"
    output.mkdir(parents=True, exist_ok=True)
    # Install the game library only after all requested stages succeed.
    # Stage beside the existing file to keep the final replace on one volume.
    with TemporaryDirectory(prefix=".silencer-", dir=output) as folder:
        work = Path(folder)
        library = str(work / "Silencer.svx")
        report("Reconstructing No Remorse poses", flush=True)
        reconstruct.main([source, folder], report)
        report("Refining jump and fall poses", flush=True)
        refine_jumps_and_falls.main([source, library, folder], report)
        if optional_source is not None:
            report("Adding No Regret's forward roll", flush=True)
            add_forward_roll.main([source, optional_source, library, folder], report)
        for file in work.rglob("*"):
            if file.is_file() and file.name != "Silencer.svx":
                destination = output / file.relative_to(work)
                destination.parent.mkdir(exist_ok=True, parents=True)
                file.replace(destination)
        return Path(library).replace(output / "Silencer.svx")


def run_window():
    root = tk.Tk()
    root.title(TITLE)
    frame = ttk.Frame(root, padding=18)
    frame.pack(fill="both", expand=True)
    frame.columnconfigure(1, weight=1)

    default = default_port_data()
    try:
        static_folder(default)
        initial_source = str(default)
    except ValueError:
        initial_source = ""
    source = tk.StringVar(value=initial_source)
    regret = tk.StringVar()
    port_data = tk.StringVar(value=str(default))
    status = tk.StringVar(value="Choose the folders containing the unpacked game data.")
    events = SimpleQueue()
    fields = []

    def browse(value):
        current = value.get().strip()
        initial = current if current and Path(current).is_dir() else str(default.parent)
        folder = filedialog.askdirectory(parent=root, initialdir=initial)
        if folder:
            value.set(folder)

    for row, (label, value) in enumerate((
        ("No Remorse folder", source),
        ("No Regret folder (optional)", regret),
        ("Port data folder", port_data),
    )):
        ttk.Label(frame, text=label).grid(row=row, column=0, sticky="w", padx=(0, 12), pady=5)
        entry = ttk.Entry(frame, textvariable=value, width=46)
        entry.grid(row=row, column=1, sticky="ew", padx=(0, 8))
        button = ttk.Button(frame, text="Browse…", command=lambda selected=value: browse(selected))
        button.grid(row=row, column=2)
        fields.extend((entry, button))

    progress = ttk.Progressbar(frame, mode="indeterminate")
    progress.grid(row=3, column=0, columnspan=3, sticky="ew", pady=(14, 8))
    ttk.Label(frame, textvariable=status, wraplength=470).grid(row=4, column=0, columnspan=3, sticky="w")

    def poll():
        try:
            while True:
                kind, message = events.get_nowait()
                status.set(message)
                if kind != "progress":
                    progress.stop()
                    for control in fields:
                        control.state(["!disabled"])
                    if kind == "error":
                        messagebox.showerror(TITLE, message, parent=root)
                    return
        except Empty:
            root.after(100, poll)

    def start():
        source_value, regret_value, output_value = (field.get().strip() for field in (source, regret, port_data))
        if not source_value or not output_value:
            messagebox.showerror(TITLE, "Choose a No Remorse folder and the port data folder.", parent=root)
            return
        for control in fields:
            control.state(["disabled"])
        status.set("Reading game data…")
        progress.start()

        def work():
            def report(message, *, flush=False):
                events.put(("progress", message))

            try:
                library = generate(Path(source_value), Path(regret_value) if regret_value else None,
                                   Path(output_value), report)
                events.put(("done", f"Saved {library}\nEnable Voxel Silencer under Options > Enhancements > Game."))
            except Exception as error:
                events.put(("error", str(error)))

        Thread(target=work).start()
        root.after(100, poll)

    generate_button = ttk.Button(frame, text="Generate", command=start)
    generate_button.grid(row=5, column=2, sticky="e", pady=(12, 0))
    fields.append(generate_button)
    root.protocol("WM_DELETE_WINDOW", lambda: root.destroy() if not generate_button.instate(["disabled"]) else None)
    root.mainloop()


def run_cli(argv):
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("remorse", type=Path)
    parser.add_argument("--regret", type=Path)
    parser.add_argument("--port-data", type=Path, default=default_port_data())
    parser.add_argument("--log", type=Path, help="Write progress to this file when using the Windows executable")
    args = parser.parse_args(argv)
    with args.log.open("w", encoding="utf-8") if args.log else nullcontext(sys.stdout) as stream:
        def report(message, *, flush=False):
            if stream is not None:
                print(message, file=stream, flush=flush)

        try:
            report(f"Saved {generate(args.remorse, args.regret, args.port_data, report)}", flush=True)
        except Exception as error:
            report(str(error), flush=True)
            return 1
    return 0


if __name__ == "__main__":
    freeze_support()
    if len(sys.argv) > 1:
        sys.exit(run_cli(sys.argv[1:]))
    run_window()

"""make_zip.py - Builds the submission zip without needing the zip command. Owner: Dhruv

Not part of the simulator (it lives in extras/, which is left out of the zip).
Usage, from the project folder:  python extras/make_zip.py cpu-sim-team12.zip
The zip holds one top-level folder (cpu-sim-team12/) with source, README and traces only.
"""
import os
import sys
import zipfile

TOP = "cpu-sim-team12"
SKIP_DIRS = {"extras", ".git", "__pycache__"}
SKIP_NAMES = {"cpu", "test_core", "test_asm", "test_compiler", "test_stack", ".DS_Store"}


def keep(name):
    """Returns True if a file belongs in the zip (no binaries, objects or editor files)."""
    return name not in SKIP_NAMES and not name.endswith((".o", ".exe", ".pyc"))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else TOP + ".zip"
    out_abs = os.path.abspath(out)
    count = 0
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for root, dirs, files in os.walk("."):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
            for name in sorted(files):
                path = os.path.join(root, name)
                if keep(name) and os.path.abspath(path) != out_abs:
                    z.write(path, TOP + "/" + os.path.relpath(path, ".").replace(os.sep, "/"))
                    count += 1
    print(f"wrote {out}: {count} files")


main()

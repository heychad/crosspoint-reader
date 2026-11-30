"""Check both reader-bar codecs against the editor's optimistic save contract."""
from pathlib import Path
import subprocess
import sys
import tempfile


here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory() as tmp:
    for flags in ([], ["-DCROSSPOINT_EXPERIMENTAL_CHAPTER_TIME"]):
        binary = Path(tmp) / "check"
        subprocess.run(["c++", "-std=c++20", *flags, "-I", str(here.parents[1] / "src"),
                        "-I", sys.argv[1], str(here / "test_layout.cpp"), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)

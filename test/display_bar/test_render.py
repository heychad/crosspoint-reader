"""Run the firmware display-bar renderer against a recording target."""
from pathlib import Path
import subprocess
import tempfile


here = Path(__file__).resolve().parent
root = here.parents[1]
with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    for name in ("BoardConfig.h", "GfxRenderer.h", "HalClock.h", "components/controls/header.h",
                 "CrossPointSettings.h", "components/UIScale.h", "components/UITheme.h", "fontIds.h"):
        stub = work / name
        stub.parent.mkdir(parents=True, exist_ok=True)
        stub.write_text('#include "DisplayBarTestTarget.h"\n')
    program = work / "test"
    subprocess.run(["c++", "-std=c++20", "-I", str(work), "-I", str(here), "-I", str(root / "src"),
                    str(root / "src/personalization/DisplayBar.cpp"), str(here / "test_render.cpp"),
                    "-o", str(program)], check=True)
    subprocess.run([str(program)], check=True)

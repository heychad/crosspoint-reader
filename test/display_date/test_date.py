"""Compile the display formatter against generated translations and a controlled RTC."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


here = Path(__file__).resolve().parent
root = here.parents[1]
translations = root / "lib/I18n"
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    subprocess.run([sys.executable, str(root / "scripts/gen_i18n.py"),
                    str(translations / "translations"), str(work), "--builtin-langs", "en,fr"], check=True)
    for name in ("I18n.h", "I18n.cpp", "DateFormatting.cpp", "DateFormatting.h"):
        shutil.copyfile(translations / name, work / name)
    (work / "CrossPointSettings.h").write_text(
        "#pragma once\nstruct Settings { unsigned char dateFormat, dateSeparator; }; inline Settings SETTINGS;\n")
    (work / "HalClock.h").write_text(
        "#pragma once\n#include <ctime>\nstruct Clock { std::tm value{}; bool available=true; "
        "bool localTime(std::tm& out) { out=value; return available; } }; inline Clock halClock;\n")
    binary = work / "display-date"
    subprocess.run(["c++", "-std=c++20", "-I", str(work), "-I", str(root / "src"),
                    str(here / "test_date.cpp"), str(root / "src/personalization/DisplayDate.cpp"),
                    str(work / "DateFormatting.cpp"), str(work / "I18n.cpp"), str(work / "I18nStrings.cpp"),
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

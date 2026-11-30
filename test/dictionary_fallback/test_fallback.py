"""Build and run the firmware dictionary lookup against temporary StarDict fixtures."""
from pathlib import Path
import os
import subprocess
import tempfile

from preparation_fixture import check_preparation

ROOT = Path(__file__).resolve().parents[2]
TEST = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory() as work:
    exe = Path(work) / 'fallback'
    includes = [TEST / 'stubs', ROOT / 'test/book_reader_settings/stubs', ROOT / 'test/clipping_sync/stubs', ROOT / 'test/chapter_html_slim_parser/stubs',
                ROOT / 'src/util',
                ROOT / 'lib/Utf8', ROOT / 'lib/Txt']
    sources = [TEST / 'FallbackTest.cpp', ROOT / 'src/util/Dictionary.cpp', ROOT / 'src/util/LookupHistory.cpp',
               ROOT / 'src/util/DictionaryRegistry.cpp', ROOT / 'lib/Utf8/Utf8.cpp',
               ROOT / 'lib/Txt/TxtToHtml.cpp', ROOT / 'lib/Epub/Epub/CjkBreaks.cpp',
               ROOT / 'lib/Epub/Epub/hyphenation/HyphenationCommon.cpp']
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-fsanitize=address,undefined',
                    '-fno-omit-frame-pointer', *(f'-I{path}' for path in includes), *sources,
                    '-o', exe], check=True)
    subprocess.run([exe], cwd=work, check=True)
    check_preparation(Path(work), exe, ROOT / "scripts/dictionary_tools.py")

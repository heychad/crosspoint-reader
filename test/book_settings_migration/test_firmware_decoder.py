"""Compare the firmware decoder with the independently formatted reference records."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import test_preview

ROOT = Path(__file__).resolve().parents[2]
module = test_preview.preview
FIELDS = ('fontSize', 'lineHeightPercent', 'wordSpacing', 'characterSpacing', 'orientation', 'screenMarginHorizontal',
          'paragraphAlignment', 'extraParagraphSpacing', 'paragraphIndentSpaces', 'hyphenationEnabled',
          'embeddedStyle', 'textAntiAliasing', 'imageRendering', 'focusReadingEnabled', 'epubRenderMode')
records = []
for version in range(1, 18):
    data = test_preview.record(version)
    records.extend(data[:length] for length in range(len(data)))
    records.extend((data, data + b'\0'))
for version in range(10, 18):
    for bit in range(19 if version == 10 else min(version, 16) + 9):
        records.append(test_preview.record(version, mask=1 << bit))
for version in range(1, 18):
    for flags in (0, 2, 3):
        for seconds in (0, 1, 5, 30, 119, 120, 121, 256, 65535):
            data = bytearray(test_preview.record(version, flags=flags))
            offset = 1 if version == 1 else 2
            data[offset:offset + 2] = seconds.to_bytes(2, 'little')
            records.append(bytes(data))
for version in range(11, 18):
    records.append(test_preview.record(version, mask=1 << (min(version, 16) + 9)))
    records.append(test_preview.record(version, flags=0))
records.append(test_preview.record(13, publisher_fonts=3))
records.append(test_preview.record(17, mask=0))
for version in range(14, 18):
    for ownership in (0, 1 << 22):
        for level in (0, 1, 2, 3, 255):
            records.append(test_preview.record(version, mask=ownership, text_darkness=level))
for version, field in ((14, 'text_darkness'), (15, 'two_tone_aa'), (16, 'ruled_lines'), (17, 'word_hold')):
    for value in range(256):
        records.append(test_preview.record(version, **{field: value}))
for version in (16, 17):
    for flags in (0, 1):
        for ownership in (0, 1 << 24):
            for shade in (0, 1, 2, 3, 4):
                records.append(test_preview.record(version, flags=flags, mask=ownership, ruled_lines=shade))
for version in (3, 8, 10, 13):
    for raw in range(256):
        records.append(test_preview.record(version, mask=1 << 14, force_indents=raw))
for method in (0, 1, 2, 255):
    records.append(test_preview.record(10, mask=1 << 17, indexing_method=method))
for version in range(2, 18):
    for flags in (0, 1, 4, 5, 0x14):
        for mode in (0, 1, 2, 3, 255):
            data = bytearray(test_preview.record(version, flags=flags, mask=0))
            data[4] = mode
            records.append(bytes(data))
for version in (3, 7, 8, 10, 13):
    for vertical in (0, 4, 5, 7, 40, 41, 150, 151, 255):
        for horizontal in (0, 4, 5, 9, 40, 150, 151, 255):
            for mask in (1 << 5, 1 << 6, 3 << 5):
                data = bytearray(test_preview.record(version, mask=mask))
                data[10] = vertical
                if version >= 8:
                    data[11] = horizontal
                records.append(bytes(data))
for version in (2, 8, 10, 16):
    for percent in range(256):
        data = bytearray(test_preview.record(version, mask=1 << 2))
        data[7] = percent
        records.append(bytes(data))
for value in range(12):
    records.append(test_preview.record(12, mask=1 << 20, character_spacing=value))
for gray in range(3):
    data = bytearray(test_preview.record(11, mask=(1 << 12) | (1 << 18), image_grayscale=gray))
    data[17] = 0
    records.append(bytes(data))
for version in (3, 10):
    for spacing in (0, 1, 4, 255):
        data = bytearray(test_preview.record(version, mask=1 << 3))
        data[8] = spacing
        records.append(bytes(data))
records.extend((test_preview.record(10, flags=0), test_preview.record(10, flags=0x80),
                test_preview.record(10, mask=1 << 20)))
for version in range(2, 18):
    for name in (b'', b'caf\xc3\xa9', b'A' * 31, b'A' * 32, b'A' * 63, b'bad/name', b'.hidden',
                 b'bad\\name', b'bad\x1fname', b'\xc0\xaf', b'\xed\xa0\x80', b'\xf4\x90\x80\x80', b'\xe2\x82'):
        data = bytearray(test_preview.record(version))
        index = data.index(b'Font\0')
        data[index:index + 64] = (name + b'\0').ljust(64, b'\0')
        records.append(bytes(data))
with tempfile.TemporaryDirectory() as directory:
    executable = Path(directory) / 'probe'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    *shlex.split(os.environ.get('CXXFLAGS', '')), '-I', str(ROOT / 'src/personalization'), '-I', str(ROOT / 'src'),
                    str(ROOT / 'test/book_settings_migration/decoder_probe.cpp'),
                    str(ROOT / 'src/personalization/CrossInkBookSettings.cpp'), '-o', str(executable)], check=True)
    proc = subprocess.run([str(executable)], input=''.join(data.hex() + '\n' for data in records),
                          text=True, capture_output=True, check=True)
    lines = proc.stdout.splitlines()
    assert len(lines) == len(records)
    for index, (data, line) in enumerate(zip(records, lines)):
        try:
            report = module.decode(data)
            expected = report['preview']
        except ValueError:
            assert line == 'invalid', index
            continue
        tokens = line.split()
        values = [int(value) for value in tokens[:22]]
        actual = {name: values[position + 1] for position, name in enumerate(FIELDS)
                  if values[0] & (1 << position)}
        if values[0] & (1 << 17):
            actual['indexingMethod'] = values[18]
        if values[0] & (1 << 18):
            actual['screenMarginVertical'] = values[19]
        if values[0] & (1 << 20):
            actual['wordHoldAction'] = values[21]
        if values[0] & (1 << 19):
            actual['paragraphIndentMode'] = values[20]
        if values[0] & (1 << 15):
            actual['sdFontFamilyName'] = bytes.fromhex(tokens[25]).decode('utf-8')
        assert int(tokens[22]) == report['nativeAutoTurnSeconds'], index
        if values[0] & (1 << 22):
            actual['guideReadingEnabled'] = int(tokens[23])
        if values[0] & (1 << 23):
            actual["publisherPageNumbers"] = int(tokens[24])
        if values[0] & (1 << 24):
            actual["ruledLines"] = int(tokens[26])
        if values[0] & (1 << 25):
            actual["textDarkness"] = int(tokens[27])
        assert actual == expected, (index, actual, expected)
        version = data[0]
        fields = module.MASK_FIELDS
        if version >= 11:
            fields = fields[:18] + ('imageGrayscale', 'sdFontFamilyName')
        if version >= 12:
            fields += ('characterSpacing',)
        if version >= 13:
            fields += ('publisherFonts', 'textDarkness', 'twoToneTextAA', 'ruledLines')[:version - 12]
        expected_unmapped = sum(1 << i for i, name in enumerate(fields) if name in report['unmapped'])
        assert values[16] == expected_unmapped, (index, values[16], expected_unmapped)
        expected_flags = 0 if version == 1 else data[1] & ~3
        if 'epubRenderMode' in expected:
            expected_flags &= ~4
        assert values[17] == expected_flags, (index, values[17], expected_flags)
print(f'Firmware decoder agrees on {len(records)} reference, truncation, flag, and mask cases')

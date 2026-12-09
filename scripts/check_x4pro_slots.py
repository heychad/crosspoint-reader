#!/usr/bin/env python3
"""Identify the CrossPoint and RustInk builds in USB dumps of the X4 Pro's OTA slots."""

import argparse
from binascii import crc32
from hashlib import md5
from pathlib import Path
from struct import pack, unpack_from
from typing import NamedTuple

from check_x4pro_firmware import verify_image_integrity


OTA_SECTOR_SIZE = 0x1000
MAX_APP_SIZE = 0x800000
BOOT_STATES = {
    0: 'new', 1: 'pending verification', 2: 'valid',
    3: 'invalid', 4: 'aborted', 0xffffffff: 'undefined',
}

# X4 Pro layouts from CrossPoint Tools' src/lib/flasher.js and partitions.csv.
# The factory table survives an app-only installation of CrossPoint.
PARTITION_LABELS = (b'nvs', b'otadata', b'app0', b'app1', b'spiffs', b'coredump')
COMMON_PARTITIONS = (
    (1, 0x02, 0x009000, 0x005000),
    (1, 0x00, 0x00e000, 0x002000),
)
X4_PRO_LAYOUTS = {
    'CrossPoint': COMMON_PARTITIONS + (
        (0, 0x10, 0x010000, 0x640000),
        (0, 0x11, 0x650000, 0x640000),
        (1, 0x82, 0xc90000, 0x360000),
        (1, 0x03, 0xff0000, 0x010000),
    ),
    'factory': COMMON_PARTITIONS + (
        (0, 0x10, 0x010000, 0x7e0000),
        (0, 0x11, 0x7f0000, 0x7e0000),
        (1, 0x82, 0xfd0000, 0x014000),
        (1, 0x03, 0xfe4000, 0x01c000),
    ),
}


def check_partition_table(path: Path) -> tuple[str, tuple[int, ...]]:
    data = read_bounded(path, OTA_SECTOR_SIZE)
    if len(data) != OTA_SECTOR_SIZE:
        raise ValueError('Read the full 4 KiB partition-table sector from USB at 0x8000')
    for name, layout in X4_PRO_LAYOUTS.items():
        entries = b''.join(pack('<HBBII16sI', 0x50aa, *entry, label, 0)
                           for entry, label in zip(layout, PARTITION_LABELS, strict=True))
        checksum = b'\xeb\xeb' + b'\xff' * 14 + md5(entries, usedforsecurity=False).digest()
        if data == (entries + checksum).ljust(OTA_SECTOR_SIZE, b'\xff'):
            return name, tuple(entry[3] for entry in layout if entry[0] == 0)
    raise ValueError('Partition table differs from both supported X4 Pro layouts')


class BootRecord(NamedTuple):
    sector: int
    sequence: int
    state: int

    @property
    def app(self) -> int:
        return (self.sequence - 1) % 2


def boot_records(data: bytes) -> list[BootRecord]:
    if len(data) != 2 * OTA_SECTOR_SIZE:
        raise ValueError('Expected the complete 8 KiB otadata partition')
    records = []
    for sector, offset in enumerate((0, OTA_SECTOR_SIZE)):
        seq, state, checksum = unpack_from('<I20xII', data, offset)
        if seq in (0, 0xffffffff):
            continue
        if crc32(data[offset:offset + 4], 0xffffffff) == checksum:
            if state not in BOOT_STATES:
                raise ValueError('Unknown state in a valid boot selector record')
            records.append(BootRecord(sector, seq, state))
    return records


def boot_selection(records: list[BootRecord]) -> BootRecord:
    eligible = [record for record in records if record.state not in (3, 4)]
    if not eligible:
        raise ValueError('No valid boot selector. Verify the running slot on the reader.')
    if (len(eligible) == 2 and eligible[0].sequence == eligible[1].sequence
            and eligible[0].state != eligible[1].state):
        raise ValueError('The boot selector copies disagree on the selected image state')
    return max(eligible, key=lambda record: record.sequence)


def read_bounded(path: Path, limit: int) -> bytes:
    with path.open('rb') as source:
        data = source.read(limit + 1)
    if len(data) > limit:
        raise ValueError(f'{path.name} exceeds the expected size')
    return data


def read_image(path: Path) -> bytes:
    image = read_bounded(path, MAX_APP_SIZE)
    if len(image) < 0x10000 or image[0] != 0xe9 or image[12:14] != b'\x09\x00':
        raise ValueError(f'{path.name} is not an ESP32-S3 application image')
    verify_image_integrity(image)
    return image


def inspect(otadata: Path, app0: Path, app1: Path, crosspoint: Path, rustink: Path,
            preflight: Path | None = None) -> list[str]:
    layout, slot_sizes = check_partition_table(preflight) if preflight is not None else (None, None)
    records = boot_records(read_bounded(otadata, 2 * OTA_SECTOR_SIZE))
    active = boot_selection(records)
    selected, state = active.app, BOOT_STATES[active.state]
    baseline = read_image(crosspoint)
    candidate = read_image(rustink)
    if baseline == candidate:
        raise ValueError('The two expected firmware images must be different')

    names = []
    for index, path in enumerate((app0, app1)):
        slot = read_bounded(path, slot_sizes[index] if slot_sizes is not None else MAX_APP_SIZE)
        if slot_sizes is not None and len(slot) != slot_sizes[index]:
            raise ValueError(f'{path.name} does not contain the full app{index} partition')
        if len(slot) % 0x10000 or len(slot) < max(len(baseline), len(candidate)):
            raise ValueError(f'{path.name} is incomplete or too small for both builds')
        if slot.startswith(baseline):
            names.append('CrossPoint')
        elif slot.startswith(candidate):
            names.append('RustInk')
        else:
            names.append('unrecognized firmware')

    lines = [f'app{index}: {name}' for index, name in enumerate(names)]
    for record in records:
        lines.append(f'Boot record {record.sector}: sequence {record.sequence}, '
                     f'app{record.app} ({BOOT_STATES[record.state]})')
    lines.append(f'Boot selector: app{selected} ({state})')
    other = 1 - selected
    if preflight is not None:
        if state not in ('valid', 'undefined') or names[selected] != 'CrossPoint':
            raise ValueError(f'Test88 preflight failed: app{selected} is {names[selected]} ({state})')
        if names[other] == 'CrossPoint':
            raise ValueError('Both slots match test88. Identify the running slot before proceeding.')
        lines.append(f'USB dumps match the X4 Pro {layout} layout and select CrossPoint in app{selected}.')
        if names[other] == 'RustInk':
            lines.append(f'The matching RustInk image is already in app{other}.')
        else:
            lines.append(f'Keep a copy of app{other} before considering it for RustInk.')
        lines.append('Confirm test88 is running before changing boot state.')
        return lines
    if state in ('new', 'pending verification'):
        lines.append('The next boot may roll back. Verify the running firmware after a restart.')
    elif sorted(names) == ['CrossPoint', 'RustInk']:
        lines.append(f'Selector swap would target app{other} ({names[other]}).')
    elif names[selected] == 'CrossPoint' and names[other] == 'unrecognized firmware':
        lines.append(f'If CrossPoint is running from app{selected}, its updater targets app{other}.')
    else:
        lines.append('Expected dual-boot pair not found. Verify both slots before switching or updating.')
    return lines


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ('otadata', 'app0', 'app1', 'crosspoint', 'rustink'):
        parser.add_argument(argument, type=Path)
    parser.add_argument('--preflight', type=Path, metavar='PARTITIONS.BIN',
                        help='require the USB partition table, both full slots, and stable CrossPoint selection')
    args = parser.parse_args()
    try:
        print('\n'.join(inspect(**vars(args))))
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()

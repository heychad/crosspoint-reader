#!/usr/bin/env python3
"""Identify the CrossPoint and InkPaper builds in USB dumps of the X4 Pro's OTA slots."""

import argparse
from binascii import crc32
from pathlib import Path
from struct import unpack_from

from check_x4pro_firmware import verify_image_integrity


OTA_SECTOR_SIZE = 0x1000
MAX_APP_SIZE = 0x800000
BOOT_STATES = {0: 'new', 1: 'pending verification', 2: 'valid', 0xffffffff: 'undefined'}


def boot_selection(data: bytes) -> tuple[int, str]:
    if len(data) != 2 * OTA_SECTOR_SIZE:
        raise ValueError('Expected the complete 8 KiB otadata partition')
    eligible = []
    for offset in (0, OTA_SECTOR_SIZE):
        seq, state, checksum = unpack_from('<I20xII', data, offset)
        if seq in (0, 0xffffffff) or state in (3, 4):
            continue
        if crc32(data[offset:offset + 4], 0xffffffff) == checksum:
            if state not in BOOT_STATES:
                raise ValueError('Unknown state in a valid boot selector record')
            eligible.append((seq, state))
    if not eligible:
        raise ValueError('No valid boot selector. Verify the running slot on the reader.')
    if len(eligible) == 2 and eligible[0][0] == eligible[1][0] and eligible[0] != eligible[1]:
        raise ValueError('The boot selector copies disagree on the selected image state')
    seq, state = max(eligible)
    return (seq - 1) % 2, BOOT_STATES[state]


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


def inspect(otadata: Path, app0: Path, app1: Path, crosspoint: Path, inkpaper: Path) -> list[str]:
    selected, state = boot_selection(read_bounded(otadata, 2 * OTA_SECTOR_SIZE))
    baseline = read_image(crosspoint)
    candidate = read_image(inkpaper)
    if baseline == candidate:
        raise ValueError('The two expected firmware images must be different')

    names = []
    for path in (app0, app1):
        slot = read_bounded(path, MAX_APP_SIZE)
        if len(slot) % 0x10000 or len(slot) < max(len(baseline), len(candidate)):
            raise ValueError(f'{path.name} is incomplete or too small for both builds')
        if slot.startswith(baseline):
            names.append('CrossPoint')
        elif slot.startswith(candidate):
            names.append('InkPaper')
        else:
            names.append('unrecognized firmware')

    lines = [f'app{index}: {name}' for index, name in enumerate(names)]
    lines.append(f'Boot selector: app{selected} ({state})')
    other = 1 - selected
    if state in ('new', 'pending verification'):
        lines.append('The next boot may roll back. Verify the running firmware after a restart.')
    elif sorted(names) == ['CrossPoint', 'InkPaper']:
        lines.append(f'Selector swap would target app{other} ({names[other]}).')
    elif names[selected] == 'CrossPoint' and names[other] == 'unrecognized firmware':
        lines.append(f'If CrossPoint is running from app{selected}, its updater targets app{other}.')
    else:
        lines.append('Expected dual-boot pair not found. Verify both slots before switching or updating.')
    return lines


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ('otadata', 'app0', 'app1', 'crosspoint', 'inkpaper'):
        parser.add_argument(argument, type=Path)
    args = parser.parse_args()
    try:
        print('\n'.join(inspect(**vars(args))))
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()

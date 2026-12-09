"""Cover the factory geometry and rejected OTA records in USB preflight."""

from binascii import crc32
from hashlib import md5
from pathlib import Path
from struct import pack
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from check_x4pro_slots import boot_records, boot_selection, check_partition_table


def factory_table(app1_offset=0x7f0000, app1_label=b'app1', flags=0):
    entries = (
        (1, 0x02, 0x009000, 0x005000, b'nvs', 0),
        (1, 0x00, 0x00e000, 0x002000, b'otadata', 0),
        (0, 0x10, 0x010000, 0x7e0000, b'app0', flags),
        (0, 0x11, app1_offset, 0x7e0000, app1_label, 0),
        (1, 0x82, 0xfd0000, 0x014000, b'spiffs', 0),
        (1, 0x03, 0xfe4000, 0x01c000, b'coredump', 0),
    )
    body = b''.join(pack('<HBBII16sI', 0x50aa, *entry) for entry in entries)
    digest = b'\xeb\xeb' + b'\xff' * 14 + md5(body, usedforsecurity=False).digest()
    return (body + digest).ljust(0x1000, b'\xff')


def selector_sector(sequence, state):
    data = pack('<I', sequence)
    record = data + pack('<20xII', state, crc32(data, 0xffffffff))
    return record.ljust(0x1000, b'\xff')


class X4ProSlotTests(unittest.TestCase):
    def test_factory_layout_retains_both_large_slots(self):
        with TemporaryDirectory() as folder:
            table = Path(folder) / 'partitions.bin'
            table.write_bytes(factory_table())
            self.assertEqual(check_partition_table(table), ('factory', (0x7e0000, 0x7e0000)))

    def test_geometry_flags_and_labels_are_checked_even_with_a_valid_checksum(self):
        with TemporaryDirectory() as folder:
            table = Path(folder) / 'partitions.bin'
            table.write_bytes(factory_table(app1_offset=0x650000))
            with self.assertRaisesRegex(ValueError, 'differs from both'):
                check_partition_table(table)
            table.write_bytes(factory_table(flags=1))
            with self.assertRaisesRegex(ValueError, 'differs from both'):
                check_partition_table(table)
            table.write_bytes(factory_table(app1_label=b'app0'))
            with self.assertRaisesRegex(ValueError, 'differs from both'):
                check_partition_table(table)

    def test_aborted_record_is_visible_and_previous_image_is_selected(self):
        records = boot_records(selector_sector(3, 2) + selector_sector(4, 4))
        self.assertEqual([(item.app, item.state) for item in records], [(0, 2), (1, 4)])
        self.assertEqual(boot_selection(records), records[0])


if __name__ == '__main__':
    unittest.main()

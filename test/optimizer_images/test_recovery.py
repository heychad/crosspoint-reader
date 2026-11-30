"""Drive the production index, ZIP range reader, decoder, and cache publisher."""
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

PREFIX = 'META-INF/crossink/'
HREF = b'OPS/cover.jpg'
PXC = PREFIX+'pxc/fixture.pxc2'
MANIFEST = b'{"format":"crossink-optimizer","version":1}'
PIXELS = (bytes(8)+bytes([255])*8+bytes([192]))*129
CRC = zlib.crc32


def payload(codec, trailing=False):
    blocks = bytearray()
    for sequence, start in enumerate(range(0, len(PIXELS), 2048)):
        raw = PIXELS[start:start+2048]
        if codec == 1:
            encoder = zlib.compressobj(wbits=-15)
            encoded = encoder.compress(raw)+encoder.flush()
            if trailing:
                encoded += b'!'
        else:
            encoded = raw
        blocks.extend(struct.pack('<BBHHHI', codec, 0, len(raw), len(encoded), sequence, CRC(raw)))
        blocks.extend(encoded)
    return struct.pack('<4sBB7H3I', b'PXC2', 2, 1, 32, 65, 129, 17, 2048, 2, 0,
                       len(PIXELS), CRC(PIXELS), 32+len(blocks)) + blocks


def index(data, duplicate=False):
    record = struct.pack('<129s65sHHBBII', HREF, PXC.encode(), 65, 129, 2, 0, len(data), CRC(PIXELS))
    records = record*2 if duplicate else record
    head = struct.pack('<4s4H4I', b'COIX', 1, 32, 208, len(records)//208, 0, CRC(MANIFEST), len(MANIFEST), CRC(records))
    return head+struct.pack('<I', CRC(head))+records


def check(folder, case, data, directory, manifest=MANIFEST, valid=False, compression=zipfile.ZIP_STORED, local_patch=None):
    book = folder/(case+'.epub')
    with zipfile.ZipFile(book, 'w') as archive:
        archive.writestr(PREFIX+'optimizer-v1.json', manifest)
        archive.writestr(PREFIX+'optimizer-images-v1.idx', directory)
        archive.writestr(PXC, data, compress_type=compression)
        offset = archive.getinfo(PXC).header_offset
    if local_patch:
        relative, replacement = local_patch
        with book.open('r+b') as stream:
            stream.seek(offset + relative)
            stream.write(replacement)
    subprocess.run([sys.argv[1], book, 'valid' if valid else 'fallback'], check=True)


with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    raw, compressed = payload(0), payload(1)
    check(folder, 'raw', raw, index(raw), valid=True)
    check(folder, 'deflate', compressed, index(compressed), valid=True)
    junk = payload(1, trailing=True)
    check(folder, 'extra-deflate-input', junk, index(junk))
    check(folder, 'damaged-pixels', raw[:-1]+bytes([raw[-1]^1]), index(raw))
    check(folder, 'truncated', raw[:-1], index(raw))
    check(folder, 'wrong-manifest', raw, index(raw), manifest=MANIFEST+b' ')
    check(folder, 'duplicate-record', raw, index(raw, duplicate=True))
    check(folder, 'compressed-zip-entry', raw, index(raw), compression=zipfile.ZIP_DEFLATED)
    check(folder, 'mismatched-local-name', raw, index(raw), local_patch=(30, b'!'))
    check(folder, 'encrypted-local-entry', raw, index(raw), local_patch=(6, b'\x01\x00'))
    check(folder, 'mismatched-local-method', raw, index(raw), local_patch=(8, b'\x08\x00'))
    check(folder, 'bad-local-extra-length', raw, index(raw), local_patch=(28, b'\xff\xff'))
    check(folder, 'damaged-index', raw, index(raw)[:-1]+b'X')
print('Native image cache decode, storage failure recovery, and source fallbacks passed.')

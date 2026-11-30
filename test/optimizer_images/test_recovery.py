"""Drive the production index, ZIP range reader, decoder, and cache publisher."""
import json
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


def index(data, duplicate=False, fmt=2, pixel_crc=CRC(PIXELS)):
    record = struct.pack('<129s65sHHBBII', HREF, PXC.encode(), 65, 129, fmt, 0, len(data), pixel_crc)
    records = record*2 if duplicate else record
    head = struct.pack('<4s4H4I', b'COIX', 1, 32, 208, len(records)//208, 0, CRC(MANIFEST), len(MANIFEST), CRC(records))
    return head+struct.pack('<I', CRC(head))+records


def check(folder, case, data, directory, manifest=MANIFEST, valid=False, compression=zipfile.ZIP_STORED, local_patch=None, manifest_compression=zipfile.ZIP_STORED, corrupt_crc=False, reference=None):
    book = folder/(case+'.epub')
    with zipfile.ZipFile(book, 'w') as archive:
        archive.writestr(PREFIX+'optimizer-v1.json', manifest, compress_type=manifest_compression)
        if directory is not None:
            archive.writestr(PREFIX+'optimizer-images-v1.idx', directory)
        archive.writestr(PXC, data, compress_type=compression)
        offset = archive.getinfo(PXC).header_offset
    if local_patch:
        relative, replacement = local_patch
        with book.open('r+b') as stream:
            stream.seek(offset + relative)
            stream.write(replacement)
    if corrupt_crc:
        archive = bytearray(book.read_bytes())
        pos = archive.rfind(b'PK\x01\x02')
        archive[pos + 16] ^= 1
        book.write_bytes(archive)
    command = [sys.argv[1], book, 'valid' if valid else 'fallback']
    if reference:
        command.append(reference)
    subprocess.run(command, check=True)


with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    raw, compressed = payload(0), payload(1)
    check(folder, 'raw', raw, index(raw), valid=True)
    check(folder, 'deflate', compressed, index(compressed), valid=True)
    v1 = struct.pack('<HH', 65, 129) + PIXELS
    metadata = {'href': HREF.decode(), 'pxc': PXC, 'width': 65, 'height': 129}
    def manifest(*entries):
        return json.dumps({'format': 'crossink-optimizer', 'version': 1, 'images': entries}).encode()
    for compression in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
        check(folder, f'legacy-index-{compression}', v1, index(v1, fmt=1, pixel_crc=0),
              valid=True, compression=compression)
        check(folder, f'legacy-manifest-{compression}', v1, None, manifest(metadata), valid=True,
              compression=compression, manifest_compression=compression)
        check(folder, f'legacy-bad-crc-{compression}', v1, None, manifest(metadata),
              compression=compression, corrupt_crc=True)
    if len(sys.argv) == 3:
        # Optional released test/pxc_v2/golden/pixels.pxc from CrossInk.
        reference = Path(sys.argv[2])
        data = reference.read_bytes()
        width, height = struct.unpack_from('<HH', data)
        info = manifest(dict(metadata, width=width, height=height))
        for compression in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            check(folder, f'released-reference-{compression}', data, None, info, compression=compression,
                  manifest_compression=compression, valid=True, reference=reference)
    check(folder, 'legacy-clipped-file', v1[:-1], None, manifest(metadata))
    check(folder, 'legacy-header-dimensions', struct.pack('<HH', 67, 129) + PIXELS, None, manifest(metadata))
    check(folder, 'legacy-bad-pixel-crc', v1, None, manifest(dict(metadata, pixelCrc32=CRC(PIXELS)^1)))
    check(folder, 'legacy-duplicate', v1, None, manifest(metadata, metadata))
    others = [dict(metadata, href=f'OPS/page-{i}.jpg') for i in range(255)]
    check(folder, 'legacy-full-index', v1, None, manifest(*others, metadata), valid=True)
    check(folder, 'legacy-nonnumeric-crc', v1, None, manifest(dict(metadata, pixelCrc32='damaged')))
    check(folder, 'legacy-nonstring-format', v1, None, manifest(dict(metadata, pxcFormat=42)))
    check(folder, 'legacy-too-many-images', v1, None, manifest(*([metadata]*257)))
    check(folder, 'legacy-unsafe-entry', v1, None, manifest(dict(metadata, pxc='../escape.pxc')))
    check(folder, 'legacy-wide-dimension', v1, None, manifest(dict(metadata, width=65536+65)))
    check(folder, 'legacy-bad-format', v1, None, manifest(dict(metadata, pxcFormat='pxc3')))
    check(folder, 'legacy-malformed', v1, None, manifest(metadata)[:-1])
    check(folder, 'legacy-oversize-manifest', v1, None, manifest(metadata) + b' '*65536)
    check(folder, 'legacy-broken-packaged-index', v1, b'COIX', manifest(metadata))
    check(folder, 'legacy-pxc2', raw, None, manifest(dict(metadata, pxcFormat='pxc2', pxcBytes=len(raw),
                                                         pixelCrc32=CRC(PIXELS))), valid=True)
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

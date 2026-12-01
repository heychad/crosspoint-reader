"""Convert a real EPUB in Chromium and pass its location map to the firmware parser."""
import argparse
import base64
import io
import json
import struct
import zipfile
import zlib
import gzip
import functools
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import re
import subprocess
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WEB = ROOT / "src/network/html"
parser = argparse.ArgumentParser()
parser.add_argument("browser")
parser.add_argument("--embedded", action="store_true")
parser.add_argument("--reader", type=Path)
parser.add_argument("--positions", type=Path)
args = parser.parse_args()

fixture = r'''
const JPEG_QUALITY=85, OVERLAP_PERCENT=5, HANDEDNESS='right', ENABLE_GRAYSCALE=true,
      ENABLE_AUTO_CROP=false, operationCancelled=false, isBatchMode=true;
const log=()=>{}, logFix=log, clearLog=log, showLog=log, logSummary=log, formatBytes=String;
const getImageState=()=>0, logImage=log, escapeHtml=String, MAX_WIDTH=480, MAX_HEIGHT=800, ACTIVE_DEVICE='X4';
const path='META-INF/x-locations.json';
const zip=new JSZip();
zip.file('mimetype','application/epub+zip');
zip.file('META-INF/container.xml','<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="OPS/book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>');
const ids=['empty','one','two'], hrefs=['empty.xhtml','a/Ch%201.xhtml','b/Ch%201.xhtml'];
const opf='<package xmlns="http://www.idpf.org/2007/opf"><metadata/><manifest>'+
  ids.map((id,i)=>'<item id="'+id+'" href="'+hrefs[i]+'" media-type="application/xhtml+xml"/>').join('')+
  '</manifest><spine>'+ids.map(id=>'<itemref idref="'+id+'"/>').join('')+'</spine></package>';
zip.file('OPS/book.opf',opf);
for (const [i,text] of ['', 'one two three', 'café 🪶 four'].entries()) {
  zip.file('OPS/'+decodeURIComponent(hrefs[i]),'<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Ignore me</title></head><body><style>body{}</style><p>'+text+'</p></body></html>');
}
async function readConvertedMap() {
  const file=new File([await zip.generateAsync({type:'uint8array'})],'Fixture.epub');
  const converted=await JSZip.loadAsync(await convertEpubFile(file));
  return converted.file(path)?.async('string');
}
async function run() {
  const {map:splitLocations, paths:splitPaths}=await checkChapterSplitting();
  if(referencePageCharacters('')!==1500 || referencePageCharacters(-3)!==1 || referencePageCharacters(10001)!==10000)
    throw Error('Page size bounds');
  const groupedOPF=opf.replace('b/Ch%201.xhtml','a/Ch%201__ci_section_002.xhtml');
  const splitMap=buildXLocationManifest(groupedOPF,'OPS/book.opf',{
    'OPS/empty.xhtml':'<body></body>', 'OPS/a/Ch 1.xhtml':'<body>alpha</body>',
    'OPS/a/Ch 1__ci_section_002.xhtml':'<body>beta</body>'},10);
  if(splitMap.chapterGroups.length!==1 || splitMap.chapterGroups[0].characterCount!==9 ||
     splitMap.spine[2].chapterGroup!==0) throw Error('Split chapter group lost');
  const json=await readConvertedMap();
  const m=JSON.parse(json);
  if(m.totalWords!==5 || m.totalCharacters!==24 || m.totalReferencePages!==3 || m.totalLocations!==2 ||
     m.spine[0].characterCount!==0 || m.spine[2].characterStart!==13) throw Error('Wrong counts: '+json);
  const saved=json.replace('"spine":','"sourceSpineMap":{"version":1},"spine":');
  zip.file(path,saved);
  if((await readConvertedMap())!==saved) throw Error('Existing map changed');
  zip.remove(path);
  zip.remove('OPS/b/Ch 1.xhtml');
  if((await readConvertedMap())!==undefined) throw Error('Missing chapter falsely mapped to same basename');
  const canvas=document.createElement('canvas');
  canvas.width=65; canvas.height=129;
  const ctx=canvas.getContext('2d');
  ctx.fillStyle='white'; ctx.fillRect(0,0,65,129);
  ctx.fillStyle='black'; ctx.fillRect(0,0,32,129);
  zip.file('OPS/cover.png',await new Promise(resolve=>canvas.toBlob(resolve)));
  zip.file('OPS/b/Ch 1.xhtml','<html xmlns="http://www.w3.org/1999/xhtml"><body><img src="../cover.png"/><img src="../cover.png"/></body></html>');
  zip.file('META-INF/crossink/pxc/obsolete.pxc2','old pixels');
  zip.file('META-INF/crossink/personal-note.txt','keep this');
  const input=new File([await zip.generateAsync({type:'uint8array'})],'Image.epub');
  const blob=await convertEpubFile(input);
  const encoded=btoa(String.fromCharCode(...new Uint8Array(await blob.arrayBuffer())));
  return JSON.stringify({locations:json, splitLocations, splitPaths, epub:encoded});
}
run().catch(e=>String(e.stack || e)).then(result=>fetch('/result',{method:'POST',body:result}));
'''

driver = r'''
#include <cassert>
#include <fstream>
#include <iterator>
#include <string>
#include "Epub/ReferencePageParser.h"
int main(int argc, char** argv) {
  std::ifstream file(argv[1]);
  const std::string json{std::istreambuf_iterator<char>(file), {}};
  ReferencePageMap map;
  ReferencePageParser parser(map, argc == 4 ? std::stoul(argv[2]) : 3);
  assert(parser.write(reinterpret_cast<const uint8_t*>(json.data()), json.size()) == json.size());
  assert(parser.finish());
  if (argc == 4) {
    assert(map.pageCount() == std::stoul(argv[3]));
    const auto middle = map.target(map.pageCount()/2);
    assert(middle && middle->spineIndex > 0 && middle->spineIndex < static_cast<int>(std::stoul(argv[2])) - 1);
    return 0;
  }
  assert(map.pageCount() == 3);
  assert(map.target(3)->spineIndex == 2 && map.target(3)->unitOffset == 7);
  assert(map.locationProgress(2, 1.f) == 1.f);
}
'''

def check_image_cache(blob):
    with zipfile.ZipFile(io.BytesIO(blob)) as book:
        prefix = 'META-INF/crossink/'
        assert book.read(prefix+'personal-note.txt') == b'keep this'
        assert prefix+'pxc/obsolete.pxc2' not in book.namelist()
        assert book.read('OPS/cover.jpg').startswith(b'\xff\xd8')
        manifest = book.read(prefix+'optimizer-v1.json')
        images = json.loads(manifest)['images']
        assert len(images) == 1 and images[0]['href'] == 'OPS/cover.jpg'
        image = images[0]
        index = book.read(prefix+'optimizer-images-v1.idx')
        assert len(index) == 240 and index[:4] == b'COIX'
        assert struct.unpack_from('<HHHH', index, 4) == (1, 32, 208, 1)
        assert struct.unpack_from('<IIII', index, 16) == (
            zlib.crc32(manifest), len(manifest), zlib.crc32(index[32:]), zlib.crc32(index[:28]))
        assert index[32:161].rstrip(b'\0').decode() == image['href']
        assert index[161:226].rstrip(b'\0').decode() == image['pxc']
        payload = book.read(image['pxc'])
        expected = (bytes(8) + bytes([255])*8 + bytes([192])) * 129
        assert struct.unpack_from('<HHBBII', index, 226) == (65, 129, 2, 0, len(payload), zlib.crc32(expected))
        assert payload[:8] == b'PXC2\x02\x01\x20\x00'
        assert struct.unpack_from('<6H3I', payload, 8) == (65,129,17,2048,2,0,len(expected),zlib.crc32(expected),len(payload))
        pixels = bytearray()
        offset = 32
        for sequence in range(2):
            codec, flags, raw_size, encoded_size, number, checksum = struct.unpack_from('<BBHHHI', payload, offset)
            assert number == sequence and flags == 0
            offset += 12
            block = payload[offset:offset+encoded_size]
            offset += encoded_size
            decoded = bytearray()
            if codec == 0:
                decoded.extend(block)
            else:
                assert codec == 2
                i = 0
                while i < len(block):
                    control = block[i]
                    i += 1
                    if control < 128:
                        decoded.extend(block[i:i+control+1])
                        i += control+1
                    else:
                        assert control != 128
                        decoded.extend([block[i]]*(257-control))
                        i += 1
            assert len(decoded) == raw_size and zlib.crc32(decoded) == checksum
            pixels.extend(decoded)
        assert offset == len(payload) and pixels == expected

with tempfile.TemporaryDirectory() as workspace:
    work = Path(workspace)
    source = WEB / "js/epub-optimizer.js"
    page = (WEB / "FilesPage.html").read_text()
    if args.embedded:
        header = (WEB / "js/epub_optimizerJs.generated.h").read_text()
        source = work / "optimizer.js"
        source.write_bytes(gzip.decompress(bytes.fromhex("".join(re.findall(r"0x([0-9a-f]{2})", header)))))
    setting = page[page.index('function referencePageCharacters('):page.index('function getCurrentUploadSettings(')]
    (work/'zip.js').write_bytes((WEB/'js/jszip.min.js').read_bytes())
    (work/'script.js').write_bytes(source.read_bytes())
    probe = work / "test.html"
    probe.write_text('<meta charset="utf-8"><input id="referenceCharactersInput" value="10"><input id="splitLongSectionsToggle" type="checkbox" checked><output></output>'
                     '<script src="/zip.js"></script><script src="/script.js"></script>'
                     '<script>const DEFAULT_UPLOAD_SETTINGS={referenceCharacters:1500};'+setting+(Path(__file__).with_name('check_chapter_splitting.js')).read_text()+fixture+'</script>')
    done = threading.Event()
    class Handler(SimpleHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            if self.path != '/result':
                self.send_error(404)
                return
            self.server.result = self.rfile.read(int(self.headers['Content-Length']))
            self.send_response(204)
            self.end_headers()
            done.set()

    with ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Handler, directory=work)) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        browser = subprocess.Popen([args.browser, '--headless', '--disable-gpu', '--disable-background-networking',
                                    '--no-first-run', f'--user-data-dir={work/"profile"}',
                                    f'http://127.0.0.1:{server.server_port}/test.html'],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            assert done.wait(30), 'Browser did not finish converting the test EPUB'
            data = server.result
            assert data.startswith(b'{'), data.decode()
        finally:
            browser.terminate()
            browser.wait(timeout=10)
            server.shutdown()
    result = json.loads(data)
    epub = base64.b64decode(result['epub'], validate=True)
    check_image_cache(epub)
    if args.reader:
        (work/'image.epub').write_bytes(epub)
        subprocess.run([args.reader, work/'image.epub', 'valid'], check=True)
    (work/'locations.json').write_text(result['locations'])
    (work/'read.cpp').write_text(driver)
    includes = ['test/reference_pages/stubs', 'lib/Epub', 'test/chapter_html_slim_parser/stubs',
                'freeink-sdk/libs/network/JsonSax/include']
    subprocess.run(['c++', '-std=c++20', *['-I'+str(ROOT/p) for p in includes], str(work/'read.cpp'),
                    str(ROOT/'lib/Epub/Epub/ReferencePageMap.cpp'),
                    str(ROOT/'freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp'), '-o', str(work/'read')],
                   check=True)
    subprocess.run([str(work/'read'), str(work/'locations.json')], check=True)
    split = result['splitLocations']
    (work/'split.json').write_text(json.dumps(split))
    if args.positions:
        (work/'paths.tsv').write_text(''.join(f'{local}\t{original}\n' for local, original in result['splitPaths']))
        subprocess.run([args.positions, work/'split.json', work/'paths.tsv'], check=True)
    subprocess.run([str(work/'read'), str(work/'split.json'), str(len(split['spine'])), str(split['totalReferencePages'])], check=True)
print('EPUB chapter splitting, contents links, footnotes, stable-page jumps, and prepared illustrations passed.')

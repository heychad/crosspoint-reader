// Exercise the actual uploader with links into and out of a long chapter.
async function checkChapterSplitting() {
  const book = new JSZip();
  const original = 'OPS/text/Long chapter.xhtml';
  const readerPath = 'text/intermediate/../Long%20chapter.xhtml';
  const ncx = 'OPS/nav/toc.ncx';
  const nav = 'OPS/nav/contents.xhtml';
  const opfPath = 'OPS/book.opf';
  const xhtml = body => '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Fixture</title></head><body>' + body + '</body></html>';
  const parse = text => new DOMParser().parseFromString(text, 'application/xml');
  const require = (ok, why) => { if (!ok) throw Error(why); };
  book.file('mimetype', 'application/epub+zip');
  book.file('META-INF/container.xml', '<container><rootfiles><rootfile full-path="OPS/book.opf"/></rootfiles></container>');
  book.file(opfPath, '<package xmlns="http://www.idpf.org/2007/opf"><metadata/><manifest>' +
    '<item id="chapter" href="'+readerPath+'" media-type="application/xhtml+xml"/>' +
    '<item id="nav" href="nav/contents.xhtml" properties="nav" media-type="application/xhtml+xml"/>' +
    '<item id="ncx" href="nav/toc.ncx" media-type="application/x-dtbncx+xml"/>' +
    '</manifest><spine toc="ncx"><itemref idref="chapter"/><itemref idref="nav" linear="no"/></spine></package>');
  const paragraphs = Array.from({length: 60}, (_, n) => '<p id="p' + n + '">' + ('word '.repeat(250)) + n + '</p>');
  const long = xhtml('<section><p id="call"><a href="#note">Footnote</a></p>' + paragraphs.join('') +
    '<aside id="note"><a href="#call">Back</a></aside></section>');
  book.file(original, long);
  book.file(nav, xhtml('<nav><a href="../text/Long%20chapter.xhtml#note">Notes</a><div xml:base="../text/"><a href="Long%20chapter.xhtml#note">Alternate</a></div></nav>'));
  book.file(ncx, '<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap><navPoint><content src="../text/Long%20chapter.xhtml#note"/></navPoint></navMap></ncx>');
  const convert = async z => JSZip.loadAsync(await convertEpubFile(new File([await z.generateAsync({type:'uint8array'})], 'Chapters.epub')));
  const content = (z, path) => z.file(path).async('string');
  const target = (from, href) => {
    const url = new URL(href, 'https://fixture.invalid/' + from);
    return [decodeURIComponent(url.pathname.slice(1)), decodeURIComponent(url.hash.slice(1))];
  };
  const optimized = await convert(book);
  const map = JSON.parse(await content(optimized, X_LOCATION_MANIFEST_PATH));
  const opf = parse(await content(optimized, opfPath));
  const spine = [...opf.getElementsByTagNameNS('*','itemref')].map(item => {
    const href = opf.getElementById(item.getAttribute('idref')).getAttribute('href');
    return target(opfPath,href)[0];
  });
  const parts = spine.slice(0,-1);
  require(parts.length >= 2 && parts[0] === original && spine.at(-1) === nav, 'Wrong split reading order');
  require(spine.every((href,i)=>map.spine[i].href===href), 'Location/spine mismatch');
  require(map.sourceSpineMap.spineCount===2 && map.sourceSpineMap.spine.at(-1).sourceSpineIndex===1 &&
    parts.every((_,i)=>map.sourceSpineMap.spine[i].sourceSpineIndex===0), 'Lost original spine positions');
  const documents = await Promise.all(parts.map(async path => parse(await content(optimized,path))));
  const ids = documents.flatMap(doc => [...doc.querySelectorAll('p[id]')].map(p=>p.id));
  require(ids.join() === ['call', ...paragraphs.map((_,i)=>'p'+i)].join(), 'Duplicated, missing, or reordered paragraphs');
  let offset = 0;
  for (const [i,doc] of documents.entries()) {
    const entry = map.sourceSpineMap.spine[i];
    const range = entry.childRanges.find(range=>range.name==='p');
    const count = doc.querySelectorAll('p[id]').length;
    require(entry.containerDepth===1 && (!count || (range.offset===offset && range.count===count)), 'Incorrect paragraph offsets');
    offset += count;
  }
  const noteIndex = documents.findIndex(doc=>doc.getElementById('note'));
  require(noteIndex>0, 'Footnote did not move');
  const notePart = parts[noteIndex];
  const noteRef = documents[0].querySelector('#call a').getAttribute('href');
  require(target(original,noteRef).join() === [notePart,'note'].join(), 'Broken footnote');
  require(target(notePart,documents[noteIndex].querySelector('#note a').getAttribute('href')).join() === [original,'call'].join(), 'Broken return link');
  for (const [path, selector, attr] of [[nav,'nav a','href'],[ncx,'content','src']]) {
    const link = parse(await content(optimized,path)).querySelector(selector).getAttribute(attr);
    require(target(path,link).join() === [notePart,'note'].join(), 'Broken contents link: ' + path);
  }
  const baseLink = parse(await content(optimized,nav)).querySelector('div a').getAttribute('href');
  require(target('OPS/text/',baseLink).join() === [notePart,'note'].join(), 'Broken XML base link');
  const again = await convert(optimized);
  require(await content(again, X_LOCATION_MANIFEST_PATH) === JSON.stringify(map), 'Reoptimization invalidated source positions');
  const toggle = document.getElementById('splitLongSectionsToggle');
  toggle.checked = false;
  require(!(await convert(book)).file(parts[1]), 'Split occurred with setting disabled');
  toggle.checked = true;
  const packageText = await content(book,opfPath);
  book.file(opfPath, packageText.replace('<metadata/>', '<metadata><meta property="rendition:layout">pre-paginated</meta></metadata>'));
  require(!(await convert(book)).file(parts[1]), 'Split a fixed-layout publication');
  book.file(opfPath, packageText);
  book.file(original,xhtml('<table><tbody>'+Array.from({length:80}, (_,i)=>'<tr><td>'+('cell '.repeat(140))+i+'</td></tr>').join('')+'</tbody></table>'));
  require(!(await convert(book)).file(parts[1]), 'Split an indivisible table');
  book.file(original,long);
  // Extra unsplit spine entries put the source map over the firmware parser limit.
  const extra = Array.from({length:300}, (_,i)=>'extra'+i);
  book.file(opfPath, packageText.replace('</manifest>',extra.map(id=>'<item id="'+id+'" href="'+id+'.xhtml" media-type="application/xhtml+xml"/>').join('')+'</manifest>')
    .replace('</spine>', extra.map(id=>'<itemref idref="'+id+'"/>').join('')+'</spine>'));
  for (const id of extra) book.file('OPS/'+id+'.xhtml',xhtml('<p>'+id+'</p>'));
  const oversized = await convert(book);
  require(!oversized.file(parts[1]) && parse(await content(oversized,original)).querySelectorAll('p[id]').length===61,
    'Published a split book without a usable source map');
  for (const id of extra) book.remove('OPS/'+id+'.xhtml');
  book.file(opfPath,packageText);
  book.file(parts[1], xhtml('<p>Reserved path</p>'));
  const colliding = await convert(book);
  require((await content(colliding,parts[1])).includes('Reserved path') &&
    !JSON.parse(await content(colliding, X_LOCATION_MANIFEST_PATH)).sourceSpineMap, 'Overwrote a colliding chapter');
  const originalParagraphs = [...parse(long).querySelectorAll('section > p')];
  const paths = documents.flatMap((doc, i) => [...doc.querySelectorAll('section > p')].map((p, j) => {
    const originalIndex = originalParagraphs.findIndex(node => node.id === p.id);
    require(originalIndex >= 0, 'Paragraph missing from original XML');
    const suffix = p.id === 'call' ? 'a[1]/text()[1].1' : 'text()[1].73';
    const xpath = (fragment, sibling) => `/body/DocFragment[${fragment}]/body/section[1]/p[${sibling}]/${suffix}`;
    return [xpath(i+1,j+1), xpath(1,originalIndex+1)];
  }));
  return {map, paths};
}

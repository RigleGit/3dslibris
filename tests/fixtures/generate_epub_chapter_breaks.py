"""EPUB whose second spine item opens with redundant forced page breaks.

div.chapter{page-break-before} > h2{page-break-before} plus margin-top and
padding-top, as in Project Gutenberg ebookmaker output. Usage: script OUTDIR.
"""
import pathlib
import sys
import zipfile

folder = pathlib.Path(sys.argv[1])
folder.mkdir(parents=True, exist_ok=True)
container = ('<?xml version="1.0"?><container version="1.0" '
             'xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
             '<rootfiles><rootfile full-path="OEBPS/content.opf" '
             'media-type="application/oebps-package+xml"/></rootfiles></container>')
package = ('<package xmlns="http://www.idpf.org/2007/opf" version="3.0" '
           'unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
           '<dc:identifier id="id">chapter-breaks</dc:identifier>'
           '<dc:title>Chapter Break Fixture</dc:title><dc:language>en</dc:language>'
           '</metadata><manifest>'
           '<item id="css" href="s.css" media-type="text/css"/>'
           '<item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="c2" href="c2.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="c3" href="c3.xhtml" media-type="application/xhtml+xml"/>'
           '</manifest><spine><itemref idref="c1"/><itemref idref="c2"/>'
           '<itemref idref="c3"/></spine></package>')
css = ('body { text-align: justify }\n'
       'div.chapter { page-break-before: always; margin-top: 4em }\n'
       'h2 { page-break-before: always; padding-top: 1em }\n')


def doc(n, body):
    return ('<?xml version="1.0" encoding="utf-8"?>'
            '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>c%d</title>'
            '<link rel="stylesheet" type="text/css" href="s.css"/></head>'
            '<body><div class="chapter"><h2>Chapter %d</h2>%s</div></body></html>'
            % (n, n, body))


def paras(tag, n):
    return ''.join('<p>%s %s</p>' % (tag, ' '.join('w%03d' % i for i in range(30)))
                   for _ in range(n))


entries = {'META-INF/container.xml': container, 'OEBPS/content.opf': package,
           'OEBPS/s.css': css, 'OEBPS/c1.xhtml': doc(1, paras('ONE', 20)),
           'OEBPS/c2.xhtml': doc(2, paras('TWO', 3)),
           'OEBPS/c3.xhtml': doc(3, paras('THREE', 3))}
with zipfile.ZipFile(folder / 'chapter-breaks.epub', 'w',
                     compression=zipfile.ZIP_STORED) as z:
    z.writestr('mimetype', 'application/epub+zip')
    for name, text in entries.items():
        z.writestr(name, text)

"""EPUB for chapters in the table of contents next to deferred spread breaks.

A document that ends mid first screen normally lends its free second screen to
a plate opening the next document. A chapter listed in the table of contents
(a document, or a fragment inside one) always starts on a new page instead.
Also checks where anchors met while a page is held end up. Usage: script OUTDIR.
"""
import pathlib
import struct
import sys
import zipfile
import zlib

folder = pathlib.Path(sys.argv[1])
folder.mkdir(parents=True, exist_ok=True)
container = ('<?xml version="1.0"?><container version="1.0" '
             'xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
             '<rootfiles><rootfile full-path="OEBPS/content.opf" '
             'media-type="application/oebps-package+xml"/></rootfiles></container>')
N = 9
package = ('<package xmlns="http://www.idpf.org/2007/opf" version="3.0" '
           'unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
           '<dc:identifier id="id">spread-toc</dc:identifier>'
           '<dc:title>Spread Toc Fixture</dc:title><dc:language>en</dc:language>'
           '</metadata><manifest>'
           '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>'
           '<item id="img" href="plate.png" media-type="image/png"/>'
           + ''.join('<item id="t%d" href="t%d.xhtml" media-type="application/xhtml+xml"/>'
                     % (i, i) for i in range(1, N + 1)) +
           '</manifest><spine>'
           + ''.join('<itemref idref="t%d"/>' % i for i in range(1, N + 1)) +
           '</spine></package>')

HEAD = ('<?xml version="1.0" encoding="utf-8"?>'
        '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head><body>')
TAIL = '</body></html>'
PLATE = '<img src="plate.png" alt=""/>'


def page(body):
    return HEAD + body + TAIL


nav = ('<?xml version="1.0" encoding="utf-8"?>'
       '<html xmlns="http://www.w3.org/1999/xhtml" '
       'xmlns:epub="http://www.idpf.org/2007/ops"><head><title>Contents</title></head>'
       '<body><nav epub:type="toc"><ol>'
       '<li><a href="t1.xhtml">One</a></li>'
       '<li><a href="t3.xhtml">Three</a></li>'
       '<li><a href="t4.xhtml">Four</a></li>'
       '<li><a href="t7.xhtml#ch">Seven</a></li>'
       '</ol></nav></body></html>')

docs = {
    # Ends mid first screen.
    't1': page('<p>ONE alpha beta gamma.</p>'),
    # Not in the TOC: the plate takes the free screen; the anchor on it is on
    # the held page.
    't2': page('<p id="merged">' + PLATE + '</p><p>TWO alpha beta gamma.</p>'),
    # In the TOC, short again.
    't3': page('<p>THREE alpha beta gamma.</p>'),
    # In the TOC, opens with a plate: a new page, the previous one keeps an
    # empty second screen.
    't4': page('<p>' + PLATE + '</p><p>FOUR alpha beta gamma.</p>'),
    't5': page('<p>FIVE alpha beta gamma.</p>'),
    # Not in the TOC, opens with text: the anchor lands on the page after the
    # held one.
    't6': page('<p id="plain">SIX alpha beta gamma.</p>'),
    # TOC fragment on a page-break-before block holding a plate.
    't7': page('<div id="ch" style="page-break-before: always">' + PLATE +
               '</div><p>SEVEN alpha beta gamma.</p>'),
    't8': page('<p>EIGHT alpha beta gamma.</p>'),
    # Not in the TOC: page-break-before plate with an anchor merges again.
    't9': page('<div id="again" style="page-break-before: always">' + PLATE +
               '</div><p>NINE alpha beta gamma.</p>'),
}


def png(width, height):
    def chunk(kind, data):
        body = kind + data
        return (struct.pack('>I', len(data)) + body +
                struct.pack('>I', zlib.crc32(body) & 0xffffffff))
    rows = (b'\x00' + b'\xff' * width) * height
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


with zipfile.ZipFile(folder / 'spread-toc.epub', 'w',
                     compression=zipfile.ZIP_STORED) as z:
    z.writestr('mimetype', 'application/epub+zip')
    z.writestr('META-INF/container.xml', container)
    z.writestr('OEBPS/content.opf', package)
    z.writestr('OEBPS/nav.xhtml', nav)
    for name, text in docs.items():
        z.writestr('OEBPS/%s.xhtml' % name, text)
    z.writestr('OEBPS/plate.png', png(600, 300))

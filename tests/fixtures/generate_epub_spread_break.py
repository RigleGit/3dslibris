"""EPUB for deferred spread breaks (#198).

Spine documents that end mid first screen and are followed by a document (or a
page-break-before block) opening with a full-page image: the image belongs on
the free second screen of the same page. Documents opening with text still
start a new page. Usage: script OUTDIR.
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
package = ('<package xmlns="http://www.idpf.org/2007/opf" version="3.0" '
           'unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
           '<dc:identifier id="id">spread-break</dc:identifier>'
           '<dc:title>Spread Break Fixture</dc:title><dc:language>en</dc:language>'
           '</metadata><manifest>'
           '<item id="img" href="plate.png" media-type="image/png"/>'
           + ''.join('<item id="d%d" href="d%d.xhtml" media-type="application/xhtml+xml"/>'
                     % (i, i) for i in range(1, 6)) +
           '</manifest><spine>'
           + ''.join('<itemref idref="d%d"/>' % i for i in range(1, 6)) +
           '</spine></package>')

HEAD = ('<?xml version="1.0" encoding="utf-8"?>'
        '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head><body>')
TAIL = '</body></html>'
PLATE = '<p><img src="plate.png" alt=""/></p>'


def page(body):
    return HEAD + body + TAIL


docs = {
    # Ends mid first screen; the next document opens with a plate.
    'd1': page('<p>ONE alpha beta gamma.</p>'),
    # Plate first, then text that ends mid screen.
    'd2': page(PLATE + '<p>TWO alpha beta gamma.</p>'),
    # Text first: starts a new page after d2.
    'd3': page('<p>THREE alpha beta gamma.</p>'),
    # A page-break-before block holding a plate follows text.
    'd4': page('<p>FOURA alpha beta.</p>'
               '<div style="page-break-before: always">' + PLATE + '</div>'
               '<p>FOURB alpha beta.</p>'),
    # page-break-before followed by text still opens a new page; the last page
    # is pending at the end of the book.
    'd5': page('<p>FIVE alpha beta.</p>'
               '<div style="page-break-before: always"><p>SIX alpha beta.</p></div>'),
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


with zipfile.ZipFile(folder / 'spread-break.epub', 'w',
                     compression=zipfile.ZIP_STORED) as z:
    z.writestr('mimetype', 'application/epub+zip')
    z.writestr('META-INF/container.xml', container)
    z.writestr('OEBPS/content.opf', package)
    for name, text in docs.items():
        z.writestr('OEBPS/%s.xhtml' % name, text)
    z.writestr('OEBPS/plate.png', png(600, 900))

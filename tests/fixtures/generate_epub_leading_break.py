"""EPUB whose document opens with Calibre's page-break artifact.

Calibre splits start each file with <span><br clear="all"/></span>. The blank
line it leaves must not push an opening plate to the second screen and leave
the first one empty. Usage: script OUTDIR.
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
           '<dc:identifier id="id">leading-break</dc:identifier>'
           '<dc:title>Leading Break Fixture</dc:title><dc:language>en</dc:language>'
           '</metadata><manifest>'
           '<item id="img" href="plate.png" media-type="image/png"/>'
           '<item id="d1" href="d1.xhtml" media-type="application/xhtml+xml"/>'
           '</manifest><spine><itemref idref="d1"/></spine></package>')
doc = ('<?xml version="1.0" encoding="utf-8"?>'
       '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head><body>'
       '<span><br clear="all"/></span>'
       '<p style="text-align: center"><img src="plate.png" alt=""/></p>'
       '<p>AFTER alpha beta gamma.</p>'
       '</body></html>')


def png(width, height):
    def chunk(kind, data):
        body = kind + data
        return (struct.pack('>I', len(data)) + body +
                struct.pack('>I', zlib.crc32(body) & 0xffffffff))
    rows = (b'\x00' + b'\xff' * width) * height
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


with zipfile.ZipFile(folder / 'leading-break.epub', 'w',
                     compression=zipfile.ZIP_STORED) as z:
    z.writestr('mimetype', 'application/epub+zip')
    z.writestr('META-INF/container.xml', container)
    z.writestr('OEBPS/content.opf', package)
    z.writestr('OEBPS/d1.xhtml', doc)
    z.writestr('OEBPS/plate.png', png(700, 576))

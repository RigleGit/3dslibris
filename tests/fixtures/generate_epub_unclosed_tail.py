"""EPUB whose chapters end with an unclosed centred <p> before </body>.

Calibre/InDesign output often closes a chapter file with
<div style="text-align: center;"><p> </body>, which expat rejects before
end("body") runs. The first chapter is a full-page cover image, as in the
Ciaphas Cain omnibuses, so the recovered tail holds only restored style
markers. Usage: script OUTDIR.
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
           '<dc:identifier id="id">unclosed-tail</dc:identifier>'
           '<dc:title>Unclosed Tail Fixture</dc:title><dc:language>en</dc:language>'
           '</metadata><manifest>'
           '<item id="img" href="cover.png" media-type="image/png"/>'
           '<item id="css" href="style.css" media-type="text/css"/>'
           '<item id="tp" href="titlepage.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="c2" href="c2.xhtml" media-type="application/xhtml+xml"/>'
           '</manifest><spine><itemref idref="tp"/><itemref idref="c1"/><itemref idref="c2"/>'
           '</spine></package>')


TAIL = ('<div style="float: none; margin: 10px 0px 10px 0px; text-align: center;">'
        '<p></body></html>')

CSS = ('.calibre { display: block; font-size: 1em; margin: 0 5pt; padding: 0; }\n'
       '._idgenobjectlayout { display: block; text-align: center; margin: 0; '
       'padding: 0; }\n'
       '.calibre1 { display: inline-block; width: 95%; margin: 0; padding: 0; }\n'
       '._idgenobjectattribute { height: auto; min-width: 95%; width: 95%; }\n')


def titlepage():
    return ('<?xml version="1.0" encoding="utf-8"?>'
            '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Cover</title>'
            '<style type="text/css">body { text-align: center; padding: 0pt; '
            'margin: 0pt; }</style></head><body><div>'
            '<svg xmlns="http://www.w3.org/2000/svg" '
            'xmlns:xlink="http://www.w3.org/1999/xlink" version="1.1" '
            'width="100%" height="100%" viewBox="0 0 600 900" '
            'preserveAspectRatio="none"><image width="600" height="900" '
            'xlink:href="cover.png"/></svg></div>' + TAIL)


def cover():
    return ('<?xml version="1.0" encoding="utf-8"?>'
            '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>c1</title>'
            '<link rel="stylesheet" type="text/css" href="style.css"/></head>'
            '<body class="calibre">\n\t\t<div class="_idgenobjectlayout">\n'
            '\t\t\t<div class="calibre1">\n'
            '\t\t\t\t<img class="_idgenobjectattribute" src="cover.png" alt=""/>\n'
            '\t\t\t</div>\n\t\t</div>\n\t' + TAIL)


def doc(n):
    words = ' '.join('w%03d' % i for i in range(30))
    paras = ''.join('<p>CH%d %s</p>' % (n, words) for _ in range(3))
    return ('<?xml version="1.0" encoding="utf-8"?>'
            '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>c%d</title></head>'
            '<body style="text-align: justify"><h2>Chapter %d</h2>%s'
            % (n, n, paras) + TAIL)


def png(width, height):
    """Plain white greyscale PNG; its size makes the cover fill a page."""
    def chunk(kind, data):
        body = kind + data
        return (struct.pack('>I', len(data)) + body +
                struct.pack('>I', zlib.crc32(body) & 0xffffffff))
    rows = (b'\x00' + b'\xff' * width) * height
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


entries = {'META-INF/container.xml': container, 'OEBPS/content.opf': package,
           'OEBPS/titlepage.xhtml': titlepage(),
           'OEBPS/c1.xhtml': cover(), 'OEBPS/c2.xhtml': doc(2),
           'OEBPS/style.css': CSS}
with zipfile.ZipFile(folder / 'unclosed-tail.epub', 'w',
                     compression=zipfile.ZIP_STORED) as z:
    z.writestr('mimetype', 'application/epub+zip')
    for name, text in entries.items():
        z.writestr(name, text)
    z.writestr('OEBPS/cover.png', png(600, 900))

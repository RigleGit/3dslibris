#!/usr/bin/env python3
"""Regenerate the KF8/AZW3 fixtures with calibre (developer tool only).

Host tests never run this: they read the committed outputs.
Generated with calibre 9.16 (ebook-convert). Usage:
  python3 generate_kf8_fixtures.py [path/to/ebook-convert]
Outputs next to this file: kf8-book.azw3 (KF8 only), kf8-book-both.mobi
(combo MOBI7+KF8), kf8-book-old.mobi (MOBI7 only), kf8-book-uncompressed.azw3,
plus kf8-book.flow0.html and kf8-book.golden.txt: what calibre's own KF8
reader (kf8_golden.py, run with calibre-debug) makes of kf8-book.azw3, the
independent oracle of tests/test_mobi_kf8.cpp. Regenerate everything together:
calibre output is not byte-stable between runs.
Source assets live in src/ (cover.jpg, ornament.jpg).
"""
import pathlib
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
CONVERT = sys.argv[1] if len(sys.argv) > 1 else \
    '/Applications/calibre.app/Contents/MacOS/ebook-convert'
DEBUG = str(pathlib.Path(CONVERT).with_name('calibre-debug'))

WORDS = ' '.join('lorem%03d' % i for i in range(1, 700))


def chapter(num, title, extra=''):
    return ('<?xml version="1.0" encoding="utf-8"?>\n'
            '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title>'
            '<link rel="stylesheet" type="text/css" href="style.css"/></head>'
            '<body><h1 id="top%d">%s</h1><p>CHAPTER%dSTART %s</p>%s'
            '<p>CHAPTER%dEND</p></body></html>' % (title, num, title, num,
                                                   WORDS, extra, num))


def build_epub(path):
    ch1_extra = ('<p>See <a href="chapter2.xhtml#sec">the second chapter marker'
                 '</a> for more.</p><p><img src="ornament.jpg" alt="ornament"/>'
                 '</p><p>Café &amp; tea KF8TEXT</p>')
    ch2_extra = '<h2 id="sec">Section Marker</h2><p>SECTIONBODY here.</p>'
    chapters = [('chapter1.xhtml', chapter(1, 'Chapter One', ch1_extra)),
                ('chapter2.xhtml', chapter(2, 'Chapter Two', ch2_extra)),
                ('chapter3.xhtml', chapter(3, 'Chapter Three'))]
    manifest = ''.join('<item id="c%d" href="%s" media-type="application/xhtml+xml"/>'
                       % (i, n) for i, (n, _) in enumerate(chapters, 1))
    spine = ''.join('<itemref idref="c%d"/>' % i for i in range(1, 4))
    navpts = ''.join(
        '<navPoint id="n%d" playOrder="%d"><navLabel><text>%s</text></navLabel>'
        '<content src="%s"/></navPoint>' % (i, i, t, n)
        for i, (n, t) in enumerate(
            [('chapter1.xhtml', 'Chapter One'),
             ('chapter2.xhtml', 'Chapter Two'),
             ('chapter3.xhtml', 'Chapter Three')], 1))
    opf = ('<?xml version="1.0" encoding="utf-8"?>'
           '<package xmlns="http://www.idpf.org/2007/opf" version="2.0" '
           'unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/" '
           'xmlns:opf="http://www.idpf.org/2007/opf">'
           '<dc:title>KF8 Fixture Book</dc:title><dc:creator>Rigle Test</dc:creator>'
           '<dc:language>en</dc:language><dc:identifier id="id">kf8-fixture</dc:identifier>'
           '<meta name="cover" content="cover"/></metadata><manifest>'
           '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>'
           '<item id="css" href="style.css" media-type="text/css"/>'
           '<item id="cover" href="cover.jpg" media-type="image/jpeg"/>'
           '<item id="orn" href="ornament.jpg" media-type="image/jpeg"/>'
           + manifest + '</manifest><spine toc="ncx">' + spine + '</spine></package>')
    ncx = ('<?xml version="1.0" encoding="utf-8"?><ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" '
           'version="2005-1"><head/><docTitle><text>KF8 Fixture Book</text></docTitle>'
           '<navMap>' + navpts + '</navMap></ncx>')
    with zipfile.ZipFile(path, 'w') as z:
        z.writestr('mimetype', 'application/epub+zip', zipfile.ZIP_STORED)
        z.writestr('META-INF/container.xml',
                   '<?xml version="1.0"?><container version="1.0" '
                   'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
                   '<rootfile full-path="content.opf" media-type="application/oebps-package+xml"/>'
                   '</rootfiles></container>')
        z.writestr('content.opf', opf)
        z.writestr('toc.ncx', ncx)
        z.writestr('style.css', 'h1{text-align:center}p{margin:0}')
        for n, body in chapters:
            z.writestr(n, body)
        z.write(HERE / 'src' / 'cover.jpg', 'cover.jpg')
        z.write(HERE / 'src' / 'ornament.jpg', 'ornament.jpg')


def convert(src, name, *args):
    subprocess.check_call([CONVERT, str(src), str(HERE / name), *args],
                          stdout=subprocess.DEVNULL)


with tempfile.TemporaryDirectory() as tmp:
    epub = pathlib.Path(tmp) / 'kf8-book.epub'
    build_epub(epub)
    convert(epub, 'kf8-book.azw3')
    convert(epub, 'kf8-book-both.mobi', '--mobi-file-type', 'both')
    convert(epub, 'kf8-book-old.mobi', '--mobi-file-type', 'old')
    convert(epub, 'kf8-book-uncompressed.azw3', '--dont-compress')

# The oracle reads the book just written and needs the same calibre.
subprocess.check_call([DEBUG, str(HERE / 'kf8_golden.py'),
                       str(HERE / 'kf8-book.azw3'), str(HERE / 'kf8-book')],
                      stdout=subprocess.DEVNULL)

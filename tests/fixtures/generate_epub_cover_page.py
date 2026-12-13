"""EPUB whose first spine item is a page-break-after SVG cover (ebookmaker style).

Second item is plain text. Usage: script OUTDIR.
"""
import base64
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
           '<dc:identifier id="id">cover-page</dc:identifier>'
           '<dc:title>Cover Page Fixture</dc:title><dc:language>en</dc:language>'
           '</metadata><manifest>'
           '<item id="css" href="s.css" media-type="text/css"/>'
           '<item id="img" href="cover.png" media-type="image/png"/>'
           '<item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="c2" href="c2.xhtml" media-type="application/xhtml+xml"/>'
           '</manifest><spine><itemref idref="c1"/><itemref idref="c2"/></spine></package>')
css = ('.cover { page-break-after: always; height: 100% }\n'
       'section.head { page-break-after: always }\n')
png = base64.b64decode(
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA'
    '60e6kgAAAABJRU5ErkJggg==')
c1 = ('<?xml version="1.0" encoding="utf-8"?>'
      '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Cover</title>'
      '<link rel="stylesheet" type="text/css" href="s.css"/></head><body>'
      '<div class="cover"><svg xmlns="http://www.w3.org/2000/svg" '
      'xmlns:xlink="http://www.w3.org/1999/xlink" height="100%" width="100%" '
      'viewBox="0 0 750 1000" preserveAspectRatio="xMidYMid meet" version="1.1">'
      '<image width="750" height="1000" xlink:href="cover.png"/></svg></div>'
      '</body></html>')
c2 = ('<?xml version="1.0" encoding="utf-8"?>'
      '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Text</title>'
      '<link rel="stylesheet" type="text/css" href="s.css"/></head><body>'
      '<section class="head"><p>FRONTTEXT %s</p></section></body></html>'
      % ' '.join('w%03d' % i for i in range(20)))
with zipfile.ZipFile(folder / 'cover-page.epub', 'w',
                     compression=zipfile.ZIP_STORED) as z:
    z.writestr('mimetype', 'application/epub+zip')
    z.writestr('META-INF/container.xml', container)
    z.writestr('OEBPS/content.opf', package)
    z.writestr('OEBPS/s.css', css)
    z.writestr('OEBPS/cover.png', png)
    z.writestr('OEBPS/c1.xhtml', c1)
    z.writestr('OEBPS/c2.xhtml', c2)

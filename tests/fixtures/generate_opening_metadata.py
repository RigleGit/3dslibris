"""Books whose metadata has more than one title or author."""
import pathlib
import struct
import sys
import zipfile

folder = pathlib.Path(sys.argv[1])
folder.mkdir(parents=True, exist_ok=True)
words = ' '.join('word%03d' % i for i in range(300))

with zipfile.ZipFile(folder / 'two.epub', 'w') as z:
    z.writestr('mimetype', 'application/epub+zip')
    z.writestr('META-INF/container.xml',
               '<container><rootfiles><rootfile full-path="book.opf"/></rootfiles></container>')
    z.writestr('book.opf',
               '<package xmlns:dc="http://purl.org/dc/elements/1.1/"><metadata>'
               '<dc:title> First title </dc:title><dc:title>Second title</dc:title>'
               '<dc:creator>Ann Alpha</dc:creator><dc:creator>Bob Beta</dc:creator>'
               '<dc:subject>History</dc:subject><dc:subject>Travel</dc:subject>'
               '</metadata><manifest><item id="c" href="c.xhtml" '
               'media-type="application/xhtml+xml"/></manifest>'
               '<spine><itemref idref="c"/></spine></package>')
    z.writestr('c.xhtml', '<html><body><h1>One</h1><p>%s</p></body></html>' % words)


def exth_record(kind, value):
    value = value.encode('utf-8')
    return struct.pack('>II', kind, 8 + len(value)) + value


text = ('<html><body><h1>One</h1><p>%s</p></body></html>' % words).encode()
records = [bytes([len(text[i:i + 8])]) + text[i:i + 8] for i in range(0, len(text), 8)]
items = [exth_record(100, 'Ann Alpha'), exth_record(100, 'Bob Beta'),
         exth_record(503, 'Updated title')]
exth = b'EXTH' + struct.pack('>II', 12 + sum(map(len, items)), len(items)) + b''.join(items)
title = b'Header title'
record0 = bytearray(248)
struct.pack_into('>HHIHHHH', record0, 0, 2, 0, len(text), 1, 4096, 0, 0)
record0[16:20] = b'MOBI'
struct.pack_into('>5I', record0, 20, 232, 2, 65001, 1234, 6)
struct.pack_into('>II', record0, 84, 248 + len(exth), len(title))
struct.pack_into('>I', record0, 104, 6)
struct.pack_into('>I', record0, 108, 0xffffffff)
struct.pack_into('>I', record0, 144, 0x40)
struct.pack_into('>I', record0, 244, 0xffffffff)
record0 += exth + title + b'\0'
all_records = [bytes(record0), b''.join(records)]
header = bytearray(78)
header[60:68] = b'BOOKMOBI'
struct.pack_into('>H', header, 76, len(all_records))
cursor = 78 + 8 * len(all_records) + 2
table = bytearray()
for uid, record in enumerate(all_records, 1):
    table += struct.pack('>IB', cursor, 0) + uid.to_bytes(3, 'big')
    cursor += len(record)
(folder / 'two.mobi').write_bytes(bytes(header + table + b'\0\0') + b''.join(all_records))

(folder / 'late.fb2').write_text(
    '<?xml version="1.0" encoding="utf-8"?><FictionBook><description><title-info>'
    '<book-title>Real title</book-title></title-info></description>'
    '<body><section><p>%s</p></section></body></FictionBook>' % words)

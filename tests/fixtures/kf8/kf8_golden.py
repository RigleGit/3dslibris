# Run with calibre-debug: calibre-debug kf8_golden.py book.azw3 out_dir
# Writes what calibre's own KF8 reader makes of a book, as the independent
# oracle for tests/test_mobi_kf8.cpp (no production code of ours is involved).
import re
import sys
from calibre.ebooks.mobi.reader.mobi6 import MobiReader
from calibre.ebooks.mobi.reader.mobi8 import Mobi8Reader
from calibre.ebooks.mobi.reader.ncx import read_ncx
from calibre.utils.logging import default_log

src, out = sys.argv[1], sys.argv[2]
with open(src, 'rb') as f:
    mr = MobiReader(f, default_log)
    h = mr.book_header
    assert h.mobi_version == 8
    mr.kf8_type = 'standalone'
    r8 = Mobi8Reader(mr, default_log)
    r8.kf8_sections = mr.sections
    mr.extract_text()
    r8.read_indices()
    r8.build_parts()
    with open(out + '.flow0.html', 'wb') as g:
        g.write(b''.join(r8.parts))
    lines = ['first_image %d' % h.first_image_index,
             'header %d %d %d %d %d' % (h.skelidx, h.dividx, h.fdstidx, h.fdstcnt, h.ncxidx)]
    for m in re.finditer(rb'kindle:embed:([0-9A-V]+)', b''.join(r8.parts)):
        lines.append('embed %d' % int(m.group(1), 32))
    for s in r8.files:
        lines.append('skel %d %d %d' % (s.start_position, s.length, s.divtbl_count))
    for e in r8.elems:
        lines.append('chunk %d %d' % (e.insert_pos, e.length))
    for e in read_ncx(mr.sections, h.ncxidx, h.codec):
        lines.append('ncx %d %d %s' % (e['pos_fid'][0], e['pos_fid'][1], e['text']))
    with open(out + '.golden.txt', 'w') as g:
        g.write('\n'.join(lines) + '\n')

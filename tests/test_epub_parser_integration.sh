set -eu
source "$(dirname "$0")/test_build.sh"
source "$TEST_ROOT/tests/mupdf_bidi_host.sh"

CC_BIN="${CC:-cc}"
CXX_BIN="${CXX:-c++}"

# Zlib and minizip must be compiled separately since test_build.sh does not
# include them in THIRD_PARTY_OBJS.  Zlib is vendored inside the MuPDF tree.
ZLIB_DIR="$TEST_ROOT/third_party/mupdf/thirdparty/zlib"
MINIZIP_DIR="$ZLIB_DIR/contrib/minizip"

_build_zlib_objs() {
  local -a objs
  objs=()
  for f in inflate inftrees inffast zutil adler32 crc32; do
    local src="$ZLIB_DIR/${f}.c"
    local obj="$TEST_OUTDIR/zlib_${f}.o"
    if [ -f "$src" ] && [ ! -f "$obj" ]; then
      # shellcheck disable=SC2086
      "$CC_BIN" -std=c99 ${CFLAGS:-} -I"$ZLIB_DIR" -c "$src" -o "$obj"
    fi
    [ -f "$obj" ] && objs+=("$obj")
  done
  for f in unzip ioapi; do
    local src="$MINIZIP_DIR/${f}.c"
    local obj="$TEST_OUTDIR/minizip_${f}.o"
    if [ -f "$src" ] && [ ! -f "$obj" ]; then
      # shellcheck disable=SC2086
      "$CC_BIN" -std=c99 ${CFLAGS:-} -I"$ZLIB_DIR" -I"$ZLIB_DIR/contrib" -c "$src" -o "$obj"
    fi
    [ -f "$obj" ] && objs+=("$obj")
  done
  for obj in "${objs[@]}"; do
    printf '%s\n' "$obj"
  done
}

ZLIB_MINIZIP_OBJS=()
while IFS= read -r obj; do
  [ -n "$obj" ] || continue
  ZLIB_MINIZIP_OBJS+=("$obj")
done <<EOF
$(_build_zlib_objs)
EOF

expat_objs_list="$(_build_expat_objs)" || exit 1
EXPAT_OBJS=()
while IFS= read -r obj; do
  [ -n "$obj" ] && EXPAT_OBJS+=("$obj")
done <<EOF
$expat_objs_list
EOF

# tests/stubs MUST precede include/ so stub ui/text.h and shared/main.h
# override the FreeType-dependent real headers.
# No book_parser.cpp: the EPUB test drives epub_parser::Preparation directly,
# avoiding the full format dispatch table and other format parsers.
"$CXX_BIN" -std=c++11 -DunzLocateFile=ObserveTocLocate \
  ${CXXFLAGS:-} \
  -DDSLIBRIS_HOST_TEST \
  "-I$TEST_ROOT/tests/stubs" \
  "-I$TEST_ROOT/include" \
  "-I$TEST_ROOT/third_party/utf8proc" \
  "-I$TEST_ROOT/third_party/libunibreak/src" \
  "-I$ZLIB_DIR" \
  "-I$ZLIB_DIR/contrib" \
  "-I$TEST_ROOT/third_party/stb" \
  -DTEST_FIXTURES_DIR=\""$TEST_ROOT/tests/fixtures"\" \
  "$TEST_ROOT/tests/test_epub_parser_integration.cpp" \
  "$TEST_ROOT/tests/stubs/book_fixed_layout_resume_stub.cpp" \
  "$TEST_ROOT/tests/stubs/book_fixed_layout_stubs.cpp" \
  "$TEST_ROOT/tests/stubs/book_inline_image_stub.cpp" \
  "$TEST_ROOT/tests/stubs/epub_cover_stub.cpp" \
  "${MUPDF_BIDI_HOST[@]}" \
  "$TEST_ROOT/source/book/book.cpp" \
  "$TEST_ROOT/source/book/book_xml_parser.cpp" \
  "$TEST_ROOT/source/book/book_xml_parser_support.cpp" \
  "$TEST_ROOT/source/book/book_xml_table_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_heading_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_image_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_anchor_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_flow_emission.cpp" \
  "$TEST_ROOT/source/book/book_xml_screen_advance.cpp" \
  "$TEST_ROOT/source/book/book_xml_element_style.cpp" \
  "$TEST_ROOT/source/book/book_xml_inline_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_block_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_fb2_handler.cpp" \
  "$TEST_ROOT/source/book/book_xml_block_utils.cpp" \
  "$TEST_ROOT/source/book/book_xml_css_resolver.cpp" \
  "$TEST_ROOT/source/book/book_xml_css_style_utils.cpp" \
  "$TEST_ROOT/source/book/book_xml_css_inline_style.cpp" \
  "$TEST_ROOT/source/book/book_xml_flow_layout.cpp" \
  "$TEST_ROOT/source/book/book_xml_hidden_utils.cpp" \
  "$TEST_ROOT/source/book/book_xml_list_utils.cpp" \
  "$TEST_ROOT/source/book/book_xml_parser_style_utils.cpp" \
  "$TEST_ROOT/source/book/book_xml_table_utils.cpp" \
  "$TEST_ROOT/source/book/book_xml_text_emit.cpp" \
  "$TEST_ROOT/source/book/bidi_line_order.cpp" \
  "$TEST_ROOT/source/book/paragraph_direction.cpp" \
  "$TEST_ROOT/source/book/book_xml_justify_plan.cpp" \
  "$TEST_ROOT/source/shared/hyphenation.cpp" \
  "$TEST_ROOT/source/book/book_open_index.cpp" \
  "$TEST_ROOT/source/book/epub_css_class_map.cpp" \
  "$TEST_ROOT/source/book/epub_css_tokenizer.cpp" \
  "$TEST_ROOT/source/book/heading_layout.cpp" \
  "$TEST_ROOT/source/book/inline_image_layout.cpp" \
  "$TEST_ROOT/source/book/inline_image_page_layout_utils.cpp" \
  "$TEST_ROOT/source/book/inline_image_screen_layout.cpp" \
  "$TEST_ROOT/source/book/page.cpp" \
  "$TEST_ROOT/source/book/page_alignment_utils.cpp" \
  "$TEST_ROOT/source/book/book_renderer.cpp" \
  "$TEST_ROOT/source/book/layout_reflow.cpp" \
  "$TEST_ROOT/source/core/parse.cpp" \
  "$TEST_ROOT/source/core/stb_image_impl.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_parser.cpp" \
  "$TEST_ROOT/source/formats/epub/epub.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_stylesheet_utils.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_manifest.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_toc.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_zip_utils.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_ncx_parser.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_package_toc_utils.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_toc_diag_utils.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_toc_package_loader_utils.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_toc_title_match_utils.cpp" \
  "$TEST_ROOT/source/formats/epub/epub_page_cache.cpp" \
  "$TEST_ROOT/source/formats/common/reflow_block_cache.cpp" \
  "$TEST_ROOT/source/formats/common/page_cache_codec.cpp" \
  "$TEST_ROOT/source/formats/common/plain_parser.cpp" \
  "$TEST_ROOT/source/formats/common/plain_text_stream.cpp" \
  "$TEST_ROOT/source/formats/common/plain_text_perf_utils.cpp" \
  "$TEST_ROOT/source/formats/common/text_helpers.cpp" \
  "$TEST_ROOT/source/formats/common/xml_book_parser.cpp" \
  "$TEST_ROOT/source/formats/fb2/fb2_source.cpp" \
  "$TEST_ROOT/source/formats/common/xml_parse_utils.cpp" \
  "$TEST_ROOT/source/formats/common/file_read_utils.cpp" \
  "$TEST_ROOT/source/formats/common/binary_io_utils.cpp" \
  "$TEST_ROOT/source/formats/common/book_meta_cache.cpp" \
  "$TEST_ROOT/source/formats/common/page_cache_utils.cpp" \
  "$TEST_ROOT/source/formats/common/html_entity_utils.cpp" \
  "$TEST_ROOT/source/formats/common/href_normalization.cpp" \
  "$TEST_ROOT/source/formats/common/page_text_extract_utils.cpp" \
  "$TEST_ROOT/source/formats/common/epub_image_utils.cpp" \
  "$TEST_ROOT/source/formats/common/zip_read_utils.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_page_cache.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_kf8_sniff.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_heading_markers.cpp" \
  "$TEST_ROOT/source/reader/inline_link_utils.cpp" \
  "$TEST_ROOT/source/reader/footnote_utils.cpp" \
  "$TEST_ROOT/source/shared/string_utils.cpp" \
  "$TEST_ROOT/source/shared/debug_log.cpp" \
  "$TEST_ROOT/source/shared/text_layout_utils.cpp" \
  "$TEST_ROOT/source/shared/text_unicode_utils.cpp" \
  "$TEST_ROOT/source/shared/text_bidi_utils.cpp" \
  "$TEST_ROOT/source/shared/text_arabic_shaping.cpp" \
  "$TEST_ROOT/source/shared/open_cancel_poll.cpp" \
  "$TEST_ROOT/source/shared/open_cancel_poll_utils.cpp" \
  "$TEST_ROOT/source/shared/app_flow_utils.cpp" \
  "$TEST_ROOT/source/shared/utf8_utils.cpp" \
  "$TEST_ROOT/source/shared/cover_decode_utils.cpp" \
  "$TEST_ROOT/source/shared/ico_image_utils.cpp" \
  "$TEST_ROOT/source/shared/image_scale_utils.cpp" \
  "${THIRD_PARTY_OBJS[@]}" \
  "${EXPAT_OBJS[@]}" \
  "${ZLIB_MINIZIP_OBJS[@]}" \
  ${LDFLAGS:-} \
  -lz \
  -o "$TEST_OUTDIR/test_epub_parser_integration"

export TEST_EPUB_NAV_PATH="$TEST_OUTDIR/nav-spine-anchors.epub"
export TEST_EPUB_PROXY_PATH="$TEST_OUTDIR/toc-proxy-targets.epub"
export TEST_EPUB_NCX_FALLBACK_PATH="$TEST_OUTDIR/ncx-fallback.epub"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_NAV_PATH" "$TEST_EPUB_PROXY_PATH" "$TEST_EPUB_NCX_FALLBACK_PATH" <<'PYFIXTURE'
import sys
import zipfile

with zipfile.ZipFile(sys.argv[1]) as original:
    files = {name: original.read(name) for name in original.namelist()}
opf = files['OEBPS/content.opf'].decode()
# Manifest order deliberately differs from the reading spine.
first = '<item id="ch1"    href="chapter1.xhtml" media-type="application/xhtml+xml"/>'
second = '<item id="ch2"    href="chapter2.xhtml" media-type="application/xhtml+xml"/>'
opf = opf.replace(first, '__FIRST__').replace(second, first).replace('__FIRST__', second)
files['OEBPS/content.opf'] = opf.encode()
files['OEBPS/nav.xhtml'] = b'''<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><ol>
<li><a href="chapter2.xhtml#final">Final navigation label</a></li>
<li><a href="chapter1.xhtml#start">First navigation label</a></li>
<li><a href="chapter1.xhtml#later">Second navigation label</a></li>
</ol></nav></body></html>'''
filler = '<p>' + ('Filler for pagination and anchor separation. ' * 20) + '</p>'
files['OEBPS/chapter1.xhtml'] = ('<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Document A</title></head><body>'
    '<h1 id="start">Body heading A</h1>' + filler * 15 +
    '<h1 id="later">Body heading B</h1><p>Second target text.</p></body></html>').encode()
files['OEBPS/chapter2.xhtml'] = b'<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Document B</title></head><body><h1 id="final">Body heading C</h1><p>Final target text.</p></body></html>'
with zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
# A missing NAV entry must not hide a valid NCX.  Keep the manifest reference
# intact and give the NCX independent labels and fragment targets.
fallback = dict(files)
del fallback['OEBPS/nav.xhtml']
fallback['OEBPS/toc.ncx'] = b'''<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>
<navPoint id="a"><navLabel><text>NCX first</text></navLabel><content src="chapter1.xhtml#start"/></navPoint>
<navPoint id="b"><navLabel><text>NCX later</text></navLabel><content src="chapter1.xhtml#later"/></navPoint>
<navPoint id="c"><navLabel><text>NCX final</text></navLabel><content src="chapter2.xhtml#final"/></navPoint>
</navMap></ncx>'''
import xml.parsers.expat
xml.parsers.expat.ParserCreate().Parse(fallback['OEBPS/toc.ncx'], True)
with zipfile.ZipFile(sys.argv[4], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in fallback.items():
        generated.writestr(name, contents)
with zipfile.ZipFile(sys.argv[4]) as generated:
    assert generated.testzip() is None and 'OEBPS/nav.xhtml' not in generated.namelist()
# Reuse the same real content but route NAV through an index document.
proxy_opf = files['OEBPS/content.opf'].decode().replace('</manifest>',
    '<item id="proxy" href="index.xhtml" media-type="application/xhtml+xml"/></manifest>')
assert '<spine toc="ncx">' in proxy_opf
proxy_opf = proxy_opf.replace('<spine toc="ncx">', '<spine toc="ncx"><itemref idref="proxy"/>')
files['OEBPS/content.opf'] = proxy_opf.encode()
links = [('proxy-anchor', 'chapter1.xhtml#later', 'Proxy anchor label'),
         ('proxy-document', 'chapter2.xhtml', 'Proxy document label'),
         ('proxy-fragment', 'chapter1.xhtml#zz-absent-fragment', 'Proxy fragment label'),
         ('proxy-unmatched', 'missing.xhtml#never-seen', 'Proxy unmatched label')]
files['OEBPS/nav.xhtml'] = ('<html xmlns="http://www.w3.org/1999/xhtml" '
    'xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><ol>' +
    ''.join('<li><a href="index.xhtml#%s">%s</a></li>' % (key, label)
            for key, target, label in links) + '</ol></nav></body></html>').encode()
files['OEBPS/index.xhtml'] = ('<html xmlns="http://www.w3.org/1999/xhtml"><body>' +
    ''.join('<p><a id="%s" href="%s">%s</a></p>' % (key, target, label)
            for key, target, label in links) + '</body></html>').encode()
import xml.parsers.expat
for name, content in files.items():
    if name.endswith(('.xhtml', '.opf')):
        xml.parsers.expat.ParserCreate().Parse(content, True)
with zipfile.ZipFile(sys.argv[3], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
with zipfile.ZipFile(sys.argv[3]) as generated:
    assert generated.testzip() is None
PYFIXTURE

export TEST_EPUB_EMPTY_LAST_PATH="$TEST_OUTDIR/empty-last-document.epub"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_EMPTY_LAST_PATH" <<'PYEMPTY'
import sys
import zipfile

# A normal chapter that fills several pages, then a listed document without
# any visible content.
with zipfile.ZipFile(sys.argv[1]) as original:
    files = {name: original.read(name) for name in original.namelist()}
head = '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title></head><body>'
paragraph = '<p>' + 'Words that fill the pages of the chapter. ' * 20 + '</p>'
files['OEBPS/chapter1.xhtml'] = (
    head % 'Chapter' + '<h1>Chapter</h1>' + paragraph * 30 + '</body></html>').encode()
files['OEBPS/chapter2.xhtml'] = (head % 'Back cover' + '<div></div></body></html>').encode()
with zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
PYEMPTY

export TEST_EPUB_UNCLOSED_PATH="$TEST_OUTDIR/unclosed-tags.epub"
python3 - "$TEST_EPUB_UNCLOSED_PATH" <<'PYUNCLOSED'
import sys
import zipfile
import xml.parsers.expat

# Three chapters whose XHTML ends in unclosed tags (expat TAG_MISMATCH at
# </body>), listed by an NCX. Chapter one spans several pages, so the others
# only resolve if the trailing content of an erroring document is kept.
container = ('<?xml version="1.0"?><container version="1.0" '
             'xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles>'
             '<rootfile full-path="OEBPS/content.opf" '
             'media-type="application/oebps-package+xml"/></rootfiles></container>')
names = ['one', 'two', 'three']
opf = ('<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="2.0" '
       'unique-identifier="uid"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
       '<dc:title>Unclosed Tags</dc:title><dc:identifier id="uid">unclosed</dc:identifier>'
       '<dc:language>en</dc:language></metadata><manifest>'
       '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>' +
       ''.join('<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>' % (n, n)
               for n in names) +
       '</manifest><spine toc="ncx">' +
       ''.join('<itemref idref="%s"/>' % n for n in names) + '</spine></package>')
ncx = ('<?xml version="1.0"?><ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">'
       '<head/><docTitle><text>Unclosed Tags</text></docTitle><navMap>' +
       ''.join('<navPoint id="n%d" playOrder="%d"><navLabel><text>Chapter %s</text></navLabel>'
               '<content src="%s.xhtml"/></navPoint>' % (i, i + 1, n, n)
               for i, n in enumerate(names)) + '</navMap></ncx>')
filler = '<p>' + ('Filler sentence for pagination. ' * 20) + '</p>'
def chapter(n, body):
    return ('<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title></head><body>'
            '<h1>START-%s</h1>%s<div class="tail"><p> </body></html>' % (n, n.upper(), body))
docs = {'one': chapter('one', filler * 12), 'two': chapter('two', '<p>Short two.</p>'),
        'three': chapter('three', '<p>Short three.</p>')}
for text in docs.values():
    try:
        xml.parsers.expat.ParserCreate().Parse(text, True)
    except xml.parsers.expat.ExpatError:
        pass
    else:
        raise AssertionError('chapter must contain an XML error')
with zipfile.ZipFile(sys.argv[1], 'w', compression=zipfile.ZIP_DEFLATED) as out:
    out.writestr('mimetype', 'application/epub+zip', compress_type=zipfile.ZIP_STORED)
    out.writestr('META-INF/container.xml', container)
    out.writestr('OEBPS/content.opf', opf)
    out.writestr('OEBPS/toc.ncx', ncx)
    for n in names:
        out.writestr('OEBPS/%s.xhtml' % n, docs[n])
PYUNCLOSED

export TEST_EPUB_CSS_PATH="$TEST_OUTDIR/css-encoded-href.epub"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_CSS_PATH" <<'PYCSS'
import sys
import zipfile

# Stylesheet links are URLs: %20 is a space and %2520 a literal "%20".
with zipfile.ZipFile(sys.argv[1]) as original:
    files = {name: original.read(name) for name in original.namelist()}
files['OEBPS/chapter1.xhtml'] = b'''<html xmlns="http://www.w3.org/1999/xhtml"><head><title>Css</title>
<link rel="stylesheet" type="text/css" href="./Styles/../Styles/my%20style.css"/>
<link rel="stylesheet" type="text/css" href="Styles/a%2520b.css"/></head><body>
<p class="space">HIDDENSPACE</p><p class="percent">HIDDENPERCENT</p><p>SHOWN</p></body></html>'''
files['OEBPS/Styles/my style.css'] = b'.space { display: none; }'
files['OEBPS/Styles/a%20b.css'] = b'.percent { display: none; }'
with zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
PYCSS

# A part and its first chapter in one document, and a line written twice.
export TEST_EPUB_SHARED_PAGE_PATH="$TEST_OUTDIR/shared-page.epub"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_SHARED_PAGE_PATH" <<'PYSHARED'
import sys
import zipfile

with zipfile.ZipFile(sys.argv[1]) as original:
    files = {name: original.read(name) for name in original.namelist()}
def point(title, src, children=''):
    return ('<navPoint><navLabel><text>%s</text></navLabel><content src="%s"/>%s</navPoint>'
            % (title, src, children))
del files['OEBPS/nav.xhtml']
files['OEBPS/toc.ncx'] = ('<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>' +
    point('Part', 'chapter1.xhtml', point('One', 'chapter1.xhtml')) +
    point('Two', 'chapter2.xhtml') + point('Two', 'chapter2.xhtml') +
    '</navMap></ncx>').encode()
with zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
PYSHARED

# NAV lines out of spine order, two of them with the same link.
export TEST_EPUB_SAME_LINK_PATH="$TEST_OUTDIR/same-link.epub"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_SAME_LINK_PATH" <<'PYSAME'
import sys
import zipfile

with zipfile.ZipFile(sys.argv[1]) as original:
    files = {name: original.read(name) for name in original.namelist()}
links = [('chapter2.xhtml', 'Two'), ('chapter1.xhtml#a', 'Part'), ('chapter1.xhtml#a', 'Start')]
files['OEBPS/nav.xhtml'] = ('<html xmlns="http://www.w3.org/1999/xhtml" '
    'xmlns:epub="http://www.idpf.org/2007/ops"><body><nav epub:type="toc"><ol>' +
    ''.join('<li><a href="%s">%s</a></li>' % link for link in links) +
    '</ol></nav></body></html>').encode()
with zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
PYSAME

# NCX links that differ from the archive in letter case or folder.
export TEST_EPUB_INEXACT_PATH="$TEST_OUTDIR/inexact-links.epub"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_INEXACT_PATH" <<'PYINEXACT'
import sys
import zipfile

with zipfile.ZipFile(sys.argv[1]) as original:
    files = {name: original.read(name) for name in original.namelist()}
opf = files['OEBPS/content.opf'].decode()
opf = opf.replace('</manifest>', ''.join(
    '<item id="%s" href="%s/same.xhtml" media-type="application/xhtml+xml"/>' % (d, d)
    for d in 'ab') + '</manifest>')
opf = opf.replace('</spine>', '<itemref idref="a"/><itemref idref="b"/></spine>')
files['OEBPS/content.opf'] = opf.encode()
for d in 'ab':
    files['OEBPS/%s/same.xhtml' % d] = files['OEBPS/chapter2.xhtml']
links = [('CHAPTER1.xhtml', 'Case'), ('Chapter1.xhtml#absent', 'Case fragment'),
         ('moved/chapter2.xhtml', 'Name'), ('moved/same.xhtml', 'Two documents')]
del files['OEBPS/nav.xhtml']
files['OEBPS/toc.ncx'] = ('<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>' +
    ''.join('<navPoint><navLabel><text>%s</text></navLabel><content src="%s"/></navPoint>'
            % (title, src) for src, title in links) + '</navMap></ncx>').encode()
with zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as generated:
    for name, contents in files.items():
        generated.writestr(name, contents)
PYINEXACT

# English paragraph for hyphenation-cache-key checks, plus a cwd where the
# project's en-us dictionary resolves through the SD-relative hyph path.
export TEST_EPUB_HYPHEN_PATH="$TEST_OUTDIR/hyphen-key.epub"
export TEST_HYPH_CWD="$TEST_OUTDIR/hyph-cwd"
mkdir -p "$TEST_HYPH_CWD/sdmc:/3ds/3dslibris"
ln -sfn "$TEST_ROOT/sdmc/3ds/3dslibris/hyph" "$TEST_HYPH_CWD/sdmc:/3ds/3dslibris/hyph"
python3 - "$TEST_ROOT/tests/fixtures/books/basic.epub" "$TEST_EPUB_HYPHEN_PATH" <<'PYHYPH'
import sys
import zipfile
words = ('Understanding international communication requires considerable '
         'organizational responsibility and extraordinary professional '
         'determination throughout every administrative environment. ')
with zipfile.ZipFile(sys.argv[1]) as src, zipfile.ZipFile(sys.argv[2], 'w', compression=zipfile.ZIP_DEFLATED) as out:
    for info in src.infolist():
        data = src.read(info.filename)
        if info.filename == 'OEBPS/chapter1.xhtml':
            text = data.decode('utf-8')
            assert '</body>' in text
            text = text.replace('</body>', '<p>' + words * 6 + '</p></body>')
            data = text.encode('utf-8')
        out.writestr(info, data)
PYHYPH

"$TEST_OUTDIR/test_epub_parser_integration"

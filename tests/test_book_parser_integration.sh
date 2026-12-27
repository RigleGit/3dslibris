set -eu
source "$(dirname "$0")/test_build.sh"
source "$TEST_ROOT/tests/mupdf_bidi_host.sh"

CC_BIN="${CC:-cc}"
CXX_BIN="${CXX:-c++}"
IMAGE_ALLOC_FLAGS=()
if [ "$(uname -s)" = Linux ]; then
  IMAGE_ALLOC_FLAGS=(-DIMAGE_TEST_WRAP_MALLOC -Wl,--wrap=malloc)
fi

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

CBZ_TMP="$(mktemp -d)"
trap 'rm -rf "$CBZ_TMP"' EXIT
export TEST_CBZ_READING_DIR="$CBZ_TMP"
export TEST_MOBI_READING_DIR="$CBZ_TMP/mobi"
export TEST_IMAGE_VIEWER_DIR="$CBZ_TMP/images"
python3 "$TEST_ROOT/tests/fixtures/generate_image_viewer_books.py" "$TEST_IMAGE_VIEWER_DIR"
export TEST_EPUB_RECOVERY_DIR="$CBZ_TMP/epub"
export TEST_ODT_READING_DIR="$CBZ_TMP/odt"
export TEST_DOCX_READING_DIR="$CBZ_TMP/docx"
export TEST_OPENING_METADATA_DIR="$CBZ_TMP/opening-metadata"
python3 "$TEST_ROOT/tests/fixtures/generate_opening_metadata.py" "$TEST_OPENING_METADATA_DIR"
python3 "$TEST_ROOT/tests/fixtures/generate_docx_reading.py" "$TEST_DOCX_READING_DIR"
export TEST_COVER_READING_DIR="$CBZ_TMP/covers"
export TEST_INLINE_IMAGE_READING_DIR="$CBZ_TMP/inline-images"
export TEST_FB2_ZIP_DIR="$CBZ_TMP/fb2zip"
python3 "$TEST_ROOT/tests/fixtures/generate_epub_recovery.py" "$TEST_EPUB_RECOVERY_DIR"
python3 "$TEST_ROOT/tests/fixtures/generate_mobi_reading.py" "$TEST_MOBI_READING_DIR"
# KF8 fixtures are committed calibre output; copy them so scratch files and
# caches never land in the repository.
export TEST_DJVU_READING_DIR="$CBZ_TMP/djvu"
mkdir -p "$TEST_DJVU_READING_DIR"
cp "$TEST_ROOT"/tests/fixtures/djvu/*.djvu "$TEST_DJVU_READING_DIR"/
DJVU_LIB="$(build_djvu_host_lib)"
export TEST_KF8_DIR="$CBZ_TMP/kf8"
mkdir -p "$TEST_KF8_DIR"
cp "$TEST_ROOT"/tests/fixtures/kf8/*.azw3 "$TEST_ROOT"/tests/fixtures/kf8/*.mobi "$TEST_KF8_DIR"/
python3 - "$CBZ_TMP" "$TEST_ROOT/tests/fixtures/books" <<'PYFIXTURE'
import pathlib
import base64
import struct
import sys
import zipfile
import zlib
import xml.parsers.expat
folder = pathlib.Path(sys.argv[1])
def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
def png(rgb, width=2, height=2):
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress((b'\0' + bytes(rgb) * width) * height)) + chunk(b'IEND', b''))
with zipfile.ZipFile(folder / 'first.cbz', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr('10-blue.png', png((0, 0, 255)))
    archive.writestr('2-red.png', png((255, 0, 0)))
    archive.writestr('30-broken.png', b'not an image')
    archive.writestr('notes.txt', b'not a comic page')
    archive.writestr('ComicInfo.xml', '<ComicInfo><Pages><Page Image="1" Bookmark="Blue chapter"/></Pages></ComicInfo>')
with zipfile.ZipFile(folder / 'second.cbz', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr('green.png', png((0, 255, 0)))
with zipfile.ZipFile(folder / 'search.odt', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr('mimetype', 'application/vnd.oasis.opendocument.text')
    archive.writestr('content.xml', '<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"><office:body><office:text><text:p>tiny <text:span>ODT</text:span> fixture café año.</text:p></office:text></office:body></office:document-content>')
odt_folder = folder / 'odt'
odt_folder.mkdir()
with zipfile.ZipFile(odt_folder / 'basic.odt', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr('content.xml', '''<?xml version="1.0"?>
<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
 xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0">
<office:body><office:text><text:h text:outline-level="1">Chapter One</text:h>
<text:p>ODT first paragraph &amp; decoded entity.</text:p>
<text:h text:outline-level="2">Section Two</text:h>
<text:p>ODT final paragraph.</text:p></office:text></office:body>
</office:document-content>''')
ODT_NS = ('xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" '
          'xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"')
def odt(path, body):
    with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('content.xml', '<office:document-content %s><office:body><office:text>%s'
                         '</office:text></office:body></office:document-content>' % (ODT_NS, body))
# Alignment, language, tables and notes. Every paragraph starts with "Qnn".
STYLE_NS = ('xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0" '
            'xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0" '
            'xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0"')
def odt_style(name, align=None, parent=None, extra=''):
    return '<style:style style:name="%s" style:family="paragraph"%s><style:paragraph-properties%s%s/></style:style>' % (
        name, ' style:parent-style-name="%s"' % parent if parent else '',
        ' fo:text-align="%s"' % align if align else '', extra)
odt_filler = ('la internacionalizacion de las responsabilidades '
              'extraordinariamente administrativas desafortunadamente ') * 4
def odt_p(tag, style=None, inner=None):
    return '<text:p%s>%s %s</text:p>' % (' text:style-name="%s"' % style if style else '', tag,
                                         inner or odt_filler)
def odt_layout(path, body, language=True):
    with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        lang = ('<style:default-style style:family="paragraph"><style:text-properties '
                'fo:language="es" fo:country="ES"/></style:default-style>') if language else ''
        archive.writestr('styles.xml', '<office:document-styles %s %s><office:styles>%s%s%s%s</office:styles>'
            '<office:automatic-styles>%s</office:automatic-styles></office:document-styles>' % (
            ODT_NS, STYLE_NS, lang, odt_style('Justificado', 'justify'), odt_style('Centro', 'center'),
            odt_style('Standard'), odt_style('P1', 'end')))
        archive.writestr('content.xml', '<office:document-content %s %s><office:automatic-styles>%s%s%s%s%s'
            '</office:automatic-styles><office:body><office:text>%s</office:text></office:body>'
            '</office:document-content>' % (ODT_NS, STYLE_NS, odt_style('P1', parent='Justificado'),
            odt_style('P2', 'left', 'Justificado'), odt_style('P3', parent='Centro'),
            odt_style('P4', 'end'), odt_style('P5', 'start', extra=' style:writing-mode="rl-tb"'), body))
odt_body = ''.join([
    '<text:h text:outline-level="1" text:style-name="Centro">Q00 Titulo</text:h>',
    odt_p('Q01', 'P1'), odt_p('Q02', 'P2'), odt_p('Q03', 'P3'), odt_p('Q04', 'P4'),
    odt_p('Q05', 'P5'), odt_p('Q06'), odt_p('Q07', 'Justificado'),
    '<table:table><table:table-row><table:table-cell><text:p>Q08 celda</text:p></table:table-cell>'
    '</table:table-row></table:table>',
    odt_p('Q09', 'P1', '<text:span>negrita</text:span> ' + odt_filler),
    odt_p('Q10', 'P1', 'nota<text:note><text:note-citation>1</text:note-citation><text:note-body>'
          '<text:p>Q11 cuerpo de la nota</text:p></text:note-body></text:note> ' + odt_filler),
    '<text:list><text:list-item>' + odt_p('Q12', 'P1') + '</text:list-item></text:list>',
    odt_p('Q13', 'P1', 'uno<text:line-break/>dos<text:tab/>tres<text:s text:c="3"/>cuatro')])
odt_layout(odt_folder / 'layout.odt', odt_body)
odt_layout(odt_folder / 'nolanguage.odt', odt_body, False)
# A span that ends inside a word, at every column of the line.
odt(odt_folder / 'spans.odt', ''.join(
    '<text:p>%s <text:span>quar</text:span>tz and the sentence goes on for a while.</text:p>' % ('a' * n)
    for n in range(1, 61)))
odt(odt_folder / 'headings.odt', ''.join(
    '<text:h text:outline-level="1">Head%02d</text:h>' % i +
    '<text:p>%s</text:p>' % ('filler words <text:span>here</text:span> ' * (20 + i)) for i in range(20)))
odt(odt_folder / 'titles.odt', ''.join(
    '<text:h text:outline-level="1">%s</text:h><text:p>body</text:p>' % t
    for t in ('R &amp; D', 'I<text:span>ntro</text:span>', 'Two<text:s/>words',
              'Tab<text:tab/>stop', 'Broken<text:line-break/>title',
              '  Spaced   <text:span> out </text:span> title ',
              'Note<text:note><text:note-citation>1</text:note-citation>'
              '<text:note-body><text:p>body</text:p></text:note-body></text:note> end')))
# Comments and tracked deletions, none of which is book text ("HIDDEN").
note = ('<office:annotation office:name="c"><dc:creator>HIDDENauthor</dc:creator>'
        '<text:p>HIDDENcomment <text:span>HIDDENspan</text:span></text:p>'
        '<text:list><text:list-item><text:p>HIDDENitem</text:p></text:list-item></text:list>'
        '</office:annotation>')
odt(odt_folder / 'hidden.odt',
    '<text:tracked-changes><text:changed-region><text:deletion>'
    '<office:change-info><dc:creator>HIDDENeditor</dc:creator></office:change-info>'
    '<text:h text:outline-level="1">HIDDENheading</text:h><text:p>HIDDENdeleted</text:p>'
    '</text:deletion></text:changed-region></text:tracked-changes>'
    '<text:h text:outline-level="1">Tit' + note + 'le</text:h>'
    '<text:p>Uno' + note + ' dos ' + note + 'tres<office:annotation-end office:name="c">'
    'HIDDENend</office:annotation-end> fin.</text:p>'
    '<text:p>' + note + 'Otro.</text:p>')
with zipfile.ZipFile(odt_folder / 'nocontent.odt', 'w') as z:
    z.writestr('mimetype', 'application/vnd.oasis.opendocument.text')
odt(odt_folder / 'badxml.odt', '<text:p>never closed')
cover_folder = folder / 'covers'
cover_folder.mkdir()
red = png((255, 0, 0))
(cover_folder / 'red.png').write_bytes(red)
(cover_folder / 'boundary.png').write_bytes(png((255, 0, 0), 2048, 1))
(cover_folder / 'over-width.png').write_bytes(png((255, 0, 0), 2049, 1))
(cover_folder / 'over-height.png').write_bytes(png((255, 0, 0), 1, 2049))
(cover_folder / 'corrupt-body.png').write_bytes(red[:41])
(cover_folder / 'corrupt-header').write_bytes(b'broken image header')
gif = base64.b64decode('R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAICRAEAOw==')
(cover_folder / 'black.gif').write_bytes(gif)
(cover_folder / 'zero-width.gif').write_bytes(gif[:6] + b'\0\0' + gif[8:])
(cover_folder / 'zero-height.gif').write_bytes(gif[:8] + b'\0\0' + gif[10:])
# Fixed 1x1 green JPEG fixture; tests require no image-generation dependency.
(cover_folder / 'green.jpg').write_bytes(base64.b64decode(
    '/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQH/2wBDAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQH/wAARCAABAAEDAREAAhEBAxEB/8QAFAABAAAAAAAAAAAAAAAAAAAACP/EABQQAQAAAAAAAAAAAAAAAAAAAAD/xAAUAQEAAAAAAAAAAAAAAAAAAAAK/8QAFBEBAAAAAAAAAAAAAAAAAAAAAP/aAAwDAQACEQMRAD8AWAr4U7//2Q=='))
image_folder = folder / 'inline-images'
image_folder.mkdir()
container = ('<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
             '<rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/>'
             '</rootfiles></container>')
package = ('<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">'
           '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">images</dc:identifier>'
           '<dc:title>Repeated images</dc:title><dc:language>en</dc:language></metadata><manifest>'
           '<item id="body" href="content.xhtml" media-type="application/xhtml+xml"/>'
           '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>' +
           ''.join('<item id="%s" href="%s.png" media-type="image/png"/>' % (name, name) for name in 'abc') +
           '</manifest><spine><itemref idref="body"/></spine></package>')
nav = ('<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">'
       '<body><nav epub:type="toc"><ol>' + ''.join(
           '<li><a href="content.xhtml#g%d">Group %d</a></li>' % (i, i) for i in range(3)) +
       '</ol></nav></body></html>')
for shared in (True, False):
    groups = []
    for group in range(3):
        images = ''.join('<p style="margin:0"><img src="%s.png"%s/></p>' %
                         ('a' if shared else name, width) for name, width in
                         zip('abc', (' width="40"', ' style="width:80px"', '')))
        groups.append('<div id="g%d"%s><h2>Group %d</h2>%s<p>AFTER%d</p></div>' %
                      (group, ' style="page-break-after:always"' if group < 2 else '', group, images, group))
    content = '<html xmlns="http://www.w3.org/1999/xhtml"><body>' + ''.join(groups) + '</body></html>'
    entries = {'META-INF/container.xml': container, 'content.opf': package,
               'nav.xhtml': nav, 'content.xhtml': content}
    for value in entries.values():
        xml.parsers.expat.ParserCreate().Parse(value, True)
    path = image_folder / ('shared.epub' if shared else 'separate.epub')
    with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('mimetype', 'application/epub+zip', compress_type=zipfile.ZIP_STORED)
        for name, data in entries.items():
            archive.writestr(name, data)
        for name in 'abc':
            archive.writestr(name + '.png', png((255, 0, 0), 160, 32))
    with zipfile.ZipFile(path) as archive:
        assert archive.testzip() is None
(image_folder / 'cache').mkdir()
fb2_folder = folder / 'fb2zip'
fb2_folder.mkdir()
fb2_bytes = (pathlib.Path(sys.argv[2]) / 'basic.fb2').read_bytes()
(fb2_folder / 'basic.fb2').write_bytes(fb2_bytes)
# The FB2 is not the first entry, so the reader must search the directory.
with zipfile.ZipFile(fb2_folder / 'basic.fbz', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr('readme.txt', 'not the book')
    archive.writestr('book/Basic.FB2', fb2_bytes)
with zipfile.ZipFile(fb2_folder / 'stored.fb2.zip', 'w', compression=zipfile.ZIP_STORED) as archive:
    archive.writestr('basic.fb2', fb2_bytes)
with zipfile.ZipFile(fb2_folder / 'nofb2.fbz', 'w') as archive:
    archive.writestr('readme.txt', 'no FictionBook entry')
images_fb2 = (folder / 'images' / 'images.fb2').read_bytes()
(fb2_folder / 'images.fb2').write_bytes(images_fb2)
with zipfile.ZipFile(fb2_folder / 'images.fbz', 'w', compression=zipfile.ZIP_DEFLATED) as archive:
    archive.writestr('images.fb2', images_fb2)
# Stored entry with one flipped byte in the data: same size, bad CRC.
stored = bytearray((fb2_folder / 'stored.fb2.zip').read_bytes())
body = stored.find(b'tiny FB2 fixture')
stored[body] ^= 0x20
(fb2_folder / 'corrupt.fbz').write_bytes(bytes(stored))
PYFIXTURE

python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/library/app_browser_jobs.cpp" \
  "static bool SupportsBrowserCoverWarmup" > "$CBZ_TMP/cover_warmup_under_test.inc"

# Count decode calls in the test executable while using the real implementation.
"$CXX_BIN" -std=c++11 ${IMAGE_ALLOC_FLAGS[@]+"${IMAGE_ALLOC_FLAGS[@]}"} ${CXXFLAGS:-} \
  -I"$TEST_ROOT/include" -I"$TEST_ROOT/third_party/stb" \
  -DLoadFromMemory=LoadFromMemoryForCoverTest \
  -c "$TEST_ROOT/source/core/stb_image_impl.cpp" \
  -o "$TEST_OUTDIR/cover_stb_image_impl.o"

"$CXX_BIN" -std=c++11 ${IMAGE_ALLOC_FLAGS[@]+"${IMAGE_ALLOC_FLAGS[@]}"} \
  ${CXXFLAGS:-} \
  -DunzOpen=ObserveInlineZipOpen -DunzOpen2=ObserveInlineZipOpen2 -DunzClose=ObserveInlineZipClose -DunzReadCurrentFile=ObserveInlineZipRead \
  -DDSLIBRIS_HOST_TEST -DDSLIBRIS_REAL_CBZ_TEST -DDSLIBRIS_REAL_MOBI_TEST -DDSLIBRIS_REAL_ODT_TEST -DDSLIBRIS_REAL_DOCX_TEST -DDSLIBRIS_REAL_DJVU_TEST \
  -include "$TEST_ROOT/tests/stubs/cbz_platform.h" \
  "-I$TEST_ROOT/tests/stubs" \
  "-I$TEST_ROOT/include" \
  "-I$TEST_ROOT/third_party/utf8proc" \
  "-I$TEST_ROOT/third_party/libunibreak/src" \
  "-I$ZLIB_DIR" \
  "-I$ZLIB_DIR/contrib" \
  "-I$TEST_ROOT/third_party/stb" \
  "-I$TEST_ROOT/third_party/djvulibre" \
  "-I$CBZ_TMP" \
  -DTEST_FIXTURES_DIR=\""$TEST_ROOT/tests/fixtures"\" \
  "$TEST_ROOT/tests/test_book_parser_integration.cpp" \
  "$TEST_ROOT/source/book/text_search.cpp" \
  "$TEST_ROOT/source/library/cover_preparation.cpp" \
  "$TEST_ROOT/source/library/cover_cache.cpp" \
  "$TEST_ROOT/source/library/cover_override_utils.cpp" \
  "$TEST_ROOT/tests/stubs/book_fixed_layout_resume_stub.cpp" \
  "$TEST_ROOT/tests/stubs/book_fixed_layout_stubs.cpp" \
  "$TEST_ROOT/source/book/book_inline_image.cpp" \
  "$TEST_ROOT/source/formats/common/zip_image_batch_probe.cpp" \
  "$TEST_ROOT/source/formats/common/raster_image_decode.cpp" \
  "$TEST_ROOT/tests/stubs/epub_cover_stub.cpp" \
  "$TEST_ROOT/tests/stubs/fixed_format_parser_stubs.cpp" \
  "$TEST_ROOT/tests/stubs/heap_budget_stub.cpp" \
  "${MUPDF_BIDI_HOST[@]}" \
  "$TEST_ROOT/source/book/book.cpp" \
  "$TEST_ROOT/source/book/book_parser.cpp" \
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
  "$TEST_OUTDIR/cover_stb_image_impl.o" \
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
  "$TEST_ROOT/source/formats/common/reflow_preparation.cpp" \
  "$TEST_ROOT/source/formats/common/reflow_open_profile.cpp" \
  "$TEST_ROOT/source/formats/fb2/fb2_preparation.cpp" \
  "$TEST_ROOT/source/formats/fb2/fb2_page_cache.cpp" \
  "$TEST_ROOT/source/formats/common/page_cache_codec.cpp" \
  "$TEST_ROOT/source/formats/cbz/cbz_parser.cpp" \
  "$TEST_ROOT/source/formats/cbz/cbz_document.cpp" \
  "$TEST_ROOT/source/formats/cbz/cbz_archive.cpp" \
  "$TEST_ROOT/source/formats/cbz/cbz_decode.cpp" \
  "$TEST_ROOT/source/formats/cbz/cbz_view.cpp" \
  "$TEST_ROOT/source/formats/djvu/djvu_parser.cpp" \
  "$TEST_ROOT/source/formats/djvu/djvu_document.cpp" \
  "$TEST_ROOT/source/formats/common/pdf_view_utils.cpp" \
  "$TEST_ROOT/source/formats/common/fixed_layout_blit_utils.cpp" "$TEST_ROOT/source/formats/common/fixed_layout_surface.cpp" \
  "$TEST_ROOT/source/formats/common/fixed_layout_preview_panel.cpp" \
  "$TEST_ROOT/source/formats/common/fixed_layout_preview_border.cpp" \
  "$TEST_ROOT/source/formats/odt/odt_parser.cpp" \
  "$TEST_ROOT/source/formats/odt/odt_loader.cpp" \
  "$TEST_ROOT/source/formats/docx/docx_parser.cpp" \
  "$TEST_ROOT/source/formats/docx/docx_loader.cpp" \
  "$TEST_ROOT/source/formats/docx/docx_numbering.cpp" \
  "$TEST_ROOT/source/formats/txt/txt_parser.cpp" \
  "$TEST_ROOT/source/formats/txt/txt_loader.cpp" \
  "$TEST_ROOT/source/formats/markdown/markdown_parser.cpp" \
  "$TEST_ROOT/source/formats/markdown/markdown_inline.cpp" \
  "$TEST_ROOT/source/formats/fb2/fb2_parser.cpp" \
  "$TEST_ROOT/source/formats/fb2/fb2.cpp" \
  "$TEST_ROOT/source/formats/rtf/rtf_parser.cpp" \
  "$TEST_ROOT/source/formats/rtf/rtf_loader.cpp" \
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
  "$TEST_ROOT/source/formats/common/library_metadata.cpp" \
  "$TEST_ROOT/source/formats/common/library_metadata_mobi.cpp" \
  "$TEST_ROOT/source/formats/common/library_metadata_mupdf.cpp" \
  "$TEST_ROOT/source/formats/common/page_cache_utils.cpp" \
  "$TEST_ROOT/source/formats/common/html_entity_utils.cpp" \
  "$TEST_ROOT/source/formats/common/href_normalization.cpp" \
  "$TEST_ROOT/source/formats/common/page_text_extract_utils.cpp" \
  "$TEST_ROOT/source/formats/common/epub_image_utils.cpp" \
  "$TEST_ROOT/source/formats/common/image_probe_utils.cpp" \
  "$TEST_ROOT/source/formats/common/zip_read_utils.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_parser.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_stream.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_kf8.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_reader.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_parse_book.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_book_hooks.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_safe_markup_extract.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_toc_prepare.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_toc_resolver.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_structured_toc_parser.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_position_map.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_text_cleanup.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_cleanup_policy.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_toc_finalize.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_toc_finalize_policy.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_toc_apply.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_cover_extract.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_cover_meta_cache.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_text_decode.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_parser_core.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_scan.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_decode.cpp" \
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
  "$DJVU_LIB" \
  ${LDFLAGS:-} \
  $DJVU_HOST_LDLIBS \
  -lz \
  -o "$TEST_OUTDIR/test_book_parser_integration"

parser="$TEST_OUTDIR/test_book_parser_integration"
if [ "$#" -eq 0 ]; then
  "$parser"
  set -- mobi-stream
fi

# Run each selector in a fresh process, reusing this variant's executable.
for scenario in "$@"; do
  case "$scenario" in
    mobi-stream|stream-persistence)
      export TEST_MOBI_STREAM_DIR="$CBZ_TMP/stream"
      python3 "$TEST_ROOT/tests/fixtures/generate_mobi_stream.py" "$TEST_MOBI_STREAM_DIR"
      if [ "$scenario" = stream-persistence ]; then
        # Debug flags are relative to the working directory.
        (cd "$CBZ_TMP" && "$parser" "$scenario")
        continue
      fi
      if [ -n "${TEST_MOBI_PERF_DIR:-}" ] && [ -d "$TEST_MOBI_PERF_DIR" ]; then
        export TEST_MOBI_EXTRA_DIR="$TEST_MOBI_PERF_DIR"
      elif [ -d "$TEST_ROOT/.private/perf-reflow/fixtures" ]; then
        mkdir -p "$CBZ_TMP/perf"
        for f in small big; do
          [ -f "$TEST_ROOT/.private/perf-reflow/fixtures/$f.mobi" ] && cp "$TEST_ROOT/.private/perf-reflow/fixtures/$f.mobi" "$CBZ_TMP/perf/"
        done
        export TEST_MOBI_EXTRA_DIR="$CBZ_TMP/perf"
      fi
      ;;
  esac
  "$parser" "$scenario"
done

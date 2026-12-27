"""Generate owned .docx fixtures (zipfile + hand-written WordprocessingML).

No external dependencies. Usage: generate_docx_reading.py <output-dir>
The expected text/chapters are asserted by tests/test_book_parser_integration.cpp
and tests/test_library_metadata.sh, never derived from the production parser.
"""
import base64
import pathlib
import struct
import sys
import zipfile
import zlib

W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'
EXTRA = ('xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
         'xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math" '
         'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" '
         'xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" '
         'xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture"')
REL = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument'
CORE = 'http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties'

RELS = ('<?xml version="1.0" encoding="UTF-8"?><Relationships '
        'xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="%s" Target="word/document.xml"/>'
        '<Relationship Id="rId2" Type="%s" Target="docProps/core.xml"/>'
        '</Relationships>') % (REL, CORE)
CORE_XML = ('<?xml version="1.0" encoding="UTF-8"?><cp:coreProperties '
            'xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" '
            'xmlns:dc="http://purl.org/dc/elements/1.1/">'
            '<dc:title>El océano</dc:title><dc:creator>José Pérez</dc:creator>'
            '</cp:coreProperties>')


def doc(body):
    return ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
            '<w:document %s %s><w:body>%s</w:body></w:document>' % (W, EXTRA, body))


def p(text='', style=None, extra_ppr='', raw=None):
    ppr = ''
    if style or extra_ppr:
        ppr = '<w:pPr>%s%s</w:pPr>' % (
            '<w:pStyle w:val="%s"/>' % style if style else '', extra_ppr)
    runs = raw if raw is not None else (
        '<w:r><w:t xml:space="preserve">%s</w:t></w:r>' % text if text else '')
    return '<w:p>%s%s</w:p>' % (ppr, runs)


STYLES = ('<?xml version="1.0" encoding="UTF-8"?><w:styles %s>'
          '<w:docDefaults/>'
          '<w:style w:type="paragraph" w:default="1" w:styleId="Normal"><w:name w:val="Normal"/></w:style>'
          # Localized style ids: only the canonical w:name says they are headings.
          '<w:style w:type="paragraph" w:styleId="Titre1"><w:name w:val="heading 1"/></w:style>'
          '<w:style w:type="paragraph" w:styleId="Titre2"><w:name w:val="heading 2"/></w:style>'
          '<w:style w:type="paragraph" w:styleId="MiSeccion"><w:name w:val="My Section"/>'
          '<w:basedOn w:val="Titre2"/></w:style>'
          '<w:style w:type="paragraph" w:styleId="Chapitre"><w:name w:val="Chapitre"/>'
          '<w:pPr><w:outlineLvl w:val="0"/></w:pPr></w:style>'
          '<w:style w:type="paragraph" w:styleId="Titre"><w:name w:val="Title"/></w:style>'
          '</w:styles>') % W


def png(width, height, rgb):
    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff))
    raw = (b'\0' + bytes(rgb) * width) * height
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


# 1x1 green JPEG (the same bytes the cover tests use).
JPEG = base64.b64decode(
    '/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQH/2wBDAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQH/wAARCAABAAEDAREAAhEBAxEB/8QAFAABAAAAAAAAAAAAAAAAAAAACP/EABQQAQAAAAAAAAAAAAAAAAAAAAD/xAAUAQEAAAAAAAAAAAAAAAAAAAAK/8QAFBEBAAAAAAAAAAAAAAAAAAAAAP/aAAwDAQACEQMRAD8AWAr4U7//2Q==')

IMAGE_REL = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/image'
DOC_RELS = ('<?xml version="1.0" encoding="UTF-8"?><Relationships '
            'xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId5" Type="%(i)s" Target="media/image1.png"/>'
            '<Relationship Id="rId6" Type="%(i)s" Target="media/image2.jpeg"/>'
            '<Relationship Id="rId7" Type="%(i)s" Target="media/image3.emf"/>'
            '<Relationship Id="rId8" Type="%(i)s" Target="https://example.invalid/x.png" TargetMode="External"/>'
            '<Relationship Id="rId9" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" '
            'Target="https://example.invalid/" TargetMode="External"/>'
            '</Relationships>') % {'i': IMAGE_REL}

RICH_STYLES = ('<?xml version="1.0" encoding="UTF-8"?><w:styles %s>'
               '<w:style w:type="paragraph" w:default="1" w:styleId="Normal"><w:name w:val="Normal"/></w:style>'
               '<w:style w:type="character" w:styleId="Strong"><w:name w:val="Strong"/><w:rPr><w:b/></w:rPr></w:style>'
               '<w:style w:type="character" w:styleId="StrongEmph"><w:name w:val="Strong Emph"/>'
               '<w:basedOn w:val="Strong"/><w:rPr><w:i/></w:rPr></w:style>'
               '<w:style w:type="character" w:styleId="FootnoteReference"><w:name w:val="footnote reference"/>'
               '<w:rPr><w:vertAlign w:val="superscript"/></w:rPr></w:style>'
               # Paragraph style: italic runs; the paragraph-mark rPr must not leak.
               '<w:style w:type="paragraph" w:styleId="Cita"><w:name w:val="Quote"/>'
               '<w:pPr><w:rPr><w:b/></w:rPr></w:pPr><w:rPr><w:i/></w:rPr></w:style>'
               '<w:style w:type="paragraph" w:styleId="Titre1"><w:name w:val="heading 1"/>'
               '<w:rPr><w:b/></w:rPr></w:style>'
               '</w:styles>') % W


def run(text, rpr=''):
    return '<w:r>%s<w:t xml:space="preserve">%s</w:t></w:r>' % (
        '<w:rPr>%s</w:rPr>' % rpr if rpr else '', text)


def drawing(rid, cx=952500, cy=714375):
    return ('<w:r><w:drawing><wp:inline><wp:extent cx="%d" cy="%d"/><a:graphic><a:graphicData>'
            '<pic:pic><pic:blipFill><a:blip r:embed="%s"/></pic:blipFill></pic:pic>'
            '</a:graphicData></a:graphic></wp:inline></w:drawing></w:r>' % (cx, cy, rid))


def note_ref(kind, note_id):
    return ('<w:r><w:rPr><w:rStyle w:val="FootnoteReference"/></w:rPr>'
            '<w:%sReference w:id="%s"/></w:r>' % (kind, note_id))


def rich_body():
    return ''.join([
        p('Rich Title', 'Titre1'),
        p('Intro paragraph.'),
        p(raw=run('BOLDWORD', '<w:b/>') + run(' ') + run('ITALWORD', '<w:i/>') + run(' ') +
              run('STRONGSTYLE', '<w:rStyle w:val="Strong"/>') + run(' ') +
              run('NOTBOLD', '<w:b w:val="0"/>') + run(' ') +
              run('UNDERWORD', '<w:u w:val="single"/>') + run(' ') +
              run('NOUNDER', '<w:u w:val="none"/>') + run(' ') +
              run('STRIKEWORD', '<w:strike/>') + run(' ') +
              run('BOTHWORD', '<w:b/><w:i/>') + run(' ') +
              run('DERIVEDSTYLE', '<w:rStyle w:val="StrongEmph"/>') + run(' ') +
              run('OVERRIDDEN', '<w:rStyle w:val="Strong"/><w:b w:val="false"/>') + run(' ') +
              run('SUPERWORD', '<w:vertAlign w:val="superscript"/>') + run(' ') +
              run('HIDDENWORD', '<w:vanish/>') + run('AFTERHIDDEN')),
        p('QUOTEPARA', 'Cita'),
        p(raw=run('Fact one') + note_ref('footnote', 2) + run(' and fact two') +
              note_ref('footnote', 3) + run(' end.')),
        p(raw=run('Endnote here') + note_ref('endnote', 2) + run('.')),
        p(raw=drawing('rId5')),
        p(raw=run('Between pictures.') + drawing('rId6')),
        p(raw=drawing('rId7') + drawing('rId8') + drawing('rId99') + run('No placeholder.')),
        p('Tail paragraph.'),
    ])


def notes_xml(kind, notes):
    body = ''
    for note_id, kind_attr, text in notes:
        typ = ' w:type="%s"' % kind_attr if kind_attr else ''
        body += '<w:%s%s w:id="%s">%s</w:%s>' % (kind, typ, note_id, text, kind)
    return ('<?xml version="1.0" encoding="UTF-8"?><w:%ss %s>%s</w:%ss>' %
            (kind, W, body, kind))


def note_text(text):
    return ('<w:p><w:pPr><w:pStyle w:val="FootnoteText"/></w:pPr>'
            '<w:r><w:rPr><w:rStyle w:val="FootnoteReference"/></w:rPr><w:footnoteRef/></w:r>'
            + run(' ' + text) + '</w:p>')


def write(path, entries):
    with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as z:
        for name, data in entries:
            z.writestr(name, data)


def basic_body():
    parts = [
        p('Doc Title', 'Titre'),
        p('Chapter One', 'Titre1'),
        p(raw='<w:r><w:t xml:space="preserve">Plain with </w:t></w:r>'
              '<w:r><w:rPr><w:b/></w:rPr><w:t>bold</w:t></w:r>'
              '<w:r><w:rPr><w:i/><w:b w:val="0"/></w:rPr><w:t xml:space="preserve"> and italic</w:t></w:r>'
              '<w:r><w:tab/><w:t>after tab</w:t></w:r>'
              '<w:r><w:t>line</w:t><w:br/><w:t>wrapped</w:t></w:r>'),
        p('Bullet item', extra_ppr='<w:numPr><w:ilvl w:val="0"/><w:numId w:val="3"/></w:numPr>'),
        '<w:tbl><w:tblPr/><w:tr><w:tc>' + p('Cell A1') + '</w:tc><w:tc>' + p('Cell B1') +
        '</w:tc></w:tr><w:tr><w:tc>' + p('Cell A2') + '</w:tc><w:tc>' + p('Cell B2') +
        '</w:tc></w:tr></w:tbl>',
        p(raw='<w:r><w:t>Kept</w:t></w:r>'
              '<w:del w:id="1" w:author="x"><w:r><w:delText>DELETEDTEXT</w:delText></w:r></w:del>'
              '<w:ins w:id="2" w:author="x"><w:r><w:t xml:space="preserve"> inserted</w:t></w:r></w:ins>'
              '<w:r><w:instrText xml:space="preserve"> PAGE </w:instrText></w:r>'
              '<w:r><w:fldChar w:fldCharType="end"/></w:r>'),
        p(''),
        p(raw='<w:hyperlink r:id="rId9"><w:r><w:t>link text</w:t></w:r></w:hyperlink>'),
        p('café año 日本語 &amp; entity'),
        p(raw='<w:r><w:drawing><a:graphic><a:t>DRAWINGTEXT</a:t></a:graphic></w:drawing></w:r>'
              '<m:oMath><m:r><m:t>MATHTEXT</m:t></m:r></m:oMath>'),
        p('Before break'),
        p(raw='<w:r><w:br w:type="page"/></w:r>'),
        p('After break'),
        p('Section Two', 'Titre2'),
        p('Derived Heading', 'MiSeccion'),
        p('Chapitre Trois', 'Chapitre'),
        p('Direct Outline', extra_ppr='<w:outlineLvl w:val="2"/>'),
        p('Final paragraph.'),
    ]
    return ''.join(parts)


def box(inner):
    return ('<w:drawing><wp:inline><a:graphic><a:graphicData><wps:wsp '
            'xmlns:wps="http://schemas.microsoft.com/office/word/2010/wordprocessingShape">'
            '<wps:txbx><w:txbxContent>%s</w:txbxContent></wps:txbx></wps:wsp>'
            '</a:graphicData></a:graphic></wp:inline></w:drawing>' % inner)


def lost_text_docs(folder, base):
    words = p(' '.join('w%d' % i for i in range(1, 500)))
    start = {'plain': p('Start title'), 'bold': p(raw=run('Bold title', '<w:b/>')),
             'italic': p(raw=run('Italic title', '<w:i/>')),
             'picturestart': p(raw=drawing('rId5') + run('Picture title')),
             'picture': p('Start title') + p(raw=drawing('rId5', 3810000, 2857500))}
    media = [('word/_rels/document.xml.rels', DOC_RELS),
             ('word/media/image1.png', png(400, 300, (30, 90, 200))),
             ('word/media/image2.jpeg', JPEG)]
    for name, head in start.items():
        write(folder / ('lost-%s.docx' % name), base + media + [
            ('word/document.xml', doc(head + words))])

    # Drawings inside drawings: the host paragraph goes on after the box.
    inside = p(raw=drawing('rId5')) + p('Figure one') + p(raw=drawing('rId6'))
    fallback = '<w:pict><v:textbox xmlns:v="urn:schemas-microsoft-com:vml"><w:txbxContent>%s</w:txbxContent></v:textbox></w:pict>'
    mc = ('<mc:AlternateContent xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006">'
          '<mc:Choice Requires="wps">%s</mc:Choice><mc:Fallback>%s</mc:Fallback></mc:AlternateContent>')
    body = (p('Before.') +
            p(raw='<w:r>%s</w:r>' % box(inside) + run('THIS SENTENCE MUST BE VISIBLE.')) +
            p(raw='<w:r>%s</w:r>' % (mc % (box(p('Choice words')), fallback % p('Choice words'))) +
              run('After the choice.')) +
            p(raw='<w:r>%s</w:r>' % (fallback % (p('Old box') + p('second line')))) +
            p(raw=run('Host ') + '<w:r>%s</w:r>' % box(p(raw=run('Nested') + '<w:r>%s</w:r>' % box(p('Deeper')))) +
              run('goes on.')) +
            p('After.'))
    write(folder / 'textbox.docx', base + media + [('word/document.xml', doc(body))])


def style(sid, name, extra=''):
    return ('<w:style w:type="paragraph" w:styleId="%s"><w:name w:val="%s"/>%s</w:style>'
            % (sid, name, extra))


def index_docs(folder, base):
    styles = ('<?xml version="1.0" encoding="UTF-8"?><w:styles %s>' % W +
              style('Titre1', 'heading 1') + style('Titre', 'Title') +
              style('Subtitle', 'Subtitle', '<w:basedOn w:val="Titre"/>') +
              style('NoHead', 'No Head', '<w:basedOn w:val="Titre1"/>'
                    '<w:pPr><w:outlineLvl w:val="9"/></w:pPr>') +
              style('Deeper', 'Deeper', '<w:basedOn w:val="NoHead"/>') +
              '</w:styles>')
    t = lambda s: '<w:t xml:space="preserve">%s</w:t>' % s
    split = lambda a, mid, b: '<w:r>%s%s%s</w:r>' % (t(a), mid, t(b))
    numbered = '<w:numPr><w:ilvl w:val="0"/><w:numId w:val="3"/></w:numPr>'
    body = ''.join([
        p('Intro.'),
        p(style='Titre1', raw='<w:r><w:br w:type="page"/></w:r>' + run('After Break Heading')),
        p(style='Titre1', raw=split('Two', '<w:br/>', 'Lines')),
        p(style='Titre1', raw=split('Tab', '<w:tab/>', 'Heading')),
        p(style='Titre1', raw=split('Spider', '<w:noBreakHyphen/>', 'Man')),
        p(style='Titre1', raw=split('minus ', '<w:noBreakHyphen/>', 'five')),
        p('Nine by direct formatting', 'Titre1', '<w:outlineLvl w:val="9"/>'),
        p('Nine by style', 'NoHead'),
        p('Nine by base style', 'Deeper'),
        p('Only a subtitle', 'Subtitle'),
        p('Real Title', 'Titre'),
        p('Numbered Heading', 'Titre1', numbered),
        p('Numbered item', extra_ppr=numbered),
    ])
    write(folder / 'index.docx', base + [('word/styles.xml', styles),
                                         ('word/document.xml', doc(body))])


def wrap_docs(folder, base):
    # Style changes followed by runs longer than the bottom screen is wide.
    # A style change inside a long word, which then often misses the line.
    write(folder / 'alternating.docx', base + [('word/document.xml', doc(p(raw=''.join(
        run(' ' + 'x' * (1 + 3 * (i % 7)), '<w:b/>') +
        run(('abcdefghijklmnopqrstuv ' if i % 2 else 'abcdefghij ') * (4 + i % 5))
        for i in range(300)))))])
    # Right-to-left text with bold in the middle of the paragraph.
    word = '\u05e9\u05dc\u05d5\u05dd'
    rtl = p(raw=run((word + ' ') * 3) + run(word, '<w:b/>') + run(' ' + word * 2) +
            run(' ' + word, '<w:b/>') + run(' ' + word) +
            run(' LATIN', '<w:b/>') + run(' ' + word))
    write(folder / 'rtlbold.docx', base + [('word/document.xml', doc(rtl * 8))])
    # Word states the direction, against what the first letter says.
    write(folder / 'rtlstated.docx', base + [('word/document.xml', doc(
        p(extra_ppr='<w:bidi/>', raw=run('LATIN ') + run(word, '<w:b/>'))))])


def layout_docs(folder, base):
    # Alignment, language and spacing. Every paragraph starts with "Qnn".
    filler = ('la internacionalizacion de las responsabilidades '
              'extraordinariamente administrativas desafortunadamente ') * 4

    def styles(defaults='', normal='', more=''):
        return ('<?xml version="1.0" encoding="UTF-8"?><w:styles %s><w:docDefaults>%s'
                '</w:docDefaults><w:style w:type="paragraph" w:default="1" '
                'w:styleId="Normal"><w:name w:val="Normal"/>%s</w:style>'
                '<w:style w:type="paragraph" w:styleId="Centro"><w:name w:val="Centro"/>'
                '<w:pPr><w:jc w:val="center"/></w:pPr></w:style>'
                '<w:style w:type="paragraph" w:styleId="Hijo"><w:name w:val="Hijo"/>'
                '<w:basedOn w:val="Centro"/></w:style>'
                '<w:style w:type="paragraph" w:styleId="Izquierda"><w:name w:val="Izquierda"/>'
                '<w:pPr><w:jc w:val="left"/></w:pPr></w:style>'
                '<w:style w:type="paragraph" w:styleId="Titre1"><w:name w:val="heading 1"/>'
                '</w:style>%s</w:styles>') % (W, defaults, normal, more)

    def styled(name, body, sheet):
        write(folder / name, base + [('word/styles.xml', sheet),
                                     ('word/document.xml', doc(body))])

    def jc(tag, val, text=filler, style=None, extra=''):
        ppr = extra + ('<w:jc w:val="%s"/>' % val if val else '')
        return p(tag + ' ' + text, style, ppr)

    bidi = '<w:bidi/>'
    styled('jc.docx', ''.join([
        jc('Q01', None), jc('Q02', 'left'), jc('Q03', 'center'), jc('Q04', 'right'),
        jc('Q05', 'end'), jc('Q06', 'start'), jc('Q07', 'both'), jc('Q08', 'distribute'),
        jc('Q09', 'start', extra=bidi), jc('Q10', 'end', extra=bidi),
        jc('Q11', None, style='Centro'), jc('Q12', None, style='Hijo'),
        jc('Q13', 'right', style='Centro')]), styles())
    def head(val, content):
        return p(style='Titre1', extra_ppr='<w:jc w:val="%s"/>' % val, raw=content)

    pictured = []
    tag = 0
    for val in ('center', 'right'):
        for content in (drawing('rId5'), run('Named ') + drawing('rId5')):
            tag += 1
            pictured.append(head(val, content) + jc('Q%02d' % tag, None))
    write(folder / 'headpicture.docx', base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/media/image1.png', png(40, 30, (30, 90, 200))),
        ('word/styles.xml', styles()),
        ('word/document.xml', doc(''.join(pictured)))])

    both = '<w:pPrDefault><w:pPr><w:jc w:val="both"/></w:pPr></w:pPrDefault>'
    styled('jcdefaults.docx', jc('Q01', None) + jc('Q02', 'left') +
           jc('Q03', None, style='Izquierda') + jc('Q04', None, style='Centro'),
           styles(both))
    styled('jcnormal.docx', jc('Q01', None) + jc('Q02', 'left'),
           styles(normal='<w:pPr><w:jc w:val="right"/></w:pPr>'))

    lang = '<w:rPr><w:lang w:val="es-ES"/></w:rPr>'
    body = (p('Q01 ' + filler, extra_ppr='<w:jc w:val="both"/>') +
            p('Q02 ' + filler) +
            p('Q03 ' + 'Responsabilidades internacionalizacion ' * 6, 'Titre1'))
    styled('langdefaults.docx', body, styles('<w:rPrDefault>%s</w:rPrDefault>' % lang))
    styled('langnormal.docx', body, styles(normal=lang))
    styled('langnone.docx', body, styles())

    # Justified text around what interrupts it.
    j = '<w:jc w:val="both"/>'
    mixed = ''.join([
        p(raw=run('Q01 ' + filler) + run('negrita en medio ', '<w:b/>') + run(filler),
          extra_ppr=j),
        table((p('Q02 celda'), p('otra')), (p('abajo'), p('fin'))),
        p('Q03 ' + filler, extra_ppr=j),
        p('Q04 ' + filler, extra_ppr=numbered(1, 0) + j),
        p('Q05 ' + filler, extra_ppr=numbered(1, 1) + j),
        p(raw=run('Q06 nota') + '<w:r><w:footnoteReference w:id="1"/></w:r>' +
          run(' ' + filler), extra_ppr=j),
        p('Q07 ' + filler, extra_ppr=j)])
    write(folder / 'mixed.docx', base + [
        ('word/styles.xml', styles('<w:rPrDefault>%s</w:rPrDefault>' % lang)),
        ('word/numbering.xml', numbering_xml()),
        ('word/footnotes.xml', '<?xml version="1.0"?><w:footnotes %s><w:footnote w:id="1">'
         '%s</w:footnote></w:footnotes>' % (W, p('Nota ' + filler, extra_ppr=j))),
        ('word/document.xml', doc(mixed))])
    styled('spacing.docx', ''.join(p('Q%02d corto' % i) for i in range(1, 6)), styles())
    # Centred text long enough to cross screens and pages; a centred heading.
    styled('long-center.docx',
           p('Q00 Titulo', 'Titre1', '<w:jc w:val="center"/>') +
           jc('Q01', 'center', filler * 8), styles())


def edge_docs(folder, base):
    # What can push a justified or centred line past the margin: a line that
    # starts in a subscript, punctuation after a split word, a heading's tab.
    j = '<w:jc w:val="both"/>'
    sub = lambda t: run(t, '<w:vertAlign w:val="subscript"/>')
    write(folder / 'scripts.docx', base + [('word/document.xml', doc(''.join(
        p(raw=run('a' * n + ' the OR') + sub('MH') + run('. OR') + sub('MH') +
              run(' results for seven congeners were statistically significant, '
                  'whereas the others were not.'), extra_ppr=j)
        for n in range(1, 40))))])
    write(folder / 'longword.docx', base + [('word/document.xml', doc(''.join(
        p('%s = java.io.File(inputfilepath_%s));' % ('x' * n, 'y' * m))
        for n in range(1, 8) for m in range(1, 20))))])
    write(folder / 'tabheading.docx', base + [('word/styles.xml', STYLES),
        ('word/document.xml', doc(p(raw=run('9.') + '<w:r><w:tab/></w:r>' +
                                    run('Anexos del contrato firmado'),
                                    style='Titre1', extra_ppr='<w:jc w:val="center"/>')))])
    # What can put a line below the screen: a no-break space that has to wrap,
    # and a tall picture after a line of its own paragraph.
    write(folder / 'nbspwrap.docx', base + [('word/document.xml', doc(''.join(
        p('x' * (n % 37) + ' ' + ' '.join('W%04d\xa0ab' % (n * 20 + i) for i in range(20)))
        for n in range(1, 90))))])
    write(folder / 'tabpicture.docx', base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/media/image1.png', png(204, 257, (30, 90, 200))),
        ('word/document.xml', doc(''.join(
            p(raw='<w:r><w:br w:type="page"/><w:tab/></w:r>' + drawing('rId5', 1943100, 2447925)) +
            ''.join(p(' '.join('W%04d' % (n * 200 + i + j) for j in range(20)))
                    for i in range(0, 200, 20))
            for n in range(3))))])


def block_docs(folder, base):
    # A picture small enough to be inline, alone in its paragraph.
    write(folder / 'smallpicture.docx', base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/media/image1.png', png(24, 24, (30, 90, 200))),
        ('word/document.xml', doc((p('Before.') + p(raw=drawing('rId5')) + p('After.')) * 12))])
    # Headings at every distance from the bottom of a screen.
    # Pictures inside a sentence, small and block sized.
    write(folder / 'sentencepicture.docx', base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/media/image1.png', png(16, 12, (200, 30, 30))),
        ('word/media/image2.jpeg', png(300, 200, (30, 30, 200))),
        ('word/document.xml', doc(
            p(raw=run('Press the ') + drawing('rId5') + run(' button.')) +
            p(raw=run('Look at ') + drawing('rId6', 2857500, 1905000) + run(' this.'))))])
    write(folder / 'keep.docx', base + [('word/document.xml', doc(''.join(
        p('filler ' * (3 + i % 11)) + p('Head%02d' % i, 'Heading1') + p('body%02d text' % i)
        for i in range(80))))])


def relationships(*entries):
    kinds = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/'
    return ('<?xml version="1.0" encoding="UTF-8"?><Relationships '
            'xmlns="http://schemas.openxmlformats.org/package/2006/relationships">' +
            ''.join('<Relationship Id="%s" Type="%s%s" Target="%s"/>' % (i, kinds, kind, t)
                    for i, kind, t in entries) + '</Relationships>')


def package_docs(folder, base):
    # Nothing is where Word usually puts it; targets are absolute and relative.
    types = base[0]
    styles = RICH_STYLES
    body = (p('Moved Heading', 'Titre1') + p(raw=run('Body cites') + note_ref('footnote', 2) +
              note_ref('endnote', 2)) + p(raw=drawing('rId5')) + p(raw=drawing('rId6')))
    note = p(raw=run('MOVED FOOTNOTE') + drawing('rId5'))
    write(folder / 'moved.docx', [
        types, ('_rels/.rels', relationships(('rId1', 'officeDocument', '/doc/main.xml'))),
        ('doc/main.xml', doc(body)),
        ('doc/_rels/main.xml.rels', relationships(
            ('rId1', 'styles', 'look/styles2.xml'), ('rId2', 'footnotes', '/notes/fn.xml'),
            ('rId3', 'endnotes', '../notes/en.xml'), ('rId5', 'image', '../pics/a.png'),
            ('rId6', 'image', '/pics/b.png'))),
        ('doc/look/styles2.xml', styles),
        ('notes/fn.xml', notes_xml('footnote', [('2', None, note)])),
        ('notes/_rels/fn.xml.rels', relationships(('rId5', 'image', 'c.png'))),
        ('notes/en.xml', notes_xml('endnote', [('2', None, note_text('MOVED ENDNOTE'))])),
        ('pics/a.png', png(40, 30, (200, 0, 0))), ('pics/b.png', png(50, 30, (0, 200, 0))),
        ('notes/c.png', png(60, 30, (0, 0, 200)))])
    # Word's own name after a re-save.
    write(folder / 'document2.docx', [
        types, ('_rels/.rels', relationships(('rId1', 'officeDocument', 'word/document2.xml'))),
        ('word/document2.xml', doc(p('Second name.')))])
    # No package relationships, or ones naming a part that is not there.
    write(folder / 'norels.docx', [types, ('word/document.xml', doc(p('Default place.')))])
    write(folder / 'badrels.docx', [
        types, ('_rels/.rels', relationships(('rId1', 'officeDocument', 'gone/x.xml'))),
        ('word/document.xml', doc(p('Default place.')))])


def size_docs(folder, base):
    px = 9525  # EMU
    vml = ('<w:r><w:pict xmlns:v="urn:schemas-microsoft-com:vml"><v:shape style="position:static;width:60pt;height:36pt">'
           '<v:imagedata r:id="rId5"/></v:shape></w:pict></w:r>')
    plain = drawing('rId5').replace('<wp:extent cx="952500" cy="714375"/>', '')
    write(folder / 'sizes.docx', base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/media/image1.png', png(200, 120, (30, 90, 200))),
        ('word/document.xml', doc(''.join(p(raw=r) for r in (
            drawing('rId5', 100 * px, 60 * px), vml, drawing('rId5', 3000 * px, 1800 * px),
            drawing('rId5', 99999999999, 1), plain))))])


def table(*rows):
    return '<w:tbl><w:tblPr/>%s</w:tbl>' % ''.join(
        '<w:tr>%s</w:tr>' % ''.join('<w:tc><w:tcPr/>%s</w:tc>' % (c or '<w:p/>') for c in row)
        for row in rows)


def table_docs(folder, base):
    body = ''.join([
        p('Start.'),
        table((p('A1'), p('B1'), p('C1')), (p('A2'), '', p('C2')), ('', '', ''),
              ('', p('B4'), '')),
        table((p('Solo one') + p('Solo two'),), ('',)),
        table((p('One') + p('Two'), p('Three'))),
        table((p('Outer'), table((p('n1'), p('n2')), (p('n3'), p('n4'))) + p('tail'))),
        table((p(raw=drawing('rId5', 1905000, 952500)), p('Beside')),
              (p(raw=drawing('rId6')), p('Icon'))),
        p('End.'),
    ])
    write(folder / 'table.docx', base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/media/image1.png', png(200, 100, (30, 90, 200))),
        ('word/media/image2.jpeg', JPEG),
        ('word/document.xml', doc(body))])


def break_docs(folder, base):
    styles = ('<?xml version="1.0" encoding="UTF-8"?><w:styles %s>' % W +
              style('Titre1', 'heading 1') +
              style('Fresh', 'Fresh', '<w:pPr><w:pageBreakBefore/></w:pPr>') +
              style('Child', 'Child', '<w:basedOn w:val="Fresh"/>') +
              '</w:styles>')
    before, off = '<w:pageBreakBefore/>', '<w:pageBreakBefore w:val="0"/>'
    section = '<w:sectPr><w:pgSz w:w="11906" w:h="16838"/></w:sectPr>'
    body = ''.join([
        p('mark0', extra_ppr=before),
        p('mark1', extra_ppr=before),
        p('mark2', 'Child'),
        p('mark3', 'Child', off),
        p(raw='<w:r><w:br w:type="page"/></w:r>'),
        p('mark4', extra_ppr=before),
        p('mark5', extra_ppr=section),
        p('mark6 plain text after a section'),
        p('end of section', extra_ppr=section),
        p(''),
        p('mark7', 'Titre1'),
        p('', extra_ppr=section),
        p('mark8', 'Titre1'),
        p('mark9', 'Titre1'),
    ])
    write(folder / 'breaks.docx', base + [('word/styles.xml', styles),
                                          ('word/document.xml', doc(body))])


def numbered(num, level=None):
    ilvl = '' if level is None else '<w:ilvl w:val="%d"/>' % level
    return '<w:numPr>%s<w:numId w:val="%d"/></w:numPr>' % (ilvl, num)


def level(ilvl, fmt, text, start=1, extra=''):
    return ('<w:lvl w:ilvl="%d"><w:start w:val="%d"/><w:numFmt w:val="%s"/>%s<w:lvlText w:val="%s"/>'
            '<w:pPr><w:ind w:left="720"/></w:pPr><w:rPr><w:u w:val="single"/></w:rPr></w:lvl>'
            % (ilvl, start, fmt, extra, text))


def numbering_xml():
    def abstract(ident, *levels):
        return '<w:abstractNum w:abstractNumId="%d">%s</w:abstractNum>' % (ident, ''.join(levels))

    def num(ident, abstract_id, extra=''):
        return '<w:num w:numId="%d"><w:abstractNumId w:val="%d"/>%s</w:num>' % (ident, abstract_id, extra)

    linked = lambda name: '<w:pStyle w:val="%s"/>' % name
    abstracts = [
        abstract(0, level(0, 'decimal', '%1.'), level(1, 'decimal', '%1.%2.'),
                 level(2, 'lowerRoman', '(%3)')),
        abstract(1, level(0, 'bullet', '\uf0b7'), level(1, 'bullet', 'o')),
        abstract(2, level(0, 'upperLetter', '%1)', 26)),
        abstract(3, level(0, 'decimal', '%1', extra=linked('Titre1')),
                 level(1, 'decimal', '%1.%2', extra=linked('Titre2'))),
        abstract(4, '<w:numStyleLink w:val="MyList"/>'),
        abstract(5, '<w:styleLink w:val="MyList"/>', level(0, 'decimal', 'Art. %1')),
        abstract(6, level(0, 'upperRoman', '%1.'),
                 level(1, 'decimal', '%1.%2', extra='<w:isLgl/>')),
        abstract(7, level(0, 'decimalZero', '%1'),
                 level(1, 'ordinal', '%2', extra='<w:lvlRestart w:val="0"/>'),
                 level(2, 'none', '%3')),
    ]
    override = '<w:lvlOverride w:ilvl="0"><w:startOverride w:val="5"/></w:lvlOverride>'
    nums = [num(1, 0), num(2, 0), num(3, 0, override), num(4, 1), num(5, 2), num(6, 3),
            num(7, 4), num(12, 5), num(8, 6), num(9, 7),
            num(10, 0, '<w:lvlOverride w:ilvl="0">%s</w:lvlOverride>' % level(0, 'upperLetter', '%1:'))]
    return ('<?xml version="1.0" encoding="UTF-8"?><w:numbering %s>%s%s</w:numbering>'
            % (W, ''.join(abstracts), ''.join(nums)))


def numbering_docs(folder, base):
    styles = ('<?xml version="1.0" encoding="UTF-8"?><w:styles %s>' % W +
              style('Titre1', 'heading 1', '<w:pPr>%s</w:pPr>' % numbered(6)) +
              style('Titre2', 'heading 2') +
              style('Derived', 'Derived', '<w:basedOn w:val="Titre2"/>') +
              style('ListStyle', 'List Style', '<w:pPr>%s</w:pPr>' % numbered(4)) +
              style('SubList', 'Sub List', '<w:basedOn w:val="ListStyle"/>'
                    '<w:pPr><w:numPr><w:ilvl w:val="1"/></w:numPr></w:pPr>') +
              '</w:styles>')
    n = lambda text, num, lvl=0, st=None: p(text, st, numbered(num, lvl))
    in_box = '<w:r>%s</w:r>' % box(n('boxed', 1))
    cites = lambda text: p(raw=run(text) + note_ref('footnote', 2))
    deleted = numbered(1, 0) + '<w:rPr><w:del w:id="9" w:author="x"/></w:rPr>'
    body = ''.join([
        n('alpha', 1), n('beta', 1, 1), n('gamma', 1, 2), n('delta', 1, 1),
        n('eps', 2), n('zeta', 1, 1), n('', 1), p(extra_ppr=deleted), n('eta', 1),
        n('theta', 3), n('iota', 3), n('kappa', 1),
        n('lambda', 4), n('mu', 4, 1),
        n('nu', 5), n('xi', 5),
        n('omicron', 7), n('pi', 8), n('rho', 8, 1),
        n('sigma', 9), n('tau', 9, 1), n('upsilon', 9), n('phi', 9, 1), n('chi', 9, 2),
        n('letters', 10),
        n('unknown', 99), p('removed', 'ListStyle', numbered(0)),
        p('styled', 'ListStyle'), p('substyled', 'SubList'),
        p('direct level', 'ListStyle', '<w:numPr><w:ilvl w:val="1"/></w:numPr>'),
        p(raw=run('Host') + in_box),
        cites('cites'), n('after', 1),
        p('Results', 'Titre1'), p('Detail', 'Titre2'), p('Derived', 'Derived'),
        p('Unnumbered', 'Titre1', numbered(0)), n('Bulleted', 4, 0, 'Titre1'),
        table((p('Item'), n('x', 4)), (n('y', 4), p('z'))),
    ])
    note = (p(raw='<w:r><w:footnoteRef/></w:r>' + run(' Note text.')) +
            n('noteitem', 1) + n('second', 1))
    rels = [('rId1', 'styles', 'styles.xml'), ('rId2', 'footnotes', 'footnotes.xml'),
            ('rId3', 'numbering', 'lists/num2.xml')]
    common = [('word/styles.xml', styles), ('word/document.xml', doc(body)),
              ('word/footnotes.xml', notes_xml('footnote', [('2', None, note)]))]
    write(folder / 'numbering.docx', base + common + [
        ('word/_rels/document.xml.rels', relationships(*rels)),
        ('word/lists/num2.xml', numbering_xml())])
    # Usual name, no relationship.
    write(folder / 'numbering-usual.docx', base + common + [('word/numbering.xml', numbering_xml())])
    # A part that is not well formed: paragraphs that ask for a list get "- ".
    write(folder / 'numbering-broken.docx', base + common + [
        ('word/numbering.xml', numbering_xml()[:-40])])


def generate(folder):
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    base = [('[Content_Types].xml', '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>'),
            ('_rels/.rels', RELS), ('docProps/core.xml', CORE_XML)]
    write(folder / 'basic.docx', base + [('word/styles.xml', STYLES),
                                         ('word/document.xml', doc(basic_body()))])
    # The same package under Word's other names (macros, templates).
    for ext in ('docm', 'dotx', 'DOTM'):
        (folder / ('basic.' + ext)).write_bytes((folder / 'basic.docx').read_bytes())
    # Run formatting, footnotes/endnotes and pictures.
    rich_entries = base + [
        ('word/_rels/document.xml.rels', DOC_RELS),
        ('word/styles.xml', RICH_STYLES),
        ('word/document.xml', doc(rich_body())),
        ('word/footnotes.xml', notes_xml('footnote', [
            ('-1', 'separator', '<w:p><w:r><w:separator/></w:r></w:p>'),
            ('0', 'continuationSeparator', '<w:p><w:r><w:continuationSeparator/></w:r></w:p>'),
            ('2', None, note_text('FOOTNOTE ONE text')),
            ('3', None, '<w:p>' + run('FOOTNOTE TWO ') + run('NOTEBOLD', '<w:b/>') + '</w:p>'),
            ('4', None, note_text('UNREFERENCED note')),
        ])),
        ('word/endnotes.xml', notes_xml('endnote', [
            ('-1', 'separator', '<w:p><w:r><w:separator/></w:r></w:p>'),
            ('2', None, note_text('ENDNOTE TEXT')),
        ])),
        ('word/media/image1.png', png(64, 48, (200, 30, 30))),
        ('word/media/image2.jpeg', JPEG),
        ('word/media/image3.emf', b'\x01\x00\x00\x00 not a picture'),
    ]
    write(folder / 'rich.docx', rich_entries)
    # The same body with a note part that is not well-formed: the body survives.
    broken = [e for e in rich_entries if e[0] != 'word/footnotes.xml']
    broken.append(('word/footnotes.xml', notes_xml('footnote', [
        ('2', None, note_text('FOOTNOTE ONE text'))])[:-20]))
    write(folder / 'rich-brokennotes.docx', broken)
    # One bold italic run long enough to cross several pages.
    write(folder / 'longstyle.docx', base + [('word/document.xml', doc(
        p(raw=run('LONGBOLD ' * 500, '<w:b/><w:i/>') + run(' tailplain'))))])
    # Style ids Heading1/Title with no styles.xml part at all.
    write(folder / 'nostyles.docx', base + [('word/document.xml', doc(
        p('Heading One', 'Heading1') + p('Body text.') + p('Heading Two', 'Heading2')))])
    # Many chunks of document.xml, with w:t straddling the stream chunk size.
    body = ''.join(p('Paragraph %d marker %s' % (i, 'word ' * 12),
                     'Heading1' if i % 500 == 0 else None) for i in range(3000))
    write(folder / 'long.docx', base + [('word/document.xml', doc(body))])
    # A style change at every column of the line, followed by text that wraps.
    write(folder / 'midline.docx', base + [('word/document.xml', doc(''.join(
        p(raw=run('a' * n + ' ') + run('bold words', '<w:b/>') +
              run(' tail-end of a sentence that is long enough to wrap onto '
                  'the next line of the page.')) for n in range(1, 61)) +
        p(raw=run('LAST LINE') + '<w:r><w:br/></w:r>' + run('AFTER BREAK'))))])
    lost_text_docs(folder, base)
    index_docs(folder, base)
    break_docs(folder, base)
    numbering_docs(folder, base)
    table_docs(folder, base)
    size_docs(folder, base)
    package_docs(folder, base)
    block_docs(folder, base)
    wrap_docs(folder, base)
    layout_docs(folder, base)
    edge_docs(folder, base)
    write(folder / 'nodocument.docx', base + [('word/other.xml', '<x/>')])
    write(folder / 'malformed.docx', base + [('word/document.xml', doc(p('x'))[:-30])])
    (folder / 'corrupt.docx').write_bytes(b'PK\x03\x04 this is not a zip archive')
    # Zip bomb: 26 MiB of XML whitespace deflates to a few tens of KiB.
    huge = doc(p('x') + ' ' * (26 * 1024 * 1024))
    write(folder / 'huge.docx', base + [('word/document.xml', huge)])
    # Sample for library metadata: only core properties matter.
    write(folder / 'sample.docx', base + [('word/document.xml', doc(p('body')))])


if __name__ == '__main__':
    generate(sys.argv[1])

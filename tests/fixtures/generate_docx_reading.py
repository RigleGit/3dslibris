"""Generate owned .docx fixtures (zipfile + hand-written WordprocessingML).

No external dependencies. Usage: generate_docx_reading.py <output-dir>
The expected text/chapters are asserted by tests/test_book_parser_integration.cpp
and tests/test_library_metadata.sh, never derived from the production parser.
"""
import pathlib
import sys
import zipfile

W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'
EXTRA = ('xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
         'xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math" '
         'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"')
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


def generate(folder):
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    base = [('[Content_Types].xml', '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>'),
            ('_rels/.rels', RELS), ('docProps/core.xml', CORE_XML)]
    write(folder / 'basic.docx', base + [('word/styles.xml', STYLES),
                                         ('word/document.xml', doc(basic_body()))])
    # Style ids Heading1/Title with no styles.xml part at all.
    write(folder / 'nostyles.docx', base + [('word/document.xml', doc(
        p('Heading One', 'Heading1') + p('Body text.') + p('Heading Two', 'Heading2')))])
    # Many chunks of document.xml, with w:t straddling the stream chunk size.
    body = ''.join(p('Paragraph %d marker %s' % (i, 'word ' * 12),
                     'Heading1' if i % 500 == 0 else None) for i in range(3000))
    write(folder / 'long.docx', base + [('word/document.xml', doc(body))])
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

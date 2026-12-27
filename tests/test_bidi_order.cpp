// Visual order of mixed-direction text through the two production paths: the
// paginator (ShapeTextRunBidi + EmitFlowedShapedText) and PrepareDisplayUtf8.
// Expected strings are worked out by hand from UAX #9, left to right on screen.

#include "book/bidi_line_order.h"
#include "book/book_xml_text_emit.h"

#include "parse.h"
#include "shared/text_bidi_utils.h"
#include "shared/text_layout_utils.h"
#include "shared/text_token_utils.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {

XML_Size XMLCALL XML_GetCurrentLineNumber(XML_Parser) { return 0; }
XML_Size XMLCALL XML_GetCurrentColumnNumber(XML_Parser) { return 0; }
enum XML_Error XMLCALL XML_GetErrorCode(XML_Parser) { return XML_ERROR_NONE; }
const XML_LChar *XMLCALL XML_ErrorString(enum XML_Error) { return ""; }

}

namespace {

int failures = 0;

int MeasureMono(uint32_t, void *) { return 1; }

std::string Hex(const std::vector<uint32_t> &cps) {
  std::string out;
  char buf[16];
  for (size_t i = 0; i < cps.size(); i++) {
    std::snprintf(buf, sizeof(buf), "%04X ", cps[i]);
    out += buf;
  }
  return out;
}

void Expect(const std::string &label, const std::vector<uint32_t> &actual,
            const std::vector<uint32_t> &expected) {
  if (actual == expected)
    return;
  std::fprintf(stderr, "%s\n  expected %s\n  got      %s\n", label.c_str(),
               Hex(expected).c_str(), Hex(actual).c_str());
  failures++;
}

std::vector<uint32_t> Decode(const std::string &s) {
  std::vector<uint32_t> cps;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = s[i];
    const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    uint32_t cp = n == 1 ? c : c & (0x7F >> n);
    for (int k = 1; k < n; k++)
      cp = (cp << 6) | (s[i + k] & 0x3F);
    cps.push_back(cp);
    i += n;
  }
  return cps;
}

// Text of the page buffer, one entry per drawn line.
std::vector<std::vector<uint32_t> > Paginate(const char *text, int width) {
  parsedata_t p{};
  parse_init(&p);
  p.pen.x = 0;
  p.pen.y = 10;
  p.in_paragraph = true;

  book_xml_text_emit::FlowEmitMetrics metrics{};
  metrics.display_width = width;
  metrics.lineheight = 10;
  metrics.linespacing = 1;
  metrics.spaceadvance = 1;

  std::vector<text_layout_utils::ShapedGlyph> run;
  std::vector<text_bidi_utils::BidiRun> bidi_runs;
  bool has_rtl = false;
  text_layout_utils::ShapeTextRunBidi(text, std::strlen(text), NULL,
                                      MeasureMono, NULL, &run, &has_rtl, NULL,
                                      &bidi_runs);
  book_xml_text_emit::EmitFlowedShapedText(&p, text, run, has_rtl, bidi_runs,
                                           metrics, NULL, NULL);

  // Every case here starts with its paragraph's first strong letter.
  std::vector<uint32_t> buf(p.buf, p.buf + p.buflen), drawn;
  if ((unsigned char)text[0] >= 0x80)
    buf.insert(buf.begin(), TEXT_PARAGRAPH_RTL);
  page_search::Events events;
  if (bidi_line_order::Apply(buf.data(), (int)buf.size(), p.search_events, 14,
                             &drawn, &events))
    buf.swap(drawn);

  std::vector<std::vector<uint32_t> > lines(1);
  for (int i = 0; i < (int)buf.size();
       i = text_token_utils::NextToken(buf.data(), (int)buf.size(), i)) {
    const uint32_t c = buf[i];
    if (c == '\n')
      lines.push_back(std::vector<uint32_t>());
    else if (c >= ' ' && !text_token_utils::IsLayoutToken(c))
      lines.back().push_back(c);
  }
  return lines;
}

void Check(const std::string &label, const char *logical,
           const char *visual) {
  const std::vector<std::vector<uint32_t> > lines = Paginate(logical, 80);
  Expect(label + " (page)", lines[0], Decode(visual));

  std::string display;
  bool rtl = false;
  text_layout_utils::PrepareDisplayUtf8(logical, std::strlen(logical), &display,
                                        &rtl);
  Expect(label + " (display)", Decode(display), Decode(visual));
}

#define SHALOM "\u05E9\u05DC\u05D5\u05DD"
#define SHALOM_VISUAL "\u05DD\u05D5\u05DC\u05E9"
#define OLAM "\u05E2\u05D5\u05DC\u05DD"
#define OLAM_VISUAL "\u05DD\u05DC\u05D5\u05E2"

} // namespace

int main() {
  Check("two Hebrew words", SHALOM " " OLAM, OLAM_VISUAL " " SHALOM_VISUAL);

  // "dar ward": letters that only join rightwards, so both words come out in
  // isolated presentation forms.
  Check("two Arabic words",
        "\u062F\u0627\u0631 \u0648\u0631\u062F",
        "\uFEA9\uFEAD\uFEED \uFEAD\uFE8D\uFEA9");

  // Digits keep their own order and sit left of the word before them.
  Check("Hebrew word and number", "\u05E4\u05E8\u05E7 12",
        "12 \u05E7\u05E8\u05E4");

  Check("Latin word in RTL paragraph", SHALOM " abc " OLAM,
        OLAM_VISUAL " abc " SHALOM_VISUAL);

  Check("Hebrew phrase in LTR paragraph", "say " SHALOM " " OLAM " now",
        "say " OLAM_VISUAL " " SHALOM_VISUAL " now");

  // Rule L4: a bracket drawn right to left becomes its partner, so it still
  // opens towards the text it encloses.
  Check("Hebrew in parentheses", SHALOM " (" OLAM ")",
        "(" OLAM_VISUAL ") " SHALOM_VISUAL);

  Check("Arabic in guillemets and brackets",
        "\u062F\u0627\u0631 \u00AB\u0648\u0631\u062F\u00BB "
        "[\u062F\u0627\u0631]",
        "[\uFEAD\uFE8D\uFEA9] \u00AB\uFEA9\uFEAD\uFEED\u00BB "
        "\uFEAD\uFE8D\uFEA9");

  Check("Latin in parentheses in RTL paragraph", SHALOM " (abc) " OLAM,
        OLAM_VISUAL " (abc) " SHALOM_VISUAL);

  Check("number in brackets in RTL paragraph", SHALOM " [12]",
        "[12] " SHALOM_VISUAL);

  Check("Hebrew in parentheses in LTR paragraph", "say (" SHALOM ") now",
        "say (" SHALOM_VISUAL ") now");

  Check("unpaired bracket", SHALOM ") " OLAM,
        OLAM_VISUAL " (" SHALOM_VISUAL);

  Check("angle pairs outside ASCII", SHALOM " \u2039" OLAM "\u203A \u3008"
        OLAM "\u3009",
        "\u3008" OLAM_VISUAL "\u3009 \u2039" OLAM_VISUAL "\u203A "
        SHALOM_VISUAL);

  // Wrapping splits in logical order; each line is reordered on its own.
  const std::vector<std::vector<uint32_t> > wrapped =
      Paginate(SHALOM " " OLAM, 6);
  if (wrapped.size() != 2) {
    std::fprintf(stderr, "wrap: expected 2 lines, got %u\n",
                 (unsigned)wrapped.size());
    failures++;
  } else {
    Expect("wrap line 1", wrapped[0], Decode(SHALOM_VISUAL));
    Expect("wrap line 2", wrapped[1], Decode(OLAM_VISUAL));
  }

  if (failures)
    return 1;
  std::printf("All bidi order tests passed.\n");
  return 0;
}

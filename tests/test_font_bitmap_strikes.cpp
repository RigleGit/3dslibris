// A user font with 1-bit bitmaps must be drawn from its outlines, and a font
// that has nothing else must be refused instead of read as grey pixels.
#include "ui/text.h"
#include "ui/font_constants.h"
#include "test_assert.h"
#include <cstdlib>
#include <cstring>
#include <string>

// Real FontManager and FreeType; Text is configuration only for this test.
Text::Text() : reporter_(nullptr), fm(nullptr), tr(nullptr) {
  pixelsize = 12;
  margin.left = margin.right = margin.top = margin.bottom = 0;
}
Text::~Text() {}
int Text::GetStyle() { return TEXT_STYLE_REGULAR; }
u8 Text::GetCharCode(const char *, size_t, u32 *) { std::abort(); }
void TextRenderer::SetHit(bool) { std::abort(); }
int halt(Text *, const char *, int) { std::abort(); }

static const int kFlags = FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL;

// The glyph must be the outline one, measured and drawn with its advance.
static void ExpectOutlineGlyph(FontManager &manager, FT_Library library,
                               const std::string &path, FT_Face face) {
  FT_Face oracle;
  test::ExpectTrue("oracle", !FT_New_Face(library, path.c_str(), 0, &oracle));
  test::ExpectTrue("oracle size", !FT_Set_Pixel_Sizes(oracle, 0, 12));
  test::ExpectTrue("oracle glyph",
                   !FT_Load_Char(oracle, 'A', kFlags | FT_LOAD_NO_BITMAP));
  const FT_GlyphSlot want = oracle->glyph;
  const int measured = manager.GetAdvance('A', face);
  const FT_GlyphSlot got = manager.GetGlyph('A', kFlags, face);
  test::ExpectEq("measured advance", measured, (int)(want->advance.x >> 6));
  test::ExpectEq("drawn advance", (int)(got->advance.x >> 6), measured);
  test::ExpectEq("rows", (int)got->bitmap.rows, (int)want->bitmap.rows);
  test::ExpectEq("width", (int)got->bitmap.width, (int)want->bitmap.width);
  for (unsigned y = 0; y < want->bitmap.rows; ++y)
    test::ExpectTrue(
        "pixels",
        !memcmp(got->bitmap.buffer + y * got->bitmap.width,
                want->bitmap.buffer + y * want->bitmap.pitch,
                want->bitmap.width));
  FT_Done_Face(oracle);
}

int main() {
  const char *dir = std::getenv("TEST_BITMAP_FONT_DIR");
  test::ExpectNotNull("font dir", dir);
  const std::string strike = std::string(dir) + "/Strike.ttf";
  FT_Library library;
  test::ExpectTrue("freetype", !FT_Init_FreeType(&library));
  // The fixture really offers a 1-bit glyph at this size.
  {
    FT_Face face;
    test::ExpectTrue("open", !FT_New_Face(library, strike.c_str(), 0, &face));
    test::ExpectTrue("size", !FT_Set_Pixel_Sizes(face, 0, 12));
    test::ExpectTrue("load", !FT_Load_Char(face, 'A', kFlags));
    test::ExpectTrue("1-bit",
                     face->glyph->bitmap.pixel_mode == FT_PIXEL_MODE_MONO);
    FT_Done_Face(face);
  }
  Text text;
  FontManager manager(&text);
  manager.SetFontDir(dir);
  test::ExpectTrue("init", !manager.Init());
  manager.UnloadFallbackFonts();
  manager.SetFontFile("Strike.ttf", TEXT_STYLE_REGULAR);
  test::ExpectTrue("strike font accepted",
                   manager.GetFontFile(TEXT_STYLE_REGULAR) == "Strike.ttf");
  ExpectOutlineGlyph(manager, library, strike,
                     manager.GetFace(TEXT_STYLE_REGULAR));

  // Bitmaps only: the face in use stays.
  manager.SetFontFile("BitmapOnly.ttf", TEXT_STYLE_REGULAR);
  test::ExpectTrue("bitmap-only font refused",
                   manager.GetFontFile(TEXT_STYLE_REGULAR) == "Strike.ttf");
  test::ExpectTrue("bitmap-only fallback refused",
                   !manager.SetFallbackFile(
                       0, (std::string(dir) + "/BitmapOnly.ttf").c_str()));
  // Configured before start-up: the bundled font takes its place.
  {
    Text staged;
    FontManager configured(&staged);
    configured.SetFontDir(dir);
    configured.SetFontFile("BitmapOnly.ttf", TEXT_STYLE_REGULAR);
    test::ExpectTrue("init with bad font", !configured.Init());
    test::ExpectTrue("bundled font used",
                     configured.GetFontFile(TEXT_STYLE_REGULAR) ==
                         "LiberationSerif-Regular.ttf");
  }
  FT_Done_FreeType(library);
  puts("PASS: bitmap strikes are ignored and bitmap-only fonts refused");
  return 0;
}

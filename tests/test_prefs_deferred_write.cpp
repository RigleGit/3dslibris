#include "reader/reader_layout_state.h"
#include "reader/reader_control_scheme.h"
#include "settings/prefs.h"
#include "settings/prefs_file_utils.h"
#include "shared/orientation_utils.h"
#include "expat.h"
#include "formats/common/xml_parse_utils.h"
#include "library/browser_view_utils.h"
#include "settings/prefs_style_value_utils.h"
#include "settings/screen_idle_prefs_utils.h"
using settings::ClampLineSpacingSetting;
#include "shared/utf8_utils.h"
#include "ui/text_limits.h"
#include <sys/param.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <memory>
#include <new>
#include <sys/stat.h>
#include <unistd.h>
static bool reject_nothrow_allocations=false;
static unsigned rejected_nothrow_allocations=0;
void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  if (reject_nothrow_allocations) {
    ++rejected_nothrow_allocations;
    return nullptr;
  }
  return ::operator new(size);
}
typedef uint8_t u8;
typedef uint16_t u16;
#include "shared/text_token_constants.h"
#define DBG_LOGF(...) ((void)0)
static uint64_t now=0;
uint64_t osGetTime() { return now; }
namespace paths {
static std::string prefs_path;
std::string GetPrefsFile() { return prefs_path; }
std::string GetPrefsTempFile() { return prefs_path + ".tmp"; }
std::string GetPrefsSpareFile() { return prefs_path + ".old"; }
std::string GetPrefsBackupFile() { return prefs_path + ".bak"; }
std::string GetPrefsCorruptFile() { return prefs_path + ".corrupt"; }
std::string GetPrefsBackupCorruptFile() { return prefs_path + ".bak.corrupt"; }
}
// Host collaborators only store values or record external requests. XML,
// persistence, migration and restoration policy execute the actual Prefs code.
struct Text {
  struct { int top=0, left=0, bottom=0, right=0; } margin;
  int color=0, size=12, linespacing=0;
  std::string fonts[TEXT_STYLE_MONO_BOLDITALIC + 1], fallbacks[4], fontdir;
  int GetColorMode() const { return color; }
  void SetColorMode(int value) { color=value; }
  void MarkAllScreensDirty() {}
  int GetPixelSize() const { return size; }
  void SetPixelSize(u8 value) { size=value; }
  std::string GetFontFile(int style) const { return fonts[style]; }
  void SetFontFile(char *value, u8 style) { fonts[style]=value; }
  std::string GetFallbackFontFile(int slot) const { return fallbacks[slot]; }
  void SetFallbackFontFile(int slot, const char *value) { fallbacks[slot]=value; }
  void ClearFallbackFonts() { for (auto &font : fallbacks) font.clear(); }
  void AutoLoadFallbackFonts() {}
  void SetFontDir(const std::string &value) { fontdir=value; }
};
struct Book {
  std::string folder, filename;
  int position=0; bool browser_folder=false, wrap=false;
  uint32_t last_opened=0;
  int FontSize=-1, LineSpacing=-1, ParagraphSpacing=-1;
  int PublisherTextIndent=-1, PublisherBlockMargins=-1, PublisherHorizontalMargins=-1, TextAlign=-1;
  std::list<u16> bookmarks;
  bool IsBrowserFolder() const { return browser_folder; }
  int GetPosition() const { return position; }
  int pages=0, layout_pages=0;
  int GetPageCount() const { return pages; }
  int GetLayoutPageCount() const { return layout_pages; }
  void SetLayoutPageCount(int value) { layout_pages=value; }
  void SetPosition(int value) { position=value; }
  bool GetMobiLineWrapFix() const { return wrap; }
  void SetMobiLineWrapFix(bool value) { wrap=value; }
#define STYLE_STORAGE(name) \
  int GetStyle##name##Override() const { return name; } \
  void SetStyle##name##Override(int value) { name=value; }
  STYLE_STORAGE(FontSize)
  STYLE_STORAGE(LineSpacing)
  STYLE_STORAGE(ParagraphSpacing)
  STYLE_STORAGE(PublisherTextIndent)
  STYLE_STORAGE(PublisherBlockMargins)
  STYLE_STORAGE(PublisherHorizontalMargins)
  STYLE_STORAGE(TextAlign)
#undef STYLE_STORAGE
  std::string hyphenation;
  const std::string &GetHyphenationOverride() const { return hyphenation; }
  void SetHyphenationOverride(const std::string &value) { hyphenation=value; }
  uint32_t GetLastOpenedTime() const { return last_opened; }
  void SetLastOpenedTime(uint32_t value) { last_opened=value; }
  std::list<u16> &GetBookmarks() { return bookmarks; }
  const std::list<u16> &GetBookmarks() const { return bookmarks; }
  const char *GetFolderName() const { return folder.c_str(); }
  const char *GetFileName() const { return filename.c_str(); }
};
struct Button {};
struct App {
  std::unique_ptr<Text> ts;
  unsigned char portrait_orientation=0;
  bool landscape=false;
  reader::ReaderLayoutState reader_layout;
  int colorMode=0, reopen=0;
  App() {
    reader_layout.publisher_text_indent=false;
    reader_layout.publisher_block_margins=false;
    reader_layout.publisher_horizontal_margins=false;
  }
  std::string fontdir, bookdir, requested_folder, requested_file;
  std::vector<Book *> books;
  Book *current=nullptr, *selected=nullptr, *restore_result=nullptr;
  struct { int l=1, r=2, zl=3, zr=4; } key;
  int BookCount() const { return (int)books.size(); }
  Book *GetCurrentBook() const { return current; }
  void SetCurrentBook(Book *book) { current=book; }
  void SetSelectedBook(Book *book) { selected=book; }
  void SetColorMode(int mode);
  Book *shown=nullptr; // Selected together with its library page.
  void SelectBookAndShowPage(Book *book) { selected=shown=book; }
  Book *RestoreSavedBookSelection(const char *folder, const char *file) {
    requested_folder=folder; requested_file=file; return restore_result;
  }
  static App *GetInstance() { return nullptr; }
  // For the library's real folder-change cleanup.
  Prefs *prefs=nullptr;
  std::vector<Button *> buttons;
  void SetBrowserPageStart(int) {}
  void CloseBook() {
    assert(prefs->Write() == 0); // the reader saves progress before closing
    current=nullptr;
  }
  void CloseBookToReopenLater();
};
namespace reader_internal { static void ClearSavedRelayoutState(Book *) {} }
static int g_skin_mode = 0;
static void UiButtonSkin_SetColorMode(int mode) { g_skin_mode = mode; }
struct parsedata_t { Prefs *prefs=nullptr; Text *ts=nullptr; App *reporter=nullptr; Book *book=nullptr; };
static void parse_init(parsedata_t *data) { *data=parsedata_t(); }
namespace xml { namespace book {
int unknown(void *, const XML_Char *, XML_Encoding *) { return XML_STATUS_ERROR; }
} }
#include "shared/sd_space_monitor.h"
#define PARSEBUFSIZE (1024 * 64)
#define RECENT_BOOKS_TRACE 0
namespace font_config_utils { const char *FontPrefAttrForStyle(u8); bool StyleFromFontPrefAttr(const char *, u8 *); }
#include "prefs_read_callbacks.inc"
#include "prefs_deferred.inc"
#include "folder_change.inc"
static std::string ReadFile(const std::string &path) {
  FILE *f=fopen(path.c_str(), "rb"); assert(f);
  std::string contents; char buffer[256]; size_t n;
  while ((n=fread(buffer, 1, sizeof(buffer), f)) != 0) contents.append(buffer, n);
  assert(!ferror(f) && fclose(f) == 0); return contents;
}
static std::string ReadCurrent() { return ReadFile(paths::GetPrefsFile()); }
struct PersistedBook {
  std::string filename, folder, page, current;
  std::vector<std::string> bookmarks;
};
struct PersistedBooks {
  std::vector<PersistedBook> records;
  size_t active=std::string::npos;
};
static std::string Attribute(const XML_Char **attrs, const char *name) {
  for (size_t i=0; attrs[i]; i+=2)
    if (!strcmp(attrs[i], name)) return attrs[i+1];
  return std::string();
}
static void XMLCALL StartRecord(void *data, const XML_Char *name,
                                const XML_Char **attrs) {
  PersistedBooks &books=*static_cast<PersistedBooks *>(data);
  if (!strcmp(name, "book")) {
    assert(books.active == std::string::npos);
    PersistedBook record;
    record.filename=Attribute(attrs, "file");
    record.folder=Attribute(attrs, "folder");
    record.page=Attribute(attrs, "page");
    record.current=Attribute(attrs, "current");
    books.records.push_back(record);
    books.active=books.records.size()-1;
  } else if (!strcmp(name, "bookmark")) {
    assert(books.active != std::string::npos);
    books.records[books.active].bookmarks.push_back(Attribute(attrs, "page"));
  }
}
static void XMLCALL EndRecord(void *data, const XML_Char *name) {
  if (!strcmp(name, "book"))
    static_cast<PersistedBooks *>(data)->active=std::string::npos;
}
static const PersistedBook &FindRecord(const PersistedBooks &books,
                                     const char *filename, const char *folder) {
  const PersistedBook *found=nullptr;
  for (size_t i=0; i<books.records.size(); ++i) {
    const PersistedBook &record=books.records[i];
    if (record.filename == filename && record.folder == folder) {
      assert(!found); found=&record;
    }
  }
  assert(found); return *found;
}
static void WriteXml(const std::string &xml) {
  FILE *f=fopen(paths::GetPrefsFile().c_str(), "wb"); assert(f);
  assert(fwrite(xml.data(), 1, xml.size(), f) == xml.size() && fclose(f) == 0);
}
static void TestReadContracts() {
  // Failure before parsing must leave settings and the file available for retry.
  const std::string retry_xml="<dslibris><option time24h=\"0\"/><font size=\"18\"/></dslibris>";
  WriteXml(retry_xml);
  App retry_app; retry_app.ts.reset(new Text()); Prefs retry_prefs(&retry_app);
  rejected_nothrow_allocations=0;
  reject_nothrow_allocations=true;
  const int failed_read=retry_prefs.Read();
  reject_nothrow_allocations=false;
  assert(failed_read == XML_ERROR_NO_MEMORY);
  assert(rejected_nothrow_allocations == 1);
  assert(retry_prefs.time24h && retry_app.reader_layout.font_size == 12);
  assert(ReadCurrent() == retry_xml);
  assert(retry_prefs.Read() == 0 && !retry_prefs.time24h);
  assert(retry_app.reader_layout.font_size == 18);

  const int inputs[]={0, 7, 8, 12, 20, 21, 255};
  const int expected[]={8, 8, 8, 12, 20, 20, 20};
  for (size_t i=0; i<sizeof(inputs)/sizeof(inputs[0]); ++i) {
    const std::string size=std::to_string(inputs[i]);
    WriteXml("<dslibris><font size=\"" + size + "\"/><book file=\"size.epub\" fontSize=\"" + size + "\"/></dslibris>");
    App app; app.ts.reset(new Text()); Book book; book.filename="size.epub"; Prefs prefs(&app);
    assert(prefs.Read() == 0);
    prefs.ApplySavedBookState(&book); app.books={&book};
    assert(app.reader_layout.font_size == expected[i] && app.ts->GetPixelSize() == expected[i]);
    assert(book.FontSize == expected[i]);
  }
  struct Migration { const char *attrs; int book_sides; bool global_sides; };
  const Migration cases[]={
    {"publisherBlockMargins=\"0\"", 0, false},
    {"publisherBlockMargins=\"1\"", 1, true},
    {"", -1, false},
    {"publisherHorizontalMargins=\"-1\" publisherBlockMargins=\"0\"", -1, true},
    {"publisherHorizontalMargins=\"0\" publisherBlockMargins=\"1\"", 0, false},
    {"publisherHorizontalMargins=\"1\" publisherBlockMargins=\"0\"", 1, true},
  };
  for (const auto &row : cases) {
    WriteXml(std::string("<dslibris><paragraph ") + row.attrs + "/><book file=\"legacy.epub\" " + row.attrs + "/></dslibris>");
    App app; app.ts.reset(new Text()); Book book; book.filename="legacy.epub"; Prefs prefs(&app);
    assert(prefs.Read() == 0);
    prefs.ApplySavedBookState(&book); app.books={&book};
    assert(book.PublisherHorizontalMargins == row.book_sides);
    assert(app.reader_layout.publisher_horizontal_margins == row.global_sides);
  }
  // Deferred restoration owns bookmarks even when the library is not loaded.
  WriteXml("<dslibris><book file=\"A &amp; B.epub\" folder=\"books/nested\" page=\"6\" current=\"1\"><bookmark page=\"3\"/></book></dslibris>");
  App app; app.ts.reset(new Text()); Book book; app.restore_result=&book; Prefs prefs(&app);
  assert(prefs.Read() == 0 && prefs.ApplyPendingCurrentBookRestore());
  assert(app.shown == &book && "a restored book must be shown on its library page");
  assert(app.requested_file == "A & B.epub" && app.requested_folder == "books/nested");
  assert(book.position == 5 && book.bookmarks == std::list<u16>{2});
  assert(!prefs.ApplyPendingCurrentBookRestore() && book.bookmarks.size() == 1);
  assert(prefs.Read() == 0); app.restore_result=nullptr;
  assert(!prefs.ApplyPendingCurrentBookRestore());
  app.restore_result=&book; assert(!prefs.ApplyPendingCurrentBookRestore());
  // Real stream parser rejects malformed input; absent main file uses backup.
  // Without a usable backup the parse failure is reported.
  remove(paths::GetPrefsBackupFile().c_str());
  WriteXml("<dslibris><font></dslibris>"); assert(prefs.Read() != 0);
  WriteXml("<dslibris><option time24h=\"0\"/></dslibris>");
  assert(rename(paths::GetPrefsFile().c_str(), paths::GetPrefsBackupFile().c_str()) == 0);
  Prefs backup(&app); assert(backup.Read() == 0 && !backup.time24h);
  assert(remove(paths::GetPrefsBackupFile().c_str()) == 0);
  assert(backup.Read() == 255 && !backup.ApplyPendingCurrentBookRestore());
}
// Saved book state must reach the XML the same way through every route that
// applies it to a Book: read, deferred current-book restore and library rescan.
static void TestSavedBookStateBytes() {
  const std::string full=" mobiLineWrapFix=\"1\" fontSize=\"14\" lineSpacing=\"3\" paragraphSpacing=\"2\" publisherTextIndent=\"1\" publisherBlockMargins=\"0\" publisherHorizontalMargins=\"1\" textAlign=\"2\" hyphenation=\"en-gb\" lastOpened=\"1700000000\"";
  const std::string marks="<bookmark page=\"3\" /><bookmark page=\"9\" />";
  WriteXml("<dslibris><books>"
           "<book file=\"read.epub\" folder=\"f\" page=\"12\"" + full + ">" + marks + "</book>"
           "<book file=\"now.epub\" folder=\"f\" page=\"5\"" + full + " current=\"1\">" + marks + "</book>"
           "<book file=\"later.epub\" folder=\"f\" page=\"7\"" + full + ">" + marks + "</book>"
           "</books></dslibris>");
  App app; app.ts.reset(new Text());
  Book read, now, later;
  read.folder=now.folder=later.folder="f";
  read.filename="read.epub"; now.filename="now.epub"; later.filename="later.epub";
  app.restore_result=&now;
  Prefs prefs(&app);
  assert(prefs.Read() == 0);
  // The library applies the saved state on discovery, then restores the
  // current book on top of it.
  prefs.ApplySavedBookState(&read);
  prefs.ApplySavedBookState(&now);
  prefs.ApplySavedBookState(&later);
  assert(prefs.ApplyPendingCurrentBookRestore());
  app.books={&read, &now, &later};
  assert(prefs.Write() == 0);
  const std::string out=ReadCurrent();
  const size_t begin=out.find("\t\t<book "), end=out.find("\t</books>");
  std::string records[3];
  const char *names[]={"later.epub", "now.epub", "read.epub"};
  const char *pages[]={"7", "5", "12"};
  size_t total=0;
  for (int i=0;i<3;++i) {
    records[i]=std::string("\t\t<book file=\"") + names[i] + "\" folder=\"f\" page=\"" + pages[i] + "\"" + full +
        (i == 1 ? " current=\"1\"" : "") + ">\n"
        "\t\t\t<bookmark page=\"3\" word=\"0\" />\n"
        "\t\t\t<bookmark page=\"9\" word=\"0\" />\n"
        "\t\t</book>\n";
    assert(out.find(records[i]) != std::string::npos);
    total+=records[i].size();
  }
  assert(end - begin == total);
}
static void TestEbookImagesOption() {
  App owner; owner.ts.reset(new Text());
  const char *attrs[]={"", " disableEbookImages=\"1\"", " disableEbookImages=\"0\""};
  const char *saved[]={"disableEbookImages=\"0\"", "disableEbookImages=\"1\"", "disableEbookImages=\"0\""};
  for (int i=0;i<3;++i) {
    WriteXml(std::string("<dslibris><option")+attrs[i]+"/></dslibris>");
    Prefs prefs(&owner);
    assert(prefs.Read()==0 && prefs.Write()==0);
    assert(ReadCurrent().find(saved[i])!=std::string::npos);
    Prefs restarted(&owner);
    assert(restarted.Read()==0 && restarted.Write()==0);
    assert(ReadCurrent().find(saved[i])!=std::string::npos);
  }
}
static void TestControlSchemeOption() {
  App owner; owner.ts.reset(new Text());
  // Missing attributes fall back to Default and are written back as 0.
  WriteXml("<dslibris><option time24h=\"1\"/></dslibris>");
  Prefs missing(&owner);
  assert(missing.Read()==0);
  assert(missing.control_scheme_portrait==CONTROL_SCHEME_DEFAULT);
  assert(missing.control_scheme_landscape==CONTROL_SCHEME_DEFAULT);
  assert(missing.Write()==0);
  std::string out=ReadCurrent();
  assert(out.find("controlsPortrait=\"0\"")!=std::string::npos);
  assert(out.find("controlsLandscape=\"0\"")!=std::string::npos);
  // Every valid id round-trips per orientation group.
  for (int p=0;p<(int)CONTROL_SCHEME_COUNT;++p) {
    for (int l=0;l<(int)CONTROL_SCHEME_COUNT;++l) {
      Prefs w(&owner); assert(w.Read()==0);
      w.control_scheme_portrait=(uint8_t)p; w.control_scheme_landscape=(uint8_t)l;
      assert(w.Write()==0);
      Prefs r(&owner); assert(r.Read()==0);
      assert(r.control_scheme_portrait==p && r.control_scheme_landscape==l);
    }
  }
  // Out-of-range and junk values clamp to Default.
  const char *bad[]={"99","-1","abc","256","2"};
  for (int i=0;i<5;++i) {
    WriteXml(std::string("<dslibris><option controlsPortrait=\"")+bad[i]+"\" controlsLandscape=\""+bad[i]+"\"/></dslibris>");
    Prefs c(&owner); assert(c.Read()==0);
    assert(c.control_scheme_portrait==CONTROL_SCHEME_DEFAULT);
    assert(c.control_scheme_landscape==CONTROL_SCHEME_DEFAULT);
  }
}
static void TestScreenIdleOptions() {
  App owner; owner.ts.reset(new Text());
  // Absent attributes keep the defaults and are written back.
  WriteXml("<dslibris><option time24h=\"1\"/></dslibris>");
  Prefs missing(&owner);
  assert(missing.Read()==0);
  assert(missing.dim_screens_min==3 && missing.screens_off_min==10);
  assert(missing.Write()==0);
  std::string out=ReadCurrent();
  assert(out.find("dimScreensMin=\"3\"")!=std::string::npos);
  assert(out.find("screensOffMin=\"10\"")!=std::string::npos);
  // Valid values, including Off, round-trip.
  const int dims[]={0,5}, offs[]={30,0};
  for (int i=0;i<2;++i) {
    Prefs w(&owner); assert(w.Read()==0);
    w.dim_screens_min=(uint8_t)dims[i]; w.screens_off_min=(uint8_t)offs[i];
    assert(w.Write()==0);
    Prefs r(&owner); assert(r.Read()==0);
    assert(r.dim_screens_min==dims[i] && r.screens_off_min==offs[i]);
  }
  // Unknown values snap to the nearest valid choice; junk becomes Off.
  WriteXml("<dslibris><option dimScreensMin=\"7\" screensOffMin=\"20\"/></dslibris>");
  Prefs snapped(&owner); assert(snapped.Read()==0);
  assert(snapped.dim_screens_min==5 && snapped.screens_off_min==15);
  WriteXml("<dslibris><option dimScreensMin=\"999\" screensOffMin=\"-3\"/></dslibris>");
  Prefs extreme(&owner); assert(extreme.Read()==0);
  assert(extreme.dim_screens_min==5 && extreme.screens_off_min==0);
}
static void TestParagraphPreferenceContracts() {
  struct Case {
    const char *attrs;
    int spacing, indent, line_spacing, renderer_spacing;
    bool text_indent, block_margins, horizontal_margins;
  };
  const Case cases[] = {
    {nullptr, 2, 3, 5, 11, true, false, true},
    {"", 2, 3, 5, 11, true, false, false},
    {"lineSpacing=\"-4\"", 2, 3, 0, 0, true, false, false},
    {"lineSpacing=\"99\"", 2, 3, 16, 16, true, false, false},
    {"lineSpacing=\"7\"", 2, 3, 7, 7, true, false, false},
    {"lineSpacing=\"noise\"", 2, 3, 0, 0, true, false, false},
    {"spacing=\"-1\" indent=\"258\"", 255, 2, 5, 11, true, false, false},
    {"spacing=\"260\" indent=\"-2\" lineSpacing=\"16\"", 4, 254, 16, 16, true, false, false},
    {"publisherBlockMargins=\"1\"", 2, 3, 5, 11, true, true, true},
    {"publisherHorizontalMargins=\"0\" publisherBlockMargins=\"1\"", 2, 3, 5, 11, true, true, false},
    {"publisherBlockMargins=\"1\" publisherHorizontalMargins=\"0\"", 2, 3, 5, 11, true, true, false},
    {"publisherTextIndent=\"0\" publisherBlockMargins=\"0\" publisherHorizontalMargins=\"-1\"", 2, 3, 5, 11, false, false, true},
    {"ignored=\"x\" publisherTextIndent=\"text\"", 2, 3, 5, 11, false, false, false},
    {"spacing=\"\" indent=\"junk\" lineSpacing=\" +4suffix\"", 0, 0, 4, 4, true, false, false},
  };
  for (const auto &row : cases) {
    WriteXml(row.attrs ? std::string("<dslibris><paragraph ") + row.attrs + "/></dslibris>"
                       : "<dslibris/>");
    App app; app.ts.reset(new Text()); Prefs prefs(&app);
    app.reader_layout.paragraph_spacing=2; app.reader_layout.paragraph_indent=3; app.reader_layout.line_spacing=5;
    app.ts->linespacing=11; app.reader_layout.publisher_text_indent=true;
    app.reader_layout.publisher_block_margins=false; app.reader_layout.publisher_horizontal_margins=true;
    assert(prefs.Read() == 0);
    assert(app.reader_layout.paragraph_spacing == row.spacing && app.reader_layout.paragraph_indent == row.indent);
    assert(app.reader_layout.line_spacing == row.line_spacing && app.ts->linespacing == row.renderer_spacing);
    assert(app.reader_layout.publisher_text_indent == row.text_indent && app.reader_layout.publisher_block_margins == row.block_margins);
    assert(app.reader_layout.publisher_horizontal_margins == row.horizontal_margins);
    assert(prefs.Write() == 0);
    App restarted; restarted.ts.reset(new Text()); Prefs loaded(&restarted);
    assert(loaded.Read() == 0);
    assert(restarted.reader_layout.paragraph_spacing == row.spacing && restarted.reader_layout.paragraph_indent == row.indent);
    // Writer always emits lineSpacing, so a fresh session receives the App value.
    assert(restarted.reader_layout.line_spacing == row.line_spacing && restarted.ts->linespacing == row.line_spacing);
    assert(restarted.reader_layout.publisher_text_indent == row.text_indent && restarted.reader_layout.publisher_block_margins == row.block_margins);
    assert(restarted.reader_layout.publisher_horizontal_margins == row.horizontal_margins);
  }
  WriteXml("<dslibris><paragraph lineSpacing=\"17\" publisherBlockMargins=\"1\"/><paragraph spacing=\"4\"/></dslibris>");
  App app; app.ts.reset(new Text()); Prefs prefs(&app);
  assert(prefs.Read() == 0 && app.reader_layout.paragraph_spacing == 4);
  assert(app.reader_layout.line_spacing == 16 && app.ts->linespacing == 16);
  assert(app.reader_layout.publisher_block_margins && app.reader_layout.publisher_horizontal_margins);
  // A broken file is validated first: none of its completed tags are applied.
  remove(paths::GetPrefsBackupFile().c_str());
  WriteXml("<dslibris><paragraph spacing=\"9\" lineSpacing=\"8\"/><broken></dslibris>");
  assert(prefs.Read() != 0 && app.reader_layout.paragraph_spacing == 4);
  assert(app.reader_layout.line_spacing == 16 && app.ts->linespacing == 16);
  // Global alignment mode: 0 editorial, 1 left, 2 justify; junk means editorial.
  for (int mode = 0; mode < 3; ++mode) {
    WriteXml(std::string("<dslibris><paragraph textAlign=\"") + std::to_string(mode) + "\"/></dslibris>");
    App aligned; aligned.ts.reset(new Text()); Prefs aligned_prefs(&aligned);
    assert(aligned_prefs.Read() == 0 && aligned.reader_layout.text_align_mode == mode);
    assert(aligned_prefs.Write() == 0);
    App again; again.ts.reset(new Text()); Prefs again_prefs(&again);
    assert(again_prefs.Read() == 0 && again.reader_layout.text_align_mode == mode);
  }
  for (const char *junk : {"7", "-1", "x"}) {
    WriteXml(std::string("<dslibris><paragraph textAlign=\"") + junk + "\"/></dslibris>");
    App aligned; aligned.ts.reset(new Text()); aligned.reader_layout.text_align_mode = 2;
    Prefs aligned_prefs(&aligned);
    assert(aligned_prefs.Read() == 0 && aligned.reader_layout.text_align_mode == 0);
  }
  WriteXml("<dslibris><paragraph spacing=\"1\"/></dslibris>");
  App legacy; legacy.ts.reset(new Text()); Prefs legacy_prefs(&legacy);
  assert(legacy_prefs.Read() == 0 && legacy.reader_layout.text_align_mode == 0);
  // Hyphenation: default on, absent keeps it on, explicit 0/1 round-trips.
  assert(legacy.reader_layout.hyphenation);
  for (int on = 0; on < 2; ++on) {
    WriteXml(std::string("<dslibris><paragraph hyphenation=\"") + std::to_string(on) + "\"/></dslibris>");
    App h; h.ts.reset(new Text()); Prefs h_prefs(&h);
    assert(h_prefs.Read() == 0 && h.reader_layout.hyphenation == (on != 0));
    assert(h_prefs.Write() == 0);
    App h2; h2.ts.reset(new Text()); Prefs h2_prefs(&h2);
    assert(h2_prefs.Read() == 0 && h2.reader_layout.hyphenation == (on != 0));
  }
  puts("PASS: paragraph defaults, byte conversion, limits, legacy migration and save/read");
}

static void CleanPrefsFiles() {
  const std::string main=paths::GetPrefsFile();
  remove(main.c_str()); remove((main + ".tmp").c_str());
  remove((main + ".old").c_str()); remove((main + ".bak").c_str());
  remove((main + ".corrupt").c_str()); remove((main + ".bak.corrupt").c_str());
}
static void WriteRaw(const std::string &path, const std::string &xml) {
  FILE *f=fopen(path.c_str(), "wb"); assert(f);
  assert(fwrite(xml.data(), 1, xml.size(), f) == xml.size() && fclose(f) == 0);
}
static bool Exists(const std::string &path) { return access(path.c_str(), F_OK) == 0; }
static void TestCorruptMainRecovery() {
  CleanPrefsFiles();
  // A good file produced by the real writer: book at page 83.
  App source; source.ts.reset(new Text()); Prefs writer(&source);
  Book saved; saved.folder="books"; saved.filename="novel.epub"; saved.position=82;
  source.books={&saved}; source.current=&saved;
  assert(writer.Write() == 0);
  const std::string good=ReadCurrent();
  CleanPrefsFiles();
  WriteRaw(paths::GetPrefsBackupFile(), good);
  const std::string truncated=
      "<dslibris format=\"2\">\n<option swapshoulder=\"1\" time24h=\"0\" />\n<font size=\"20\"";
  WriteXml(truncated);

  App app; app.ts.reset(new Text()); Book book; book.folder="books"; book.filename="novel.epub";
  Prefs prefs(&app);
  assert(prefs.Read() == 0);
  assert(prefs.time24h);  // partial main must not leak
  assert(app.reader_layout.font_size == 12);
  prefs.ApplySavedBookState(&book);
  app.books={&book};
  assert(book.position == 82);
  assert(prefs.Write() == 0);
  assert(ReadFile(paths::GetPrefsBackupFile()) == good);  // .bak survives the write
  App again; again.ts.reset(new Text()); Prefs fresh(&again);
  assert(fresh.Read() == 0);
  Book later; later.folder="books"; later.filename="novel.epub";
  fresh.ApplySavedBookState(&later);
  assert(later.position == 82);
  // A second write keeps the main file valid and does not touch .bak again.
  prefs.show_time_remaining=true; assert(prefs.Write() == 0);
  assert(ReadFile(paths::GetPrefsBackupFile()) != truncated);

  // First boot: nothing on disk, nothing to protect, writes normally.
  CleanPrefsFiles();
  App boot; boot.ts.reset(new Text()); Prefs first(&boot);
  assert(first.Read() == 255);
  assert(first.Write() == 0 && Exists(paths::GetPrefsFile()));

  // Valid main plus valid backup keeps the ordinary rotation.
  // Older versions wrote swapshoulder; such a file still reads.
  const std::string main_xml=
      "<dslibris><option swapshoulder=\"1\" time24h=\"0\"/></dslibris>";
  CleanPrefsFiles();
  WriteXml(main_xml); WriteRaw(paths::GetPrefsBackupFile(), good);
  App ok_app; ok_app.ts.reset(new Text()); Prefs ok_prefs(&ok_app);
  assert(ok_prefs.Read() == 0 && !ok_prefs.time24h);
  assert(ok_prefs.Write() == 0);
  assert(ReadFile(paths::GetPrefsBackupFile()) == main_xml);

  // Both copies unreadable: start from defaults, but move the damaged copies
  // to their .corrupt names (replacing older ones) before writing.
  CleanPrefsFiles();
  const std::string bad_main="<dslibris><font></dslibris>", bad_bak="<dslibris><option";
  WriteXml(bad_main); WriteRaw(paths::GetPrefsBackupFile(), bad_bak);
  WriteRaw(paths::GetPrefsCorruptFile(), "older");
  App bad; bad.ts.reset(new Text()); Prefs damaged(&bad);
  assert(damaged.Read() != 0);
  assert(damaged.Write() == 0);
  assert(ReadFile(paths::GetPrefsCorruptFile()) == bad_main);
  assert(ReadFile(paths::GetPrefsBackupCorruptFile()) == bad_bak);
  assert(!Exists(paths::GetPrefsBackupFile()));
  App reread; reread.ts.reset(new Text()); Prefs after(&reread);
  assert(after.Read() == 0);
  // Saving keeps working afterwards and the set-aside copies stay put.
  damaged.show_time_remaining=true; assert(damaged.Write() == 0);
  assert(ReadFile(paths::GetPrefsCorruptFile()) == bad_main);
  assert(ReadFile(paths::GetPrefsBackupCorruptFile()) == bad_bak);

  // Only the backup exists and it is damaged: it is moved aside as well.
  CleanPrefsFiles();
  WriteRaw(paths::GetPrefsBackupFile(), bad_bak);
  App lone; lone.ts.reset(new Text()); Prefs lone_prefs(&lone);
  assert(lone_prefs.Read() != 0);
  assert(lone_prefs.Write() == 0);
  assert(ReadFile(paths::GetPrefsBackupCorruptFile()) == bad_bak);
  assert(!Exists(paths::GetPrefsCorruptFile()));

  // If a damaged copy cannot be moved aside, nothing overwrites it and the
  // write stays pending.
  CleanPrefsFiles();
  WriteXml(bad_main); WriteRaw(paths::GetPrefsBackupFile(), bad_bak);
  const std::string stuck=paths::GetPrefsCorruptFile();
  assert(mkdir(stuck.c_str(), 0700) == 0);
  WriteRaw(stuck + "/keep", "x");
  App jam; jam.ts.reset(new Text()); Prefs jammed(&jam);
  assert(jammed.Read() != 0);
  assert(jammed.Write() != 0);
  assert(ReadCurrent() == bad_main);
  remove((stuck + "/keep").c_str()); rmdir(stuck.c_str());
  now=200000; assert(jammed.FlushPendingWrite());
  assert(ReadFile(paths::GetPrefsCorruptFile()) == bad_main);
  CleanPrefsFiles();
  puts("PASS: corrupt main falls back to backup without losing it");
}
// Re-entering a folder builds new Book objects; the date of a book read since
// the settings file was loaded must be the new one.
static void TestColorModeRead() {
  CleanPrefsFiles();
  WriteXml("<dslibris><screen colorMode=\"3\"/></dslibris>");
  App app; app.ts.reset(new Text()); Prefs prefs(&app);
  g_skin_mode=0;
  assert(prefs.Read() == 0);
  assert(app.colorMode == 3 && app.ts->color == 3 && g_skin_mode == 3);
  CleanPrefsFiles();
}
static void TestLastOpenedSurvivesReentry() {
  CleanPrefsFiles();
  WriteXml("<dslibris><books><book file=\"a.epub\" folder=\"f\" page=\"2\" lastOpened=\"100\"/>"
           "<book file=\"b.epub\" folder=\"f\" lastOpened=\"100\"/></books></dslibris>");
  App app; app.ts.reset(new Text()); Prefs prefs(&app);
  assert(prefs.Read() == 0);
  Book a, b; a.folder=b.folder="f"; a.filename="a.epub"; b.filename="b.epub";
  prefs.ApplySavedBookState(&a); prefs.ApplySavedBookState(&b);
  assert(a.last_opened == 100 && b.last_opened == 100);
  a.last_opened=200; app.books={&a, &b};
  assert(prefs.Write() == 0);
  Book again; again.folder="f"; again.filename="a.epub";
  prefs.ApplySavedBookState(&again);
  assert(again.last_opened == 200 && "the old date must not come back");
  // An entry without a saved position still keeps its date.
  Book other; other.folder="f"; other.filename="b.epub";
  prefs.ApplySavedBookState(&other);
  assert(other.last_opened == 100);
  CleanPrefsFiles();
  puts("PASS: last-opened date survives re-entering a folder");
}
static size_t Count(const std::string &text, const std::string &part) {
  size_t n=0;
  for (size_t at=text.find(part); at != std::string::npos; at=text.find(part, at + 1)) ++n;
  return n;
}
// v2.6.4 and older saved no folder. The first book listed with that file name
// takes the entry; an entry with the folder always wins.
static void TestEntriesWithoutFolder() {
  CleanPrefsFiles();
  WriteXml("<dslibris><books>"
           "<book file=\"old.epub\" page=\"12\" fontSize=\"14\"><bookmark page=\"3\"/></book>"
           "<book file=\"kept.epub\" page=\"40\"/>"
           "<book file=\"kept.epub\" folder=\"b\" page=\"7\"/>"
           "<book file=\"last.epub\" page=\"9\" current=\"1\"><bookmark page=\"5\"/></book>"
           "</books></dslibris>");
  App app; app.ts.reset(new Text()); Prefs prefs(&app);
  assert(prefs.Read() == 0);
  Book first, second, exact, last;
  first.folder=last.folder="a"; second.folder=exact.folder="b";
  first.filename=second.filename="old.epub"; exact.filename="kept.epub"; last.filename="last.epub";
  app.books={&first, &second, &exact, &last};
  for (Book *book : app.books) prefs.ApplySavedBookState(book);
  app.restore_result=&last;
  assert(prefs.ApplyPendingCurrentBookRestore());
  assert(first.position == 11 && first.FontSize == 14 && first.bookmarks == std::list<u16>{2});
  assert(second.position == 0 && second.FontSize == -1 && second.bookmarks.empty());
  assert(exact.position == 6);
  assert(last.position == 8 && last.bookmarks == std::list<u16>{4} && app.current == &last);
  assert(prefs.Write() == 0);
  const std::string out=ReadCurrent();
  assert(Count(out, "file=\"old.epub\" folder=\"\"") == 0);
  assert(Count(out, "file=\"old.epub\" folder=\"a\" page=\"12\"") == 1);
  assert(Count(out, "file=\"last.epub\"") == 1);
  assert(Count(out, "fontSize=\"14\"") == 1 && Count(out, "<bookmark page=\"3\"") == 1);
  // Not asked for, so still there for later.
  assert(Count(out, "file=\"kept.epub\" folder=\"\" page=\"40\"") == 1);
  CleanPrefsFiles();
  puts("PASS: saved state without a folder moves to the first book with that name");
}
// Later versions left the old entry in the file and added one on page 1.
static void TestEntriesWithoutFolderAfterUpdate() {
  CleanPrefsFiles();
  WriteXml("<dslibris><books>"
           "<book file=\"new.epub\" page=\"12\"><bookmark page=\"3\"/></book>"
           "<book file=\"new.epub\" folder=\"a\" page=\"1\"/>"
           "<book file=\"opened.epub\" page=\"40\"/>"
           "<book file=\"opened.epub\" folder=\"a\" page=\"1\" lastOpened=\"1700000000\"/>"
           "<book file=\"marked.epub\" page=\"50\"/>"
           "<book file=\"marked.epub\" folder=\"a\" page=\"1\"><bookmark page=\"2\"/></book>"
           "</books></dslibris>");
  App app; app.ts.reset(new Text()); Prefs prefs(&app);
  assert(prefs.Read() == 0);
  Book fresh, opened, marked;
  fresh.folder=opened.folder=marked.folder="a";
  fresh.filename="new.epub"; opened.filename="opened.epub"; marked.filename="marked.epub";
  app.books={&fresh, &opened, &marked};
  for (Book *book : app.books) prefs.ApplySavedBookState(book);
  assert(fresh.position == 11 && fresh.bookmarks == std::list<u16>{2});
  assert(opened.position == 0);
  assert(marked.position == 0 && marked.bookmarks == std::list<u16>{1});
  assert(prefs.Write() == 0);
  assert(Count(ReadCurrent(), "file=\"new.epub\"") == 1);
  CleanPrefsFiles();
  puts("PASS: an old entry replaces one written for a book never read");
}
static std::string SavedBooks(const std::string &xml) {
  return xml.substr(xml.find("<books"));
}
// Every member of SavedBookState, none at its default.
static void ExpectEverySavedField(const SavedBookState &state) {
  assert(state.position == 12 && state.page_count == 80);
  assert(state.mobi_line_wrap_fix);
  assert(state.style_font_size == 14 && state.style_line_spacing == 3);
  assert(state.style_paragraph_spacing == 2);
  assert(state.style_publisher_text_indent == 1);
  assert(state.style_publisher_block_margins == 0);
  assert(state.style_publisher_horizontal_margins == 1);
  assert(state.style_text_align == 2 && state.hyphenation == "en-gb");
  assert(state.last_opened == 1700000000u);
  assert((state.bookmarks == std::vector<uint16_t>{3, 9}));
}
// Through the file, a restart, leaving the folder and coming back, and the
// restore of the book to reopen.
static void TestEveryPerBookFieldRoundTrips() {
  CleanPrefsFiles();
  auto Named=[](Book *book) { book->folder="f"; book->filename="all.epub"; };
  std::string written;
  for (int current=0; current<2; ++current) {
    CleanPrefsFiles();
    App app; app.ts.reset(new Text()); Prefs prefs(&app);
    Book book; Named(&book);
    book.position=11; book.pages=book.layout_pages=80; book.wrap=true;
    book.FontSize=14; book.LineSpacing=3; book.ParagraphSpacing=2;
    book.PublisherTextIndent=1; book.PublisherBlockMargins=0;
    book.PublisherHorizontalMargins=1; book.TextAlign=2;
    book.hyphenation="en-gb"; book.last_opened=1700000000u;
    book.bookmarks={3, 9};
    ExpectEverySavedField(CaptureSavedState(&book));
    app.books={&book}; if (current) app.current=&book;
    assert(prefs.Write() == 0);
    written=ReadCurrent();

    App again; again.ts.reset(new Text()); Prefs fresh(&again);
    Book found; Named(&found);
    assert(fresh.Read() == 0);
    fresh.ApplySavedBookState(&found); // listed after the read
    if (!current) again.books={&found};
    else {
      again.restore_result=&found;
      assert(fresh.ApplyPendingCurrentBookRestore() && again.current == &found);
    }
    ExpectEverySavedField(CaptureSavedState(&found));

    again.books.clear(); again.current=nullptr;
    assert(fresh.Write() == 0); // another folder is listed
    Book back; Named(&back);
    fresh.ApplySavedBookState(&back);
    ExpectEverySavedField(CaptureSavedState(&back));
    again.books={&back}; if (current) again.current=&back;
    assert(fresh.Write() == 0);
    assert(SavedBooks(ReadCurrent()) == SavedBooks(written));
  }
  CleanPrefsFiles();
  puts("PASS: every saved per-book field round-trips");
}
static std::string CurrentEntry() {
  PersistedBooks books;
  XML_Parser parser=XML_ParserCreate(nullptr);
  XML_SetUserData(parser, &books);
  XML_SetElementHandler(parser, StartRecord, EndRecord);
  const std::string xml=ReadCurrent();
  assert(XML_Parse(parser, xml.data(), (int)xml.size(), 1) == XML_STATUS_OK);
  XML_ParserFree(parser);
  std::string found;
  for (const PersistedBook &record : books.records)
    if (record.current == "1") { assert(found.empty()); found=record.filename; }
  return found;
}
// Entering or leaving a folder closes the book and deletes the listed entries;
// it must stay the one to reopen.
static void TestFolderChangeKeepsLastBook() {
  CleanPrefsFiles();
  App app; app.ts.reset(new Text()); Prefs prefs(&app); app.prefs=&prefs;
  auto Entry=[](const char *name) {
    Book *book=new Book; book->folder="f"; book->filename=name; return book;
  };
  app.books={Entry("a.epub"), Entry("selected.epub")};
  app.selected=app.books[1]; app.current=app.books[0];
  assert(prefs.Write() == 0 && CurrentEntry() == "a.epub");
  ClearBrowserBooksAndButtons(&app);
  assert(app.current == nullptr && app.books.empty());
  app.books={Entry("b.epub")}; app.selected=app.books[0];
  app.reopen=1;
  assert(prefs.Write() == 0);
  assert(CurrentEntry() == "a.epub" && "the folder change must not cancel reopening");
  // Neither the reopen setting nor a settings reset forgets which book it was.
  app.reopen=0; prefs.ResetSettings();
  assert(prefs.Write() == 0 && CurrentEntry() == "a.epub");
  // It survives a restart, also when the file is gone and cannot be restored.
  App again; again.ts.reset(new Text()); Prefs fresh(&again);
  assert(fresh.Read() == 0 && !fresh.ApplyPendingCurrentBookRestore());
  assert(again.requested_file == "a.epub");
  // Another book opened later takes its place.
  app.current=app.books[0];
  assert(prefs.Write() == 0 && CurrentEntry() == "b.epub");
  // A book closed for any other reason (a failed opening) is not reopened.
  app.current=nullptr;
  assert(prefs.Write() == 0 && CurrentEntry() == "");
  ClearBrowserBooksAndButtons(&app);
  CleanPrefsFiles();
  puts("PASS: folder changes keep the book to reopen");
}
static void TestConfiguredPaths() {
  CleanPrefsFiles();
  const std::string fonts="/sd/My Fonts & more/";
  const std::string books="/sd/Books <x>/";
  WriteXml("<dslibris><font size=\"14\" path=\"/sd/My Fonts &amp; more/\"/>"
           "<books reopen=\"1\" path=\"/sd/Books &lt;x&gt;/\"></books></dslibris>");
  for (int cycle=0; cycle<2; ++cycle) {
    App app; app.ts.reset(new Text()); Prefs prefs(&app);
    assert(prefs.Read() == 0);
    assert(app.fontdir == fonts && app.ts->fontdir == fonts && app.bookdir == books);
    assert(prefs.Write() == 0);
  }
  const std::string written=ReadCurrent();
  assert(written.find("path=\"/sd/My Fonts &amp; more/\"") != std::string::npos);
  assert(written.find("path=\"/sd/Books &lt;x&gt;/\"") != std::string::npos);
  // Defaults chosen at startup are never persisted.
  CleanPrefsFiles();
  App plain; plain.ts.reset(new Text()); Prefs prefs(&plain);
  plain.fontdir="/3ds/dslibris/fonts"; plain.bookdir="/3ds/dslibris/books";
  assert(prefs.Write() == 0);
  assert(ReadCurrent().find("path=") == std::string::npos);
  CleanPrefsFiles();
  puts("PASS: configured font and book folders survive save/read");
}

int main() {
  const char *dir=getenv("PREFS_TEST_DIR"); assert(dir);
  paths::prefs_path=std::string(dir) + "/prefs.xml";
  App owner; Prefs p(&owner);
  assert(!p.FlushPendingWrite(true));
  // Failed temp-open must stay dirty and wait five seconds before retrying.
  assert(mkdir(paths::GetPrefsTempFile().c_str(), 0700) == 0);
  p.RequestWrite(); now=1999; assert(!p.FlushPendingWrite());
  now=2000; assert(p.FlushPendingWrite());
  assert(access(paths::GetPrefsFile().c_str(), F_OK) != 0);
  now=2001; assert(!p.FlushPendingWrite());
  assert(rmdir(paths::GetPrefsTempFile().c_str()) == 0);
  now=6999; assert(!p.FlushPendingWrite());
  now=7000; assert(p.FlushPendingWrite());
  const std::string first=ReadCurrent();
  assert(first.find("showTimeRemaining=\"0\"") != std::string::npos);
  assert(first.find("time24h=\"1\"") != std::string::npos);
  assert(!p.FlushPendingWrite(true));

  // Later changes restart the coalescing delay and persist their latest value.
  p.show_time_remaining=true; now=8000; p.RequestWrite();
  now=8300; p.RequestWrite(); now=10299; assert(!p.FlushPendingWrite());
  assert(ReadCurrent() == first);
  now=10300; assert(p.FlushPendingWrite());
  const std::string second=ReadCurrent();
  assert(second.find("showTimeRemaining=\"1\"") != std::string::npos);
  assert(second.find("time24h=\"1\"") != std::string::npos);
  assert(!p.FlushPendingWrite());

  // Commit failure must preserve the old file and keep the retry scheduled.
  assert(remove(paths::GetPrefsBackupFile().c_str()) == 0);
  assert(mkdir(paths::GetPrefsBackupFile().c_str(), 0700) == 0);
  const std::string blocker=paths::GetPrefsBackupFile() + "/block";
  FILE *f=fopen(blocker.c_str(), "wb"); assert(f && fclose(f) == 0);
  p.time24h=false; now=11000; p.RequestWrite(); now=13000;
  assert(p.FlushPendingWrite() && ReadCurrent() == second);
  assert(!p.FlushPendingWrite());
  assert(remove(blocker.c_str()) == 0 && rmdir(paths::GetPrefsBackupFile().c_str()) == 0);
  now=17999; assert(!p.FlushPendingWrite());
  now=18000; assert(p.FlushPendingWrite());
  const std::string retried=ReadCurrent();
  assert(retried.find("showTimeRemaining=\"1\"") != std::string::npos);
  assert(retried.find("time24h=\"0\"") != std::string::npos);
  assert(!p.FlushPendingWrite(true));
  // A forced flush bypasses the normal coalescing wait.
  p.show_time_remaining=false; p.RequestWrite(); assert(p.FlushPendingWrite(true));
  const std::string forced=ReadCurrent();
  assert(forced.find("showTimeRemaining=\"0\"") != std::string::npos);
  assert(forced.find("time24h=\"0\"") != std::string::npos);
  assert(!p.FlushPendingWrite(true));
  // An unchanged re-write is skipped: no rotation, backup stays the older file.
  {
    struct stat before, after;
    const std::string bak_before=ReadFile(paths::GetPrefsBackupFile());
    assert(stat(paths::GetPrefsFile().c_str(), &before) == 0);
    p.RequestWrite(); assert(p.FlushPendingWrite(true));
    assert(stat(paths::GetPrefsFile().c_str(), &after) == 0);
    assert(before.st_ino == after.st_ino && ReadCurrent() == forced);
    assert(ReadFile(paths::GetPrefsBackupFile()) == bak_before);
    assert(!p.FlushPendingWrite(true));
  }
  // Browser folder changes replace the visible library. Saved progress from
  // the previous folder must remain in independently parsed writer output.
  Book nested; nested.folder="books/series"; nested.filename="novel.epub";
  nested.position=79; nested.bookmarks.push_back(12);
  nested.FontSize=18; nested.LineSpacing=5; nested.ParagraphSpacing=2;
  nested.PublisherTextIndent=1; nested.PublisherBlockMargins=0;
  nested.PublisherHorizontalMargins=1; nested.TextAlign=2; nested.hyphenation="en-gb"; nested.wrap=true; nested.last_opened=1234;
  owner.ts.reset(new Text()); owner.ts->margin.bottom=24;
  owner.reader_layout.font_size=16; owner.ts->SetPixelSize(16);
  owner.reader_layout.line_spacing=3; owner.ts->linespacing=3;
  owner.reader_layout.text_align_mode=1;
  p.browser_view_mode=BROWSER_VIEW_LIST; p.fixed_layout_rtl=true;
  p.circle_pad_page_turn=false; p.library_sort_mode=LIBRARY_SORT_RECENT;
  assert(!p.fixed_layout_wide_top_screen);
  p.last_seen_version="4.1.0";
  p.fixed_layout_wide_top_screen=true;
  owner.books={&nested}; owner.current=&nested;
  assert(p.Write() == 0);
  Book root_book; root_book.folder="books"; root_book.filename="other.epub";
  root_book.position=3; root_book.TextAlign=1; root_book.hyphenation="off"; owner.books={&root_book}; owner.current=&root_book;
  assert(p.Write() == 0);
  const std::string folders=ReadCurrent();
  PersistedBooks saved;
  XML_Parser parser=XML_ParserCreate(nullptr); assert(parser);
  XML_SetUserData(parser, &saved);
  XML_SetElementHandler(parser, StartRecord, EndRecord);
  assert(XML_Parse(parser, folders.data(), (int)folders.size(), XML_TRUE) == XML_STATUS_OK);
  XML_ParserFree(parser);
  assert(saved.records.size() == 2 && saved.active == std::string::npos);
  const PersistedBook &nested_record=FindRecord(saved, "novel.epub", "books/series");
  assert(nested_record.page == "80" && nested_record.current.empty());
  assert(nested_record.bookmarks.size() == 1 && nested_record.bookmarks[0] == "13");
  const PersistedBook &root_record=FindRecord(saved, "other.epub", "books");
  assert(root_record.page == "4" && root_record.current == "1");
  assert(root_record.bookmarks.empty());
  // Read the saved file into a fresh application/preferences session. The
  // current book is restored only after the external library lookup succeeds.
  App restarted; restarted.ts.reset(new Text());
  Book loaded_nested; loaded_nested.folder=nested.folder; loaded_nested.filename=nested.filename;
  Book loaded_root; loaded_root.folder=root_book.folder; loaded_root.filename=root_book.filename;
  restarted.restore_result=&loaded_root;
  Prefs restored(&restarted);
  assert(restored.Read() == 0 && restarted.current == nullptr);
  restored.ApplySavedBookState(&loaded_nested);
  restarted.books={&loaded_nested};
  assert(!restored.time24h && restored.browser_view_mode == BROWSER_VIEW_LIST);
  assert(restored.fixed_layout_rtl && !restored.circle_pad_page_turn);
  assert(restored.last_seen_version == "4.1.0");
  assert(restored.fixed_layout_wide_top_screen);
  assert(restored.library_sort_mode == LIBRARY_SORT_RECENT);
  assert(restarted.reader_layout.font_size == 16 && restarted.ts->GetPixelSize() == 16);
  assert(restarted.reader_layout.line_spacing == 3 && restarted.ts->linespacing == 3);
  assert(restarted.ts->margin.bottom == 24);
  assert(loaded_nested.position == 79 && loaded_nested.bookmarks == std::list<u16>{12});
  assert(loaded_nested.FontSize == 18 && loaded_nested.LineSpacing == 5);
  assert(loaded_nested.ParagraphSpacing == 2 && loaded_nested.PublisherTextIndent == 1);
  assert(loaded_nested.PublisherBlockMargins == 0 && loaded_nested.PublisherHorizontalMargins == 1);
  assert(loaded_nested.wrap && loaded_nested.last_opened == 1234);
  assert(restarted.reader_layout.text_align_mode == 1 && loaded_nested.TextAlign == 2);
  assert(loaded_nested.hyphenation == "en-gb");
  assert(restored.ApplyPendingCurrentBookRestore());
  assert(restarted.current == &loaded_root && restarted.selected == &loaded_root);
  assert(restarted.requested_folder == "books" && restarted.requested_file == "other.epub");
  assert(loaded_root.position == 3 && loaded_root.FontSize == -1);
  assert(loaded_root.TextAlign == 1 && loaded_root.hyphenation == "off");
  assert(!restored.ApplyPendingCurrentBookRestore());
  Book later_nested; later_nested.folder=nested.folder; later_nested.filename=nested.filename;
  restored.ApplySavedBookState(&later_nested);
  assert(later_nested.position == 79 && later_nested.bookmarks == std::list<u16>{12});
  assert(later_nested.FontSize == 18 && later_nested.last_opened == 1234);
  assert(later_nested.hyphenation == "en-gb");
  Book wrong_folder; wrong_folder.folder="books/another"; wrong_folder.filename=nested.filename;
  restored.ApplySavedBookState(&wrong_folder);
  assert(wrong_folder.position == 0 && wrong_folder.bookmarks.empty() && wrong_folder.FontSize == -1);
  TestReadContracts();
  TestSavedBookStateBytes();
  TestEbookImagesOption();
  TestColorModeRead();
  TestControlSchemeOption();
  TestScreenIdleOptions();
  TestParagraphPreferenceContracts();
  TestCorruptMainRecovery();
  TestConfiguredPaths();
  TestEntriesWithoutFolder();
  TestEntriesWithoutFolderAfterUpdate();
  TestLastOpenedSurvivesReentry();
  TestEveryPerBookFieldRoundTrips();
  TestFolderChangeKeepsLastBook();
  puts("PASS: real preference save/read/restart, retry, migration and folder restoration");
}

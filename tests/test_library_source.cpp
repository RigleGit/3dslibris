#include "shared/app_flow_utils.h"
#include "shared/path_utils.h"
#include "shared/path_constants.h"
#include "shared/utf8_utils.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// Filesystem/traversal and saved selection are production code. Native 3DS
// services are unavailable here; these fixtures exercise the POSIX backend.
typedef int Result;
typedef unsigned Handle;
typedef unsigned short u16;
typedef unsigned u32;
struct FS_Archive {};
struct FS_DirectoryEntry {u16 name[256];u32 attributes;};
enum {ARCHIVE_SDMC,PATH_EMPTY,PATH_ASCII,FS_ATTRIBUTE_DIRECTORY=1};
static bool R_FAILED(Result rc) {return rc!=0;}
static int fsMakePath(int,const char *) {return 0;}
static int FSUSER_OpenArchive(FS_Archive*,int,int) {assert(false);return -1;}
static int FSUSER_OpenDirectory(Handle*,FS_Archive,int) {assert(false);return -1;}
static int FSUSER_CloseArchive(FS_Archive) {assert(false);return -1;}
static int FSDIR_Read(Handle,u32*,int,FS_DirectoryEntry*) {assert(false);return -1;}
static int FSDIR_Close(Handle) {assert(false);return -1;}
static std::string SdmcToArchiveRelPath(const std::string &p) {return p;}
static bool Utf16NameToUtf8(const u16 *,std::string *) {assert(false);return false;}
namespace cover_cache {static void ClearPathCache() {}}
struct Text {void MarkAllScreensDirty() {}};
struct Book {
  std::string folder,name;bool directory;
  const char *GetFolderName() {return folder.c_str();}
  const char *GetFileName() {return name.c_str();}
  bool IsBrowserFolder() {return directory;}
  std::string GetBrowserFolderPath() {return folder+"/"+name;}
};
enum BrowserViewMode {BROWSER_VIEW_GALLERY,BROWSER_VIEW_LIST};
namespace browser_view_utils {static int PageSize(BrowserViewMode mode) {return mode==BROWSER_VIEW_LIST?2:3;}
static int PageStartForIndex(int index,int size) {return index<0 || size<=0 ? 0 : index/size*size;}}
struct Prefs {BrowserViewMode browser_view_mode=BROWSER_VIEW_GALLERY;};
static unsigned long osGetTime() {return 0;}
struct App {
  std::string bookdir;
  std::unique_ptr<Text> ts{new Text};unsigned char colorMode=0;
  std::unique_ptr<Prefs> prefs{new Prefs};
  std::vector<Book*> books;Book *selected=nullptr;int page_start=0,dirty=0;
  ~App() {Clear();}
  void Clear() {for(Book *book:books) delete book;books.clear();selected=nullptr;}
  void SetSelectedBook(Book *book) {selected=book;}
  Book *GetSelectedBook() {return selected;}
  void SetBrowserPageStart(int start) {page_start=start;}
  int GetBookIndex(Book *book) const {
    for(size_t i=0;i<books.size();++i) if(books[i]==book) return (int)i;
    return -1;
  }
  void ResetBrowserMarquee() {}
  void MarkBrowserDirty() {++dirty;}
  void SelectBookAndShowPage(Book *book);
  void SetBrowserLastInteractionMs(unsigned long) {}
  void SetBrowserDirty(bool) {++dirty;}
};
struct LibraryGradientContext {Text *ts;const unsigned char *color_mode;};
static void AppendBookFromFilename(App *app,LibraryGradientContext*,const std::string &dir,const char *name,std::set<std::string>*) {
  if(app_flow_utils::ShouldIndexBookFilename(name)) app->books.push_back(new Book{dir,name,false});
}
static void AppendFolderEntry(App *app,const std::string &dir,const std::string &name,LibraryGradientContext*,std::set<std::string>*) {
  if(!name.empty() && name[0]!='.') app->books.push_back(new Book{dir,name,true});
}
struct LibraryController {
  App &app_;LibraryGradientContext gradient_ctx_;unsigned folder_loads=0;
  explicit LibraryController(App &app):app_(app) {}
  int FindBooks();
  Book *RestoreSavedBookSelection(const char *,const char *);
  bool inside_folder_=false;std::string current_folder_path_;unsigned nav_layouts=0,cover_loads=0;
  void LoadFolderPath(const std::string &path,const std::string &);
  void RebuildRoot() {inside_folder_=false;current_folder_path_.clear();app_.Clear();FindBooks();}
  void LeaveFolder();
  void LayoutBrowserNavButtons() {++nav_layouts;}
  void LoadVisibleBrowserCoverCaches() {++cover_loads;}
};
#include "show_page.inc"
#include "library_source.inc"
void LibraryController::LoadFolderPath(const std::string &path,const std::string &) {
  if(path.empty() || !PathIsDirectory(path)) return; // The real loader also ignores non-directories.
  ++folder_loads;app_.Clear();inside_folder_=true;current_folder_path_=path;
  DIR *dir=opendir(path.c_str());assert(dir);
  std::vector<std::string> names;
  while(dirent *entry=readdir(dir)) names.push_back(entry->d_name);
  closedir(dir);std::sort(names.begin(),names.end());
  for(const std::string &name:names) {
    if(name[0]=='.') continue;
    if(PathIsDirectory(path+"/"+name)) AppendFolderEntry(&app_,path,name,nullptr,nullptr);
    else AppendBookFromFilename(&app_,nullptr,path,name.c_str(),nullptr);
  }
}
static void Write(const std::string &path) {std::ofstream file(path);assert(file);file<<"book";}
// The library page shown must be the one that holds the selection.
static bool ShowsSelection(const App &app) {
  for(size_t i=0;i<app.books.size();++i)
    if(app.books[i]==app.selected) return app.page_start==(int)i/3*3;
  return false;
}
static bool Contains(const App &app,const char *name) {
  for(Book *book:app.books) if(book->name==name) return true;
  return false;
}
int main() {
  const std::string root=std::getenv("LIBRARY_SOURCE_TEST_DIR");assert(!chdir(root.c_str()));
  mkdir("romfs:",0700);mkdir("romfs:/3ds",0700);mkdir("romfs:/3ds/3dslibris",0700);
  const std::string romfs=paths::kRomfsBookDir,sd=root+"/sd-books";
  mkdir(romfs.c_str(),0700);Write(romfs+"/README.md");Write(romfs+"/QuickStart.txt");
  const std::string bundled_folder=romfs+"/Samples";mkdir(bundled_folder.c_str(),0700);Write(bundled_folder+"/sample.epub");
  App app;app.bookdir=sd;LibraryController owner(app);
  assert(owner.FindBooks()==0 && Contains(app,"QuickStart.txt")); // Missing SD folder falls back.
  app.Clear();mkdir(sd.c_str(),0700);
  assert(owner.FindBooks()==0 && app.books.empty() && "an existing empty SD library must not resurrect bundled books");
  Write(sd+"/novel.epub");Write(sd+"/README.md");Write(sd+"/QuickStart.txt");
  app.Clear();assert(owner.FindBooks()==0 && app.books.size()==3);
  for(Book *book:app.books) assert(book->folder==sd);
  unlink((sd+"/README.md").c_str());unlink((sd+"/QuickStart.txt").c_str());
  app.Clear();assert(owner.FindBooks()==0 && app.books.size()==1 && Contains(app,"novel.epub"));
  assert(!owner.RestoreSavedBookSelection(romfs.c_str(),"QuickStart.txt") && owner.folder_loads==0);
  assert(!owner.RestoreSavedBookSelection(bundled_folder.c_str(),"sample.epub") && owner.folder_loads==0);
  assert(!owner.RestoreSavedBookSelection(nullptr,"sample.epub") && owner.folder_loads==0);
  const std::string child=sd+"/García";mkdir(child.c_str(),0700);Write(child+"/child.epub");
  Book *restored=owner.RestoreSavedBookSelection(child.c_str(),"child.epub");
  assert(restored && restored==app.selected && owner.folder_loads==1);
  app.Clear();owner.FindBooks();
  restored=owner.RestoreSavedBookSelection(nullptr,"child.epub");
  assert(restored && restored==app.selected && owner.folder_loads==2);
  assert(!owner.RestoreSavedBookSelection(child.c_str(),"missing.epub"));
  // A legacy folder path must still work when the configured root gains a slash.
  app.Clear();app.bookdir=sd+"/";owner.FindBooks();
  restored=owner.RestoreSavedBookSelection(child.c_str(),"child.epub");
  assert(restored && restored==app.selected);
  // Explicit ROMFS libraries and their folder restore remain supported.
  app.Clear();app.bookdir=romfs;assert(owner.FindBooks()==0 && Contains(app,"QuickStart.txt"));
  restored=owner.RestoreSavedBookSelection(nullptr,"sample.epub");
  assert(restored && restored==app.selected);
  // If the configured path is not a directory, internal onboarding remains available.
  app.Clear();app.bookdir=root+"/not-a-folder";Write(app.bookdir);assert(owner.FindBooks()==0 && Contains(app,"QuickStart.txt"));
  // Nested navigation: three levels down, one level up at a time.
  app.Clear();app.bookdir=sd;owner.inside_folder_=false;
  const std::string saga=sd+"/Saga",parte=saga+"/Parte",tomo=parte+"/Tomo";
  mkdir(saga.c_str(),0700);mkdir(parte.c_str(),0700);mkdir(tomo.c_str(),0700);Write(tomo+"/libro.epub");
  Write(saga+"/a.epub");Write(saga+"/b.epub");Write(parte+"/c.epub");
  owner.FindBooks();
  owner.LoadFolderPath(saga,"Saga");owner.LoadFolderPath(parte,"Parte");owner.LoadFolderPath(tomo,"Tomo");
  assert(owner.inside_folder_ && owner.current_folder_path_==tomo);
  owner.LeaveFolder();
  assert(owner.inside_folder_ && owner.current_folder_path_==parte);
  assert(app.selected && app.selected->directory && app.selected->name=="Tomo" && owner.cover_loads==1);
  assert(ShowsSelection(app));
  owner.LeaveFolder();
  assert(owner.inside_folder_ && owner.current_folder_path_==saga);
  assert(app.selected && app.selected->name=="Parte" && ShowsSelection(app));
  // Folders sort after files in the fixture listing, so a later page must follow the selection.
  assert(app.page_start==(app.selected==app.books.back() ? (int)((app.books.size()-1)/3*3) : app.page_start));
  owner.LeaveFolder();
  assert(!owner.inside_folder_ && app.selected && app.selected->name=="Saga" && app.selected->directory);
  assert(ShowsSelection(app));
  owner.LeaveFolder(); // Already at the root: nothing changes.
  assert(!owner.inside_folder_);
  // A trailing slash on the library root still recognizes the parent.
  app.Clear();app.bookdir=sd+"/";owner.FindBooks();
  owner.LoadFolderPath(sd+"//Saga","Saga");owner.LoadFolderPath(sd+"//Saga/Parte","Parte");
  owner.LeaveFolder();assert(owner.inside_folder_ && owner.current_folder_path_==sd+"//Saga");
  owner.LeaveFolder();assert(!owner.inside_folder_ && app.selected && app.selected->name=="Saga");
  // A deleted parent falls back to the root.
  app.bookdir=sd;const std::string gone=sd+"/Gone",sub=gone+"/Sub";
  mkdir(gone.c_str(),0700);mkdir(sub.c_str(),0700);Write(sub+"/x.epub");
  owner.LoadFolderPath(sub,"Sub");assert(owner.inside_folder_);
  unlink((sub+"/x.epub").c_str());rmdir(sub.c_str());rmdir(gone.c_str());
  owner.LeaveFolder();assert(!owner.inside_folder_ && owner.current_folder_path_.empty());
  // A folder outside the library also goes straight to the root.
  const std::string outside=root+"/outside";mkdir(outside.c_str(),0700);
  owner.LoadFolderPath(outside,"outside");assert(owner.inside_folder_);
  owner.LeaveFolder();assert(!owner.inside_folder_);
  // A folder the listing does not type as one (here a link) is still a folder,
  // whatever its name, at the root and inside a folder.
  const std::string linked=root+"/linked-books";mkdir(linked.c_str(),0700);
  assert(!symlink(outside.c_str(),(linked+"/Linked").c_str()));
  app.Clear();app.bookdir=linked;assert(owner.FindBooks()==0 && app.books.size()==1 && app.books[0]->directory);
  app.Clear();assert(AppendBooksFromPosixDirectory(&app,nullptr,linked,nullptr)==0);
  assert(app.books.size()==1 && app.books[0]->directory && "folder listing drops an untyped folder");
  puts("PASS: actual root scan respects SD deletions/empty directories; ROMFS fallback and saved-folder restoration");
}

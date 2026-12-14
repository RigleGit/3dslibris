#undef lstat
#undef readdir
#undef opendir
#undef closedir
#include <dirent.h>
#include "library/library_walk.h"
#include <algorithm>
#include <cassert>
#include <vector>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
extern "C" int WalkTestLstat(const char *path,struct stat *st) {
  if(strstr(path,"/book300.epub")) unlink(path); // A file disappears after directory enumeration.
  return lstat(path,st);
}
// Counting seams: library_walk.cpp is built with readdir/opendir/closedir
// redirected here (see test_library_walk.sh).
static size_t g_readdir=0,g_opendir=0,g_open_now=0;
extern "C" struct dirent *WalkTestReaddir(DIR *dir) {++g_readdir;return readdir(dir);}
extern "C" DIR *WalkTestOpendir(const char *path) {
  DIR *dir=opendir(path);if(dir) {++g_opendir;++g_open_now;}return dir;
}
extern "C" int WalkTestClosedir(DIR *dir) {--g_open_now;return closedir(dir);}
struct Source {std::vector<library_walk::Entry> roots;};
static bool Root(void *p,size_t i,library_walk::Entry *out) {
  auto &s=*static_cast<Source *>(p);if(i>=s.roots.size()) return false;*out=s.roots[i];return true;
}
static void Touch(const std::string &path) {std::ofstream(path)<<"x";}
static std::vector<std::string> Drain(library_walk::Cursor &cursor,size_t limit=100000) {
  std::vector<std::string> items;library_walk::Entry entry;
  while(limit--) {
    const auto step=cursor.Next(&entry);if(step==library_walk::Step::End) break;
    if(step==library_walk::Step::Item) items.push_back(std::string(entry.directory?"D:":"F:")+entry.name);
  }
  return items;
}
static bool Has(const std::vector<std::string> &items,const std::string &name) {
  for(const auto &item:items) if(item==name) return true;
  return false;
}
static void NestedTests(const std::string &root) {
  // Three levels, a folder that only holds folders, a branch without books.
  const std::string a=root+"/Saga",b=a+"/Parte",c=b+"/Tomo",empty=root+"/Saga/Notes/Deeper";
  mkdir(a.c_str(),0700);mkdir(b.c_str(),0700);mkdir(c.c_str(),0700);
  mkdir((a+"/Notes").c_str(),0700);mkdir(empty.c_str(),0700);
  Touch(c+"/libro.epub");Touch(empty+"/readme.txt.png");Touch(a+"/.hidden.epub");
  Source source{{{a,"Saga",true}}};library_walk::Cursor cursor;
  assert(cursor.Start(Root,&source,true));
  auto items=Drain(cursor);
  assert(Has(items,"D:Saga") && Has(items,"D:Parte") && Has(items,"D:Tomo") && Has(items,"F:libro.epub"));
  assert(!Has(items,"D:Notes") && !Has(items,"D:Deeper"));
  assert(items.size()==4 && cursor.Errors()==0);
  // Roots only when child files are not requested.
  assert(cursor.Start(Root,&source,false));
  items=Drain(cursor);assert(items.size()==1 && items[0]=="D:Saga");
  // Close midway discards pending folders; a new Start begins from scratch.
  assert(cursor.Start(Root,&source,true));
  library_walk::Entry entry;
  while(cursor.Next(&entry)!=library_walk::Step::Item) {}
  cursor.Close();assert(cursor.Next(&entry)==library_walk::Step::End);
  assert(cursor.Start(Root,&source,true));items=Drain(cursor);assert(items.size()==4);
  // ContainsBook sees through folders that hold only folders and ignores dot names.
  assert(library_walk::ContainsBook(a));assert(library_walk::ContainsBook(b));
  assert(!library_walk::ContainsBook(a+"/Notes"));
  assert(!library_walk::ContainsBook(root+"/missing"));
  // Depth limit: sixteen levels count, a seventeenth does not.
  std::string chain=root+"/Chain",bottom;std::vector<std::string> made;
  for(size_t i=0;i<18;++i) {mkdir(chain.c_str(),0700);made.push_back(chain);if(i==15) bottom=chain;chain+="/d";}
  Touch(bottom+"/limit.epub");
  assert(library_walk::ContainsBook(made[0]));
  unlink((bottom+"/limit.epub").c_str());
  Touch(made[16]+"/toodeep.epub");
  assert(!library_walk::ContainsBook(made[0]));
  Source deep{{{made[0],"Chain",true}}};assert(cursor.Start(Root,&deep,true));
  items=Drain(cursor);assert(items.size()==1);
  unlink((made[16]+"/toodeep.epub").c_str());
  for(size_t i=made.size();i-->0;) rmdir(made[i].c_str());
  unlink((c+"/libro.epub").c_str());unlink((empty+"/readme.txt.png").c_str());unlink((a+"/.hidden.epub").c_str());
  rmdir(c.c_str());rmdir(b.c_str());rmdir(empty.c_str());rmdir((a+"/Notes").c_str());rmdir(a.c_str());
}
static void VettingTests(const std::string &root) {
  library_walk::Entry entry;library_walk::Cursor cursor;
  // A root file plus a sibling folder of 500 images: vetting the folder must
  // be cut into small steps so the search budget can interleave.
  const std::string top=root+"/Notas",photos=top+"/Fotos";
  mkdir(top.c_str(),0700);mkdir(photos.c_str(),0700);
  Touch(top+"/notas.txt");
  for(int i=0;i<500;++i) Touch(photos+"/p"+std::to_string(i)+".jpg");
  Source source{{{top,"Notas",true}}};
  assert(cursor.Start(Root,&source,true));
  size_t worst=0,steps=0;std::vector<std::string> items;
  while(true) {
    const size_t before=g_readdir;
    const auto step=cursor.Next(&entry);
    worst=std::max(worst,g_readdir-before);++steps;
    if(step==library_walk::Step::End) break;
    if(step==library_walk::Step::Item) items.push_back(std::string(entry.directory?"D:":"F:")+entry.name);
  }
  printf("vetting: worst readdir per Next=%zu over %zu steps\n",worst,steps);
  assert(worst<=16);
  assert(items.size()==2 && items[0]=="D:Notas" && items[1]=="F:notas.txt"); // Fotos holds no book.
  assert(g_open_now==0);
  // Cancel while the folder is still being vetted: nothing stays open.
  assert(cursor.Start(Root,&source,true));
  const size_t base=g_readdir;
  while(g_readdir-base<40) cursor.Next(&entry);
  assert(g_open_now==1);
  cursor.Close();assert(g_open_now==0);
  unlink((top+"/notas.txt").c_str());
  for(int i=0;i<500;++i) unlink((photos+"/p"+std::to_string(i)+".jpg").c_str());
  rmdir(photos.c_str());rmdir(top.c_str());
  // A deep chain: vetting must stay linear in the number of directories.
  std::string chain=root+"/Cadena";std::vector<std::string> made;
  for(int i=0;i<15;++i) {mkdir(chain.c_str(),0700);made.push_back(chain);chain+="/n";}
  Touch(made.back()+"/fondo.txt");
  Source deep{{{made[0],"Cadena",true}}};
  g_opendir=0;assert(cursor.Start(Root,&deep,true));
  items=Drain(cursor);
  printf("chain: %zu directories, %zu opendir calls\n",made.size(),g_opendir);
  assert(Has(items,"F:fondo.txt") && items.size()==16);
  assert(g_opendir<=3*made.size());
  assert(g_open_now==0);
  unlink((made.back()+"/fondo.txt").c_str());
  for(size_t i=made.size();i-->0;) rmdir(made[i].c_str());
  // An unreadable folder is an error, not a silent "no book".
  const std::string locked=root+"/Cerrada";mkdir(locked.c_str(),0700);
  const std::string outer=root+"/Fuera";mkdir(outer.c_str(),0700);
  mkdir((outer+"/Cerrada").c_str(),0000);
  DIR *probe=opendir((outer+"/Cerrada").c_str());
  if(!probe) {
    Source open{{{outer,"Fuera",true}}};assert(cursor.Start(Root,&open,true));
    items=Drain(cursor);assert(items.size()==1 && cursor.Errors()==1);
  } else closedir(probe); // Running as a user that ignores permissions.
  chmod((outer+"/Cerrada").c_str(),0700);rmdir((outer+"/Cerrada").c_str());
  rmdir(outer.c_str());rmdir(locked.c_str());
}
int main() {
  char tmp[]="/tmp/library-walk-XXXXXX";const std::string root=mkdtemp(tmp),folder=root+"/García",deep=folder+"/deep";
  mkdir(folder.c_str(),0700);mkdir(deep.c_str(),0700);
  std::ofstream(deep+"/hidden.epub")<<"x";std::ofstream(folder+"/note.png")<<"x";
  for(int i=0;i<600;++i) std::ofstream(folder+"/book"+std::to_string(i)+".epub")<<"x";
  Source source{{{folder,"García",true}}};library_walk::Cursor cursor;
  assert(cursor.Start(Root,&source,true));size_t books=0,folders=0;
  library_walk::Entry entry;
  while(true) {
    const auto step=cursor.Next(&entry);if(step==library_walk::Step::End) break;
    if(step==library_walk::Step::Item) {if(entry.directory) ++folders;else ++books;}
  }
  // The nested folder and its book are now visited; one file vanished mid-scan.
  assert(books==600 && folders==2 && cursor.Errors()==1);
  assert(cursor.Start(Root,&source,false));assert(cursor.Next(&entry)==library_walk::Step::Item);
  assert(cursor.Next(&entry)==library_walk::Step::End);
  source.roots={{root+"/gone","gone",true}};assert(cursor.Start(Root,&source,true));
  assert(cursor.Next(&entry)==library_walk::Step::Item && cursor.Errors()==1);
  cursor.Close();assert(cursor.Next(&entry)==library_walk::Step::End);
  for(int i=0;i<600;++i) unlink((folder+"/book"+std::to_string(i)+".epub").c_str());
  unlink((deep+"/hidden.epub").c_str());unlink((folder+"/note.png").c_str());
  rmdir(deep.c_str());rmdir(folder.c_str());
  NestedTests(root);
  VettingTests(root);
  rmdir(root.c_str());
  puts("PASS: shared cursor scans600 books, nested folders, UTF8, no result cap and closes safely");
}

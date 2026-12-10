#undef lstat
#include "library/library_walk.h"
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
struct Source {std::vector<library_walk::Entry> roots;};
static bool Root(void *p,size_t i,library_walk::Entry *out) {
  auto &s=*static_cast<Source *>(p);if(i>=s.roots.size()) return false;*out=s.roots[i];return true;
}
static void Touch(const std::string &path) {std::ofstream(path)<<"x";}
static void ContainsTests(const std::string &root) {
  // Folders that only hold folders count when a book lives below them; dot names do not.
  const std::string a=root+"/Saga",b=a+"/Parte",c=b+"/Tomo",empty=a+"/Notes";
  mkdir(a.c_str(),0700);mkdir(b.c_str(),0700);mkdir(c.c_str(),0700);mkdir(empty.c_str(),0700);
  Touch(c+"/libro.epub");Touch(empty+"/readme.png");Touch(a+"/.hidden.epub");
  assert(library_walk::ContainsBook(a) && library_walk::ContainsBook(b) && library_walk::ContainsBook(c));
  assert(!library_walk::ContainsBook(empty) && !library_walk::ContainsBook(root+"/missing"));
  // Depth limit: sixteen levels count, a seventeenth does not.
  std::string chain=root+"/Chain";std::vector<std::string> made;
  for(size_t i=0;i<18;++i) {mkdir(chain.c_str(),0700);made.push_back(chain);chain+="/d";}
  Touch(made[15]+"/limit.epub");assert(library_walk::ContainsBook(made[0]));
  unlink((made[15]+"/limit.epub").c_str());
  Touch(made[16]+"/toodeep.epub");assert(!library_walk::ContainsBook(made[0]));
  unlink((made[16]+"/toodeep.epub").c_str());
  for(size_t i=made.size();i-->0;) rmdir(made[i].c_str());
  unlink((c+"/libro.epub").c_str());unlink((empty+"/readme.png").c_str());unlink((a+"/.hidden.epub").c_str());
  rmdir(c.c_str());rmdir(empty.c_str());rmdir(b.c_str());rmdir(a.c_str());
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
    if(step==library_walk::Step::Item) {if(entry.directory) ++folders;else ++books;assert(entry.path.find("deep")==std::string::npos);}
  }
  assert(books==599 && folders==1 && cursor.Errors()==1);
  assert(cursor.Start(Root,&source,false));assert(cursor.Next(&entry)==library_walk::Step::Item);
  assert(cursor.Next(&entry)==library_walk::Step::End);
  source.roots={{root+"/gone","gone",true}};assert(cursor.Start(Root,&source,true));
  assert(cursor.Next(&entry)==library_walk::Step::Item && cursor.Errors()==1);
  cursor.Close();assert(cursor.Next(&entry)==library_walk::Step::End);
  for(int i=0;i<600;++i) unlink((folder+"/book"+std::to_string(i)+".epub").c_str());
  unlink((deep+"/hidden.epub").c_str());unlink((folder+"/note.png").c_str());
  rmdir(deep.c_str());rmdir(folder.c_str());
  ContainsTests(root);rmdir(root.c_str());
  puts("PASS: shared cursor scans600 books, one level, UTF8, no result cap and closes safely");
}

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
  rmdir(root.c_str());
  puts("PASS: shared cursor scans600 books, nested folders, UTF8, no result cap and closes safely");
}

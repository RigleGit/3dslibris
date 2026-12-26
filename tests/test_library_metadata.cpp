#include "formats/common/library_metadata.h"
#include "shared/path_constants.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
using namespace library_metadata;
static bool Cancel(void *) {return true;}
int main() {
  const std::string base=".";
  for(const char *name:{"sample.epub","sample.fb2","sample.fbz","sample.fb2.zip","sample.mobi","sample.cbz","sample.xps","sample.oxps","sample.docx","sample.docm","sample.dotx","sample.dotm"}) {
    const std::string path=base+"/"+name;
    Value probe;assert(Prepare(path,&probe,nullptr,nullptr,true)==Status::NeedsPreparation && !probe.extracted);
    Value a;assert(Prepare(path,&a)==Status::Ready && a.extracted && a.cache_saved);
    assert(a.entry.title=="El océano" && a.entry.author=="José Pérez");
    Value b;assert(Prepare(path,&b,nullptr,nullptr,true)==Status::Ready && !b.extracted);
    assert(b.entry.title==a.entry.title && b.entry.author==a.entry.author);
  }
  {
    // Same choice as the package parser used to open the book.
    Value v;
    assert(Prepare(base+"/two-languages.epub",&v)==Status::Ready && v.entry.language=="en-GB");
  }
  {
    Value v;
    assert(Prepare(base+"/kf8.azw3",&v)==Status::Ready && v.extracted);
    assert(v.entry.title=="KF8 Fixture Book" && v.entry.author=="Rigle Test");
  }
  {
    // MOBI keeps the language in EXTH 524; a damaged one is only left out.
    Value v;
    assert(Prepare(base+"/sample.mobi",&v)==Status::Ready);
    if(v.entry.language!="es") {fprintf(stderr,"MOBI language: '%s'\n",v.entry.language.c_str());return 1;}
    for(const char *name:{"no-language.mobi","bad-language.mobi"}) {
      assert(Prepare(base+"/"+name,&v)==Status::Ready && v.entry.language.empty());
      assert(v.entry.title=="El océano");
    }
    // Caches written before the language was read are completed on demand, not
    // when only the cache may be used.
    const std::string path=base+"/sample.mobi";
    struct stat info;assert(stat(path.c_str(),&info)==0);
    const auto old=book_meta_cache::BuildPath(path,info.st_size,info.st_mtime);
    book_meta_cache::MetaEntry entry;entry.title="El océano";
    assert(book_meta_cache::Save(old,entry,true));
    assert(Prepare(path,&v,nullptr,nullptr,true)==Status::Ready && v.entry.language.empty());
    assert(Prepare(path,&v)==Status::Ready && v.entry.language=="es");
    assert(Prepare(path,&v)==Status::Ready && !v.extracted && v.entry.language=="es");
  }
  {
    Value v;
    assert(Prepare(base+"/no-exth.mobi",&v)==Status::Ready && v.entry.title=="Title");
  }
  const std::string empty=base+"/empty.epub";
  struct stat st;assert(stat(empty.c_str(),&st)==0);
  book_meta_cache::MetaEntry legacy;legacy.title="empty.epub";
  const auto cache=book_meta_cache::BuildPath(empty,st.st_size,st.st_mtime);
  assert(book_meta_cache::Save(cache,legacy));
  Value v;assert(Prepare(empty,&v,nullptr,nullptr,true)==Status::NeedsPreparation && !v.extracted);
  assert(Prepare(empty,&v)==Status::Ready && v.extracted);
  assert(v.entry.title.empty() && v.entry.author.empty());
  bool prepared=false;assert(book_meta_cache::Load(cache,&legacy,&prepared) && prepared);
  assert(Prepare(empty,&v)==Status::Ready && !v.extracted);
  assert(Prepare(base+"/sample.txt",&v)==Status::Unsupported);
  // A DOCX without core properties is a title-card book, not a failure.
  assert(Prepare(base+"/nometa.docx",&v)==Status::Ready && v.entry.title.empty() && v.entry.author.empty());  assert(Prepare(base+"/sample.fb2",&v,Cancel,nullptr)==Status::Cancelled);
  for(const char *name:{"large-title.epub","large-xml.epub","bad.cbz","bad.mobi","bad.fb2","entity.fb2"})
    assert(Prepare(base+"/"+name,&v)==Status::Error);
  // Changed identity must force a new extraction without clearing caches.
  const auto path=base+"/sample.fb2";FILE *f=fopen(path.c_str(),"ab");assert(f);fputc(' ',f);fclose(f);
  assert(Prepare(path,&v)==Status::Ready && v.extracted);
  // A failed save still supplies genuine fields to this search.
  const auto missing=base+"/uncached.fb2";
  assert(stat(missing.c_str(),&st)==0);
  const auto blocked=book_meta_cache::BuildPath(missing,st.st_size,st.st_mtime);
  assert(mkdir(blocked.c_str(),0777)==0);
  assert(Prepare(missing,&v)==Status::Ready && v.extracted && !v.cache_saved);
  assert(v.entry.title=="El océano");
  const char *review=getenv("METADATA_REVIEW_CASE");
  if(!review || std::string(review)=="cover") {
    for(const char *name:{"fallback-cover.epub","nonimage-cover.epub"}) {
      assert(Prepare(base+"/"+name,&v)==Status::Ready);
      assert(v.entry.cover_image_path=="OEBPS/images/my cover.jpg");
    }
  }
  if(!review || std::string(review)=="ancillary") {
    assert(Prepare(base+"/long-description.epub",&v)==Status::Ready);
    assert(v.entry.title=="El océano" && v.entry.author=="José Pérez");
    assert(v.entry.description.size()<=4096 && v.entry.description.substr(v.entry.description.size()-3)=="...");
    assert(Prepare(base+"/long-description.epub",&v)==Status::Ready && !v.extracted);
  }
  puts("PASS: real metadata-only EPUB/FB2/MOBI/CBZ, cache migration, limits, cancel and write failure");
}

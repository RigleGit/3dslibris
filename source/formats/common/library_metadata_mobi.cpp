#include "formats/common/library_metadata.h"
#include "formats/common/library_metadata_fields.h"
#include "formats/mobi/mobi_cover_utils.h"
#include "shared/utf8_utils.h"
#include <cstring>
#include <stdint.h>

namespace library_metadata {
namespace {
using namespace fields;
bool MobiField(const unsigned char *p,size_t length,uint32_t encoding,std::string *out) {
  if(length>kFieldLimit) return false;
  std::string text((const char*)p,length);
  if(encoding==1252) text=utf8_utils::DecodeCp1252ToUtf8(text);
  else if(encoding!=65001 || !utf8_utils::IsValidUtf8(text)) return false;
  if(text.size()>kFieldLimit || text.find('\0')!=std::string::npos) return false;
  Trim(&text);*out=text;return true;
}
}
bool ReadMobiRecord0(const unsigned char *record,size_t record_size,
                     book_meta_cache::MetaEntry *entry) {
  if(record_size<16+0x4c) return false;
  const unsigned char *mobi=record+16;
  const uint32_t length=Be32(mobi+4),encoding=Be32(mobi+12);
  if(memcmp(mobi,"MOBI",4) || length<0x4c || length>record_size-16) return false;
  const size_t title_offset=Be32(mobi+0x44),title_length=Be32(mobi+0x48);
  if(title_length && (title_offset>record_size || title_length>record_size-title_offset ||
     !MobiField(record+title_offset,title_length,encoding,&entry->title))) return false;
  const size_t offset=16+length,remain=record_size-offset;
  uint32_t exth_flags=0;
  mobi_cover_utils::ReadHeaderField(record,record_size,0x80,&exth_flags);
  const bool flagged=exth_flags&0x40;
  if(flagged || (remain>=12 && !memcmp(record+offset,"EXTH",4))) {
    const auto exth=record+offset;
    if(remain<12 || memcmp(exth,"EXTH",4)) return false;
    const size_t size=Be32(exth+4),records=Be32(exth+8);
    if(size<12 || size>remain || records>(size-12)/8) return false;
    size_t at=12;
    for(size_t i=0;i<records;++i) {
      if(at>size-8) return false;
      const uint32_t type=Be32(exth+at),n=Be32(exth+at+4);
      if(n<8 || n>size-at) return false;
      if(type==100 || type==503) {
        std::string value;if(!MobiField(exth+at+8,n-8,encoding,&value)) return false;
        if(type==100) {if(!Join(&entry->author,value)) return false;}
        else entry->title=value;
      } else if(type==524) {
        // Only chooses the hyphenation: a damaged one is no reason to fail.
        std::string value;
        if(MobiField(exth+at+8,n-8,encoding,&value)) entry->language=value;
      }
      at+=n;
    }
  }
  return true;
}
}

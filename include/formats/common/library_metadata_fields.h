// Rules for bibliographic fields, shared by the library's readers.
#pragma once
#include <stdint.h>
#include <string>

namespace library_metadata {
namespace fields {
const size_t kFieldLimit=4096;
inline uint32_t Be32(const unsigned char *p) {return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];}
inline void Trim(std::string *text) {
  const auto first=text->find_first_not_of(" \r\n\t");
  const auto last=text->find_last_not_of(" \r\n\t");
  *text=first==std::string::npos ? "" : text->substr(first,last-first+1);
}
inline bool Append(std::string *out,const char *data,size_t size) {
  if(size>kFieldLimit-out->size()) return false;
  out->append(data,size);return true;
}
inline bool Join(std::string *out,const std::string &value) {
  if(value.empty()) return true;
  return (out->empty() || Append(out,"; ",2)) && Append(out,value.data(),value.size());
}
}
}

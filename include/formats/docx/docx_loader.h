/*
    3dslibris - docx_loader.h

    DOCX (WordprocessingML) reflowable text loader, modelled on odt_loader.
*/

#pragma once

#include <string>

#include "book/book.h"
#include "formats/common/reflow_preparation.h"

namespace docx_loader {

u8 ParseDocxFile(Book *book, const char *path);

// The same parse as ParseDocxFile, one 16 KiB chunk of one zip part per
// Step(), so the opening screen can draw, take B and keep its frame budget.
class Preparation {
public:
  Preparation();
  ~Preparation();
  bool Begin(Book *book, const std::string &path);
  ReflowPreparation::Result Step();
  void Cancel();
  ReflowPreparation::Result GetResult() const;
  // BOOK_ERR_* (or an expat code) behind a Failed or NoMemory result.
  u8 ErrorCode() const;
  const char *Label() const;
  unsigned Progress() const;
  unsigned Total() const;

private:
  struct State;
  State *state_;
  Preparation(const Preparation &);
  Preparation &operator=(const Preparation &);
};

} // namespace docx_loader

// Stand-ins for the MuPDF context that text_bidi_utils creates. The bidi code
// itself is the real one (tests/mupdf_bidi_host.sh).

#include <cstddef>

#include "mupdf/fitz/context.h"

extern "C" {

fz_context *fz_new_context(fz_alloc_context *, fz_alloc_context *,
                           size_t) {
  static int dummy;
  return (fz_context *)&dummy;
}

void fz_register_document_handlers(fz_context *) {}

}

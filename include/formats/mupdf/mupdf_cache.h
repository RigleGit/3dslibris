#pragma once

#include "formats/mupdf/mupdf_common.h"
#include "formats/mupdf/mupdf_render.h"
#include "formats/common/pdf_view_utils.h"

void ResetMuPdfRenderFailureState(Book::MuPdfState *mupdf_state);
bool HasMuPdfInteractiveRenderFailed(const Book::MuPdfState *mupdf_state,
                                     int page_index);
void ReleaseMuPdfMemoryForSuspendImpl(Book::MuPdfState *mupdf_state);
bool EnsureMuPdfDisplayListForPage(Book::MuPdfState *mupdf_state,
                                   int page_index,
                                   fz_display_list **out_list);
// True (and records page_too_complex_for_device) when a PDF page is over the
// device complexity limit and must not be rendered.
bool IsMuPdfPageRenderBlocked(Book::MuPdfState *mupdf_state, int page_index);
bool EnsureCurrentMuPdfPreviewCache(Book::MuPdfState *mupdf_state,
                                    int page_index, Text *gpu_text = NULL);
bool EnsureCurrentMuPdfInteractiveTile(Book::MuPdfState *mupdf_state,
                                       int page_index, Text *gpu_text = NULL);

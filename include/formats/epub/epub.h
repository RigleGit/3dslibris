/*
    3dslibris - epub.h
    Adapted from dslibris for Nintendo 3DS.

    Original attribution (dslibris): Ray Haleblian, GPLv2+.
    Modified for Nintendo 3DS by Rigle.

    Summary:
    - EPUB parse structures for package/manifest/spine/navigation state.
    - TOC entry model used by chapter menu and deferred TOC resolver jobs.
*/

#pragma once

#include "book/epub_css_class_map.h"
#include "book/book.h"
#include "book/spread_carry.h"
#include <map>
#include <string>

typedef enum { PARSE_CONTAINER, PARSE_ROOTFILE, PARSE_CONTENT } epub_parse_t;

// <manifest> elements
typedef struct {
  std::string id;
  std::string href;
  std::string media_type;
  std::string properties;
} epub_item;

// <spine> elements
typedef struct {
  std::string idref;
} epub_itemref;

typedef struct {
  epub_parse_t type;
  std::vector<std::string *> ctx;
  std::string docpath;
  std::string archive_path;
  std::string rootfile;
  std::vector<epub_item *> manifest;
  std::vector<epub_itemref *> spine;
  Book *book;
  bool metadataonly;
  std::string title;
  std::string creator;
  std::string series;
  std::string language;
  std::string publisher;
  std::string published;
  std::string subjects;
  std::string description;
  std::string subject_current;
  std::string coverid; //! id of the cover image item
  std::string tocid;   //! id of the NCX item (EPUB2)
  std::string navid;   //! id of the nav document (EPUB3)
  std::string parsed_doc_title; //! per-XHTML parsed title/heading candidate
  std::map<std::string, std::vector<std::string>> css_sources_by_doc;
  std::map<std::string, epub_css_class_map::CssClassMap> css_class_map_by_path;
  bool metadata_parse_complete;
  SpreadCarry spread_carry; //! page held between spine documents
} epub_data_t;

int epub(Book *book, std::string filepath, bool metadataonly);
int epub_extract_cover(Book *book, const std::string &epubpath);
int epub_resolve_toc(Book *book, std::string filepath);

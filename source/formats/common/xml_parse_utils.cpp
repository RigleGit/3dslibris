#include "formats/common/epub_parse_perf.h"
#include "formats/common/xml_parse_utils.h"

#include <algorithm>
#include <cstring>
#include <stdio.h>
#include <vector>

namespace xml_parse_utils {
namespace {

static XmlParseResult BuildParseError(XML_Parser parser, size_t bytes_consumed) {
  XmlParseResult result;
  result.ok = false;
  result.error_code = parser ? XML_GetErrorCode(parser) : XML_ERROR_NO_MEMORY;
  result.error_line = parser ? (int)XML_GetCurrentLineNumber(parser) : 0;
  result.error_column = parser ? (int)XML_GetCurrentColumnNumber(parser) : 0;
  result.bytes_consumed = bytes_consumed;
  return result;
}

static XmlParseResult BuildCustomError(XML_Parser parser, enum XML_Error code,
                                       size_t bytes_consumed) {
  XmlParseResult result;
  result.ok = false;
  result.error_code = code;
  result.error_line = parser ? (int)XML_GetCurrentLineNumber(parser) : 0;
  result.error_column = parser ? (int)XML_GetCurrentColumnNumber(parser) : 0;
  result.bytes_consumed = bytes_consumed;
  return result;
}

static XML_Parser CreateParser(const XmlParserOptions &options) {
  XML_Parser parser = XML_ParserCreate(NULL);
  if (!parser)
    return NULL;
  SeedHashSalt(parser);

  XML_SetUserData(parser, options.user_data);
  XML_SetElementHandler(parser, options.start_element, options.end_element);
  XML_SetCharacterDataHandler(parser, options.character_data);
  if (options.default_handler)
    XML_SetDefaultHandler(parser, options.default_handler);
  if (options.processing_instruction) {
    XML_SetProcessingInstructionHandler(parser,
                                        options.processing_instruction);
  }
  if (options.unknown_encoding) {
    XML_SetUnknownEncodingHandler(parser, options.unknown_encoding,
                                  options.unknown_encoding_data);
  }
  return parser;
}

static bool ShouldAbortParse(const XmlParserOptions &options) {
  return options.abort_parse &&
         options.abort_parse(options.abort_user_data ? options.abort_user_data
                                                    : options.user_data);
}

} // namespace

static long ReadFileChunk(void *ctx, void *buf, size_t n) {
  FILE *fp = static_cast<FILE *>(ctx);
  const size_t got = fread(buf, 1, n, fp);
  return got == 0 && ferror(fp) ? -1 : (long)got;
}

XmlParseResult ParseXmlFileStream(FILE *fp, const XmlParserOptions &options,
                                  size_t chunk_size,
                                  XmlShouldStopFn should_stop) {
  if (!fp) {
    XmlParseResult result;
    result.ok = false;
    result.error_code = XML_ERROR_INVALID_ARGUMENT;
    return result;
  }
  return ParseXmlReadStream(ReadFileChunk, fp, options, chunk_size,
                            should_stop);
}

XmlParseResult ParseXmlReadStream(XmlReadFn read, void *read_ctx,
                                  const XmlParserOptions &options,
                                  size_t chunk_size,
                                  XmlShouldStopFn should_stop) {
  if (!read || chunk_size == 0) {
    XmlParseResult result;
    result.ok = false;
    result.error_code = XML_ERROR_INVALID_ARGUMENT;
    return result;
  }

  XML_Parser parser = CreateParser(options);
  if (!parser)
    return BuildParseError(NULL, 0);

  XmlParseResult result;
  while (true) {
    if (ShouldAbortParse(options)) {
      result = BuildCustomError(parser, XML_ERROR_ABORTED,
                                result.bytes_consumed);
      break;
    }
    void *buffer = XML_GetBuffer(parser, (int)chunk_size);
    if (!buffer) {
      result = BuildParseError(parser, result.bytes_consumed);
      break;
    }

    const long got = read(read_ctx, buffer, chunk_size);
    if (got < 0) {
      result =
          BuildCustomError(parser, XML_ERROR_EXTERNAL_ENTITY_HANDLING,
                           result.bytes_consumed);
      break;
    }
    const size_t bytes_read = (size_t)got;
    enum XML_Status status =
        XML_ParseBuffer(parser, (int)bytes_read, bytes_read == 0);
    result.bytes_consumed += bytes_read;
    if (status == XML_STATUS_ERROR) {
      result = BuildParseError(parser, result.bytes_consumed);
      break;
    }
    if (should_stop && should_stop(options.user_data))
      break;
    if (ShouldAbortParse(options)) {
      result = BuildCustomError(parser, XML_ERROR_ABORTED,
                                result.bytes_consumed);
      break;
    }
    if (bytes_read == 0)
      break;
  }

  XML_ParserFree(parser);
  return result;
}

XmlParseResult ParseXmlBuffer(const char *xml, size_t size,
                              const XmlParserOptions &options) {
  if (!xml && size != 0) {
    XmlParseResult result;
    result.ok = false;
    result.error_code = XML_ERROR_INVALID_ARGUMENT;
    return result;
  }

  XML_Parser parser = CreateParser(options);
  if (!parser)
    return BuildParseError(NULL, 0);

  XmlParseResult result;
  enum XML_Status status = XML_Parse(parser, xml ? xml : "", (int)size, 1);
  result.bytes_consumed = size;
  if (status == XML_STATUS_ERROR)
    result = BuildParseError(parser, size);

  XML_ParserFree(parser);
  return result;
}

XmlParseResult ParseXmlString(const std::string &xml,
                              const XmlParserOptions &options) {
  return ParseXmlBuffer(xml.c_str(), xml.size(), options);
}

XmlParseResult ParseXmlZipEntry(unzFile uf, const XmlParserOptions &options,
                                size_t chunk_size) {
  return ParseXmlZipEntryTransformed(uf, options, chunk_size, NULL, NULL);
}

XmlParseResult ParseXmlZipEntryTransformed(unzFile uf,
                                           const XmlParserOptions &options,
                                           size_t chunk_size,
                                           XmlTransformChunkFn transform_chunk,
                                           void *transform_ctx,
                                           const std::string *prefix) {
  if (!uf || chunk_size == 0) {
    XmlParseResult result;
    result.ok = false;
    result.error_code = XML_ERROR_INVALID_ARGUMENT;
    return result;
  }

  XML_Parser parser = CreateParser(options);
  if (!parser)
    return BuildParseError(NULL, 0);

  std::vector<char> buffer(chunk_size);
  std::string transformed;
  size_t prefix_offset = 0;
  XmlParseResult result;
  while (true) {
    if (ShouldAbortParse(options)) {
      result = BuildCustomError(parser, XML_ERROR_ABORTED,
                                result.bytes_consumed);
      break;
    }
    int len = 0;
    if (prefix && prefix_offset < prefix->size()) {
      len = (int)std::min(buffer.size(), prefix->size() - prefix_offset);
      memcpy(buffer.data(), prefix->data() + prefix_offset, (size_t)len);
      prefix_offset += (size_t)len;
    } else {
#ifdef DSLIBRIS_DEBUG
      epub_parse_perf::ScopedTime perf_zip_read_ms(&epub_parse_perf::Snapshot::zip_read_ms);
#endif
      len = unzReadCurrentFile(uf, buffer.data(), (unsigned)buffer.size());
    }
    if (len < 0) {
      result = BuildCustomError(parser, XML_ERROR_EXTERNAL_ENTITY_HANDLING,
                                result.bytes_consumed);
      break;
    }

    const bool final = (len == 0);
    const char *parse_bytes = buffer.data();
    int parse_len = len;
    if (transform_chunk) {
#ifdef DSLIBRIS_DEBUG
      epub_parse_perf::ScopedTime perf_transform_ms(&epub_parse_perf::Snapshot::transform_ms);
#endif
      transformed.clear();
      transform_chunk(buffer.data(), (size_t)len, final, transform_ctx, &transformed);
      parse_bytes = transformed.c_str();
      parse_len = (int)transformed.size();
    }

    enum XML_Status status;
    {
#ifdef DSLIBRIS_DEBUG
      epub_parse_perf::ScopedTime perf_xml_ms(&epub_parse_perf::Snapshot::xml_ms);
#endif
      status = XML_Parse(parser, parse_bytes, parse_len, final);
    }
    result.bytes_consumed += (size_t)len;
    if (status == XML_STATUS_ERROR) {
      result = BuildParseError(parser, result.bytes_consumed);
      break;
    }
    if (ShouldAbortParse(options)) {
      result = BuildCustomError(parser, XML_ERROR_ABORTED,
                                result.bytes_consumed);
      break;
    }
    if (len == 0)
      break;
  }

  XML_ParserFree(parser);
  return result;
}

std::string FormatXmlParseError(const XmlParseResult &result) {
  char buf[192];
  snprintf(buf, sizeof(buf), "%d:%d: %s", result.error_line,
           result.error_column, XML_ErrorString(result.error_code));
  return std::string(buf);
}

} // namespace xml_parse_utils

// KF8/AZW3 front end: header fields, SKEL/FRAG/FDST layout, skeleton rebuild
// and kindle: link rewriting. The oracle for the real books is calibre's own
// reader (tests/fixtures/kf8/kf8_golden.py); the synthetic cases compare the
// rebuild with a plain sequential insert on random layouts.
#include "formats/mobi/mobi_kf8.h"

#include "formats/mobi/mobi_record_decode.h"
#include "formats/mobi/mobi_record_reader.h"
#include "test_assert.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string ReadFile(const std::string &path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void WriteFile(const std::string &path, const std::string &data) {
  std::ofstream out(path.c_str(), std::ios::binary);
  out.write(data.data(), (std::streamsize)data.size());
}

unsigned BE32(const std::string &d, size_t at) {
  return ((unsigned char)d[at] << 24) | ((unsigned char)d[at + 1] << 16) |
         ((unsigned char)d[at + 2] << 8) | (unsigned char)d[at + 3];
}

// Decoded text records of a real book, in order.
class FileSource : public mobi_kf8::RecordSource {
public:
  FileSource(const mobi_record_reader::RecordReader *reader,
             mobi_record_decode::TextRecordDecoder *decoder, unsigned count)
      : reader_(reader), decoder_(decoder), count_(count), next_(1) {}
  Status Next(std::string *out) {
    if (next_ > count_)
      return End;
    std::string raw;
    if (reader_->Read(next_++, &raw) != mobi_record_reader::RecordReader::Ok)
      return Failed;
    return decoder_->Decode((const uint8_t *)raw.data(), raw.size(), out)
               ? Data
               : Failed;
  }

private:
  const mobi_record_reader::RecordReader *reader_;
  mobi_record_decode::TextRecordDecoder *decoder_;
  unsigned count_, next_;
};

// Pieces of a byte stream handed out `step` bytes at a time.
class SliceSource : public mobi_kf8::RecordSource {
public:
  SliceSource(const std::string &stream, size_t step)
      : stream_(stream), step_(step), at_(0) {}
  Status Next(std::string *out) {
    if (at_ >= stream_.size())
      return End;
    out->assign(stream_, at_, step_);
    at_ += out->size();
    return Data;
  }

private:
  std::string stream_;
  size_t step_, at_;
};

struct Golden {
  unsigned first_image = 0;
  unsigned skel_index = 0, frag_index = 0, fdst_index = 0, fdst_count = 0, ncx_index = 0;
  std::vector<unsigned> embeds; // kindle:embed numbers in the body, in order
  std::vector<mobi_kf8::Skeleton> skel;
  std::vector<mobi_kf8::Chunk> chunk;
  struct Ncx {
    unsigned fid, off;
    std::string title;
  };
  std::vector<Ncx> ncx;
};

Golden ReadGolden(const std::string &path) {
  Golden g;
  std::ifstream in(path.c_str());
  test::ExpectTrue("golden file opens", in.good());
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream ls(line);
    std::string kind;
    ls >> kind;
    if (kind == "first_image") {
      ls >> g.first_image;
    } else if (kind == "header") {
      ls >> g.skel_index >> g.frag_index >> g.fdst_index >> g.fdst_count >> g.ncx_index;
    } else if (kind == "embed") {
      unsigned n;
      ls >> n;
      g.embeds.push_back(n);
    } else if (kind == "skel") {
      mobi_kf8::Skeleton s;
      ls >> s.start >> s.length >> s.chunk_count;
      g.skel.push_back(s);
    } else if (kind == "chunk") {
      mobi_kf8::Chunk c;
      ls >> c.insert_pos >> c.length;
      g.chunk.push_back(c);
    } else if (kind == "ncx") {
      Golden::Ncx n;
      ls >> n.fid >> n.off;
      std::getline(ls, n.title);
      n.title.erase(0, 1);
      g.ncx.push_back(n);
    }
  }
  return g;
}

struct Book {
  int fd;
  std::string bytes;
  mobi_record_reader::RecordReader reader;
  mobi_record_decode::MobiRecord0Header header;
  mobi_record_decode::TextRecordDecoder decoder;
  Book() : fd(-1) {}
  ~Book() {
    if (fd >= 0)
      close(fd);
  }
  bool Open(const std::string &path) {
    bytes = ReadFile(path);
    fd = open(path.c_str(), O_RDONLY);
    if (fd < 0 || !reader.Open(fd, bytes.size()))
      return false;
    std::string rec0;
    if (reader.Read(0, &rec0) != mobi_record_reader::RecordReader::Ok ||
        !mobi_record_decode::ParseRecord0Header((const uint8_t *)rec0.data(),
                                                rec0.size(), &header))
      return false;
    return decoder.Begin(std::string(), std::vector<uint32_t>(), header);
  }
};

// Layout of the whole book through the translator, parts appended to *flow.
bool Rebuild(Book &b, const mobi_kf8::Layout &layout, std::string *flow,
             size_t *parts) {
  FileSource source(&b.reader, &b.decoder, b.header.text_rec_count);
  mobi_kf8::Translator t;
  t.Begin(&layout, &source);
  flow->clear();
  std::string part;
  for (;;) {
    const mobi_kf8::Translator::Status st = t.Next(&part);
    if (st == mobi_kf8::Translator::Done)
      break;
    if (st != mobi_kf8::Translator::Part)
      return false;
    flow->append(part);
  }
  *parts = t.PartsDone();
  return true;
}

// Every difference between calibre's flow 0 and ours is a link we rewrote
// (same length, padded with spaces), and every such link is rewritten.
void CompareToCalibre(const std::string &label, const std::string &calibre,
                      const std::string &ours, const mobi_kf8::Layout &layout) {
  // calibre keeps each part's <head>; the translator blanks it (same length).
  std::string golden;
  for (size_t i = 0; i < layout.skeletons.size(); ++i) {
    std::string part = calibre.substr(layout.skeletons[i].start, layout.skeletons[i].total);
    mobi_kf8::BlankHead(&part);
    golden += part;
  }
  test::ExpectEqU64((label + ": flow 0 length").c_str(), ours.size(), golden.size());
  size_t i = 0, rewrites = 0;
  while (i < golden.size()) {
    if (golden[i] == ours[i]) {
      ++i;
      continue;
    }
    // Back up to the attribute start in calibre's text.
    size_t start = i;
    while (start > 0 && golden[start - 1] != ' ' && golden[start - 1] != '<')
      --start;
    const char *kinds[] = {"src=\"kindle:embed:", "href=\"kindle:pos:fid:"};
    bool known = false;
    size_t end = start;
    for (const char *k : kinds)
      if (golden.compare(start, strlen(k), k) == 0) {
        known = true;
        end = golden.find('"', start + strlen(k)) + 1;
      }
    test::ExpectTrue((label + ": difference is a kindle: attribute").c_str(), known);
    const std::string was = golden.substr(start, end - start);
    const std::string now = ours.substr(start, end - start);
    if (was.compare(0, 3, "src") == 0)
      test::ExpectTrue((label + ": embed rewritten to recindex").c_str(),
                       now.compare(0, 10, "recindex=\"") == 0);
    else
      test::ExpectTrue((label + ": pos rewritten to filepos").c_str(),
                       now.compare(0, 8, "filepos=") == 0);
    test::ExpectTrue((label + ": padding is spaces").c_str(),
                     now.find_first_not_of(' ', now.find_last_not_of(' ') + 1) ==
                         std::string::npos);
    ++rewrites;
    i = end;
  }
  test::ExpectTrue((label + ": links were rewritten").c_str(), rewrites >= 4);
  test::ExpectTrue((label + ": no kindle:embed or kindle:pos left").c_str(),
                   ours.find("kindle:embed") == std::string::npos &&
                       ours.find("kindle:pos") == std::string::npos);
}

void CheckRealBook(const std::string &dir, const char *name, unsigned compression) {
  const std::string path = dir + "/" + name;
  Book b;
  test::ExpectTrue((std::string(name) + " opens").c_str(), b.Open(path));
  const mobi_record_decode::MobiRecord0Header &h = b.header;
  const Golden g = ReadGolden(dir + "/kf8-book.golden.txt");

  // Header offsets as calibre's BookHeader reads them for this book.
  test::ExpectEqU("file version", h.file_version, 8);
  test::ExpectEqU("compression", h.compression, compression);
  test::ExpectEqU("skeleton index record", h.skel_index, g.skel_index);
  test::ExpectEqU("fragment index record", h.frag_index, g.frag_index);
  test::ExpectEqU("NCX index record", h.indx_index, g.ncx_index);
  test::ExpectEqU("FDST record", h.fdst_index, g.fdst_index);
  test::ExpectEqU("FDST flow count", h.fdst_count, g.fdst_count);
  test::ExpectEqU("first image record", h.resource_start, g.first_image);

  mobi_kf8::Layout layout;
  test::ExpectEq("layout loads",
                 mobi_kf8::LoadLayout(b.reader, h.skel_index, h.frag_index,
                                      h.fdst_index, h.fdst_count, &layout),
                 mobi_kf8::LoadOk);
  test::ExpectEqU("skeleton count", (unsigned)layout.skeletons.size(), (unsigned)g.skel.size());
  for (size_t i = 0; i < g.skel.size() && i < layout.skeletons.size(); ++i) {
    test::ExpectEqU("skeleton start", layout.skeletons[i].start, g.skel[i].start);
    test::ExpectEqU("skeleton length", layout.skeletons[i].length, g.skel[i].length);
    test::ExpectEqU("skeleton fragments", layout.skeletons[i].chunk_count, g.skel[i].chunk_count);
  }
  test::ExpectEqU("fragment count", (unsigned)layout.chunks.size(), (unsigned)g.chunk.size());
  for (size_t i = 0; i < g.chunk.size() && i < layout.chunks.size(); ++i) {
    test::ExpectEqU("fragment insert position", layout.chunks[i].insert_pos, g.chunk[i].insert_pos);
    test::ExpectEqU("fragment length", layout.chunks[i].length, g.chunk[i].length);
  }

  std::string flow;
  size_t parts = 0;
  test::ExpectTrue("rebuild succeeds", Rebuild(b, layout, &flow, &parts));
  test::ExpectEqU("every skeleton rebuilt", (unsigned)parts, (unsigned)g.skel.size());
  test::ExpectEqU64("stream length is flow 0", flow.size(), layout.flow0_size);
  const std::string golden = ReadFile(dir + "/kf8-book.flow0.html");
  CompareToCalibre(name, golden, flow, layout);
  test::ExpectTrue("head title is blanked", flow.find("<title>") == std::string::npos);
  test::ExpectTrue("body text survives", flow.find("CHAPTER2START") != std::string::npos);

  // NCX targets: the (fragment, offset) pairs calibre read land on an element.
  test::ExpectEqU("NCX entries", (unsigned)g.ncx.size(), 3);
  for (size_t i = 0; i < g.ncx.size(); ++i) {
    uint32_t pos = 0;
    test::ExpectTrue("NCX target resolves", layout.ResolvePos(g.ncx[i].fid, g.ncx[i].off, &pos));
    test::ExpectEqU("NCX target = insert position + offset", pos,
                    g.chunk[g.ncx[i].fid].insert_pos + g.ncx[i].off);
    test::ExpectTrue("NCX target is the start of an element", flow[pos] == '<');
    test::ExpectTrue("NCX target is not a closing tag", flow[pos + 1] != '/');
  }
  uint32_t pos = 0;
  test::ExpectFalse("fragment id out of range", layout.ResolvePos(99, 0, &pos));
  test::ExpectFalse("offset past the stream", layout.ResolvePos(0, 0x7fffffffu, &pos));

  // The in-book link points at the second chapter's fragment.
  const size_t link = flow.find("filepos=");
  test::ExpectTrue("body has a rewritten link", link != std::string::npos);
  test::ExpectEqU("link filepos", (unsigned)atoi(flow.c_str() + link + 8),
                  layout.chunks[2].insert_pos);
  // The image link names a resource record counted from the first image.
  const size_t img = flow.find("recindex=\"");
  test::ExpectTrue("body has an image", img != std::string::npos);
  test::ExpectTrue("fixture has an embedded image", !g.embeds.empty());
  test::ExpectEq("image recindex is calibre's embed number", atoi(flow.c_str() + img + 10),
                 (int)g.embeds[0]);
  std::string rec;
  test::ExpectTrue("image record exists",
                   b.reader.Read(g.first_image + g.embeds[0] - 1, &rec) ==
                       mobi_record_reader::RecordReader::Ok);
  test::ExpectTrue("image record is a JPEG",
                   rec.size() > 4 && (unsigned char)rec[0] == 0xFF && (unsigned char)rec[1] == 0xD8);
}

void CheckCorruptLayouts(const std::string &dir) {
  const std::string good = ReadFile(dir + "/kf8-book.azw3");
  const unsigned rec0 = BE32(good, 78);
  auto record_at = [&](unsigned index) { return (size_t)BE32(good, 78 + 8 * index); };
  const unsigned skel = BE32(good, rec0 + 252), frag = BE32(good, rec0 + 248),
                 fdst = BE32(good, rec0 + 192);
  const std::string tmp = dir + "/corrupt-layout.azw3";
  auto load = [&](const std::string &bytes) {
    WriteFile(tmp, bytes);
    Book b;
    if (!b.Open(tmp))
      return (int)mobi_kf8::LoadCorrupt;
    mobi_kf8::Layout layout;
    return (int)mobi_kf8::LoadLayout(b.reader, skel, frag, fdst, 4, &layout);
  };
  test::ExpectEq("pristine copy loads", load(good), mobi_kf8::LoadOk);
  {
    std::string m = good;
    m[record_at(skel)] = 'X';
    test::ExpectEq("bad SKEL INDX", load(m), mobi_kf8::LoadCorrupt);
  }
  {
    std::string m = good;
    m[record_at(frag + 1)] = 'X';
    test::ExpectEq("bad FRAG INDX", load(m), mobi_kf8::LoadCorrupt);
  }
  {
    std::string m = good;
    m[record_at(fdst)] = 'X';
    test::ExpectEq("bad FDST", load(m), mobi_kf8::LoadCorrupt);
  }
  {
    // The book cut inside the index records: the reader or the layout refuses.
    const std::string cut = good.substr(0, record_at(frag + 1) + 20);
    test::ExpectEq("truncated file", load(cut), mobi_kf8::LoadCorrupt);
  }
  remove(tmp.c_str());
}

// Reference: calibre's sequential insert, on the raw stream skeleton+chunks.
std::string NaivePart(const std::string &skeleton,
                      const std::vector<std::string> &frags,
                      const std::vector<unsigned> &at) {
  std::string part = skeleton;
  for (size_t i = 0; i < frags.size(); ++i)
    part.insert(at[i], frags[i]);
  return part;
}

void CheckSyntheticRebuild() {
  unsigned seed = 12345;
  auto rnd = [&](unsigned n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 8) % n;
  };
  for (int round = 0; round < 60; ++round) {
    mobi_kf8::Layout layout;
    std::string raw, expected;
    const unsigned skeletons = 1 + rnd(4);
    for (unsigned s = 0; s < skeletons; ++s) {
      std::string skeleton = "<html><head><title>T</title></head><body>";
      for (unsigned i = 0, n = 1 + rnd(40); i < n; ++i)
        skeleton += "<p>s" + std::to_string(s) + "x" + std::to_string(i) + "</p>";
      skeleton += "</body></html>";
      const unsigned count = rnd(5);
      std::vector<std::string> frags;
      std::vector<unsigned> at; // insert position in the string being built
      std::string current = skeleton;
      mobi_kf8::Skeleton sk;
      sk.start = (uint32_t)raw.size();
      sk.length = (uint32_t)skeleton.size();
      sk.first_chunk = (uint32_t)layout.chunks.size();
      sk.chunk_count = count;
      sk.total = sk.length;
      for (unsigned c = 0; c < count; ++c) {
        std::string frag = "<div>f" + std::to_string(c) + std::string(rnd(30), 'z') + "</div>";
        // Half of the layouts insert in order (the usual shape), the rest
        // anywhere, including inside an earlier fragment.
        unsigned pos = (round % 2 == 0 && c)
                           ? at.back() + frags.back().size()
                           : rnd((unsigned)current.size() + 1);
        frags.push_back(frag);
        at.push_back(pos);
        current.insert(pos, frag);
        mobi_kf8::Chunk ch;
        ch.insert_pos = sk.start + pos;
        ch.length = (uint32_t)frag.size();
        layout.chunks.push_back(ch);
        sk.total += ch.length;
      }
      layout.skeletons.push_back(sk);
      raw += skeleton;
      for (size_t c = 0; c < frags.size(); ++c)
        raw += frags[c];
      expected += NaivePart(skeleton, frags, at);
      test::ExpectEqU("naive part length", (unsigned)NaivePart(skeleton, frags, at).size(), sk.total);
    }
    layout.flow0_size = (uint32_t)raw.size();
    // Blank the heads in the expectation like the translator does.
    std::string want;
    size_t from = 0;
    for (unsigned s = 0; s < skeletons; ++s) {
      std::string part = expected.substr(from, layout.skeletons[s].total);
      mobi_kf8::BlankHead(&part);
      want += part;
      from += layout.skeletons[s].total;
    }
    for (size_t step : {1u, 7u, 100u, 100000u}) {
      SliceSource source(raw, step);
      mobi_kf8::Translator t;
      t.Begin(&layout, &source);
      std::string got, part;
      mobi_kf8::Translator::Status st;
      while ((st = t.Next(&part)) == mobi_kf8::Translator::Part)
        got += part;
      test::ExpectEq("synthetic rebuild finishes", st, mobi_kf8::Translator::Done);
      test::ExpectTrue("synthetic rebuild equals sequential insert", got == want);
    }
    // The text ending early is a failure, not a short book.
    SliceSource shortened(raw.substr(0, raw.size() - 1), 16);
    mobi_kf8::Translator t;
    t.Begin(&layout, &shortened);
    mobi_kf8::Translator::Status st;
    std::string part;
    while ((st = t.Next(&part)) == mobi_kf8::Translator::Part) {
    }
    test::ExpectEq("short text fails", st, mobi_kf8::Translator::Failed);
  }
}

void CheckRewriteLinks() {
  mobi_kf8::Layout layout;
  layout.flow0_size = 1000;
  for (unsigned pos : {10u, 100u, 500u}) {
    mobi_kf8::Chunk c;
    c.insert_pos = pos;
    c.length = 5;
    layout.chunks.push_back(c);
  }
  std::string part =
      "<img src=\"kindle:embed:0010?mime=image/jpeg\"/>"           // base 32: 32
      "<img src='kindle:embed:000A'/>"                             // 10
      "<a href=\"kindle:pos:fid:0002:off:000000000A\">x</a>"       // 500 + 10
      "<a href=\"kindle:pos:fid:0001:off:0000000000\">y</a>"       // 100
      "<a href=\"kindle:pos:fid:00ZZ:off:0000000000\">bad</a>"
      "<a href=\"kindle:pos:fid:0009:off:0000000000\">range</a>"
      "<p>kindle:embed:0001 stays as text</p>"
      "<img src=\"kindle:embed:0000\"/>"                           // 0: invalid
      "<img alt=\"v\" src=\"kindle:flow:0002?mime=image/svg+xml\"/>";
  const std::string before = part;
  const size_t n = mobi_kf8::RewriteLinks(layout, &part);
  test::ExpectEqU("links rewritten", (unsigned)n, 5);
  test::ExpectEqU64("length unchanged", part.size(), before.size());
  test::ExpectTrue("base 32 embed", part.find("<img recindex=\"00032\"") == 0);
  test::ExpectTrue("single-quoted embed", part.find("<img recindex=\"00010\"") != std::string::npos);
  test::ExpectTrue("pos with offset", part.find("filepos=0000000510") != std::string::npos);
  test::ExpectTrue("pos at fragment start", part.find("filepos=0000000100") != std::string::npos);
  test::ExpectTrue("invalid links untouched",
                   part.find("kindle:pos:fid:00ZZ") != std::string::npos &&
                       part.find("kindle:pos:fid:0009") != std::string::npos &&
                       part.find("kindle:embed:0000") != std::string::npos);
  test::ExpectTrue("flow attribute blanked, others kept",
                   part.find("kindle:flow") == std::string::npos &&
                       part.find("<img alt=\"v\"  ") != std::string::npos);
  test::ExpectTrue("text mention untouched",
                   part.find("<p>kindle:embed:0001 stays as text</p>") != std::string::npos);
  test::ExpectEqU("second pass finds nothing new", (unsigned)mobi_kf8::RewriteLinks(layout, &part), 0);

  std::string head = "<html><head>\n<title>Name</title><link href=\"kindle:flow:0001\"/></head><body>b</body></html>";
  const size_t len = head.size();
  test::ExpectTrue("head blanked", mobi_kf8::BlankHead(&head));
  test::ExpectEqU64("blank keeps length", head.size(), len);
  test::ExpectTrue("head text gone", head.find("Name") == std::string::npos &&
                                         head.find("kindle:flow") == std::string::npos);
  test::ExpectTrue("body kept", head.find("<body>b</body>") != std::string::npos);
  std::string nohead = "<html><body>x</body></html>";
  test::ExpectFalse("no head, no change", mobi_kf8::BlankHead(&nohead));
  std::string header = "<html><header>x</header></html>";
  test::ExpectFalse("<header> is not <head>", mobi_kf8::BlankHead(&header));
}

void CheckSniff(const std::string &dir) {
  test::ExpectTrue("azw3 sniffs as KF8", mobi_kf8::IsKf8File((dir + "/kf8-book.azw3").c_str()));
  test::ExpectTrue("uncompressed azw3 sniffs as KF8",
                   mobi_kf8::IsKf8File((dir + "/kf8-book-uncompressed.azw3").c_str()));
  test::ExpectFalse("MOBI7 is not KF8", mobi_kf8::IsKf8File((dir + "/kf8-book-old.mobi").c_str()));
  test::ExpectFalse("combo is not KF8", mobi_kf8::IsKf8File((dir + "/kf8-book-both.mobi").c_str()));
  test::ExpectFalse("missing file", mobi_kf8::IsKf8File((dir + "/nope.azw3").c_str()));
  test::ExpectFalse("null path", mobi_kf8::IsKf8File(NULL));
  const std::string tmp = dir + "/short.azw3";
  WriteFile(tmp, std::string(50, 'x'));
  test::ExpectFalse("short file", mobi_kf8::IsKf8File(tmp.c_str()));
  remove(tmp.c_str());
}

} // namespace

int main() {
  const char *dir = getenv("TEST_KF8_DIR");
  test::ExpectTrue("KF8 fixture folder supplied", dir != NULL);
  CheckSniff(dir);
  CheckRealBook(dir, "kf8-book.azw3", 2);
  CheckRealBook(dir, "kf8-book-uncompressed.azw3", 1);
  CheckCorruptLayouts(dir);
  CheckSyntheticRebuild();
  CheckRewriteLinks();
  printf("PASS: KF8 header, layout, rebuild, links and corrupt layouts\n");
  return 0;
}

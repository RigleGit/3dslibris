#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
namespace library_walk {
struct Entry {std::string path,name;bool directory;};
typedef bool (*RootSource)(void *,size_t,Entry *);
typedef uint64_t (*Clock)();
enum class Step {Item,Skip,End};
// Folder levels visited below the library root; deeper folders are ignored.
const size_t kMaxFolderDepth=16;
// True when path (at the given level) holds a supported book directly or in any
// subfolder down to kMaxFolderDepth. Iterative, one open directory at a time.
bool ContainsBook(const std::string &path,size_t depth=1);
// Borrow visible roots; walk their files and nested folders that hold books.
// Owns one open directory cursor plus the nested folders still pending.
class Cursor {
public:
  Cursor();~Cursor();
  bool Start(RootSource,void *,bool child_files);
  Step Next(Entry *);
  void Close();
  size_t Errors() const;
private:
  struct State;std::unique_ptr<State> state_;
};
}

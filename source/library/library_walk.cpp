#include "library/library_walk.h"
#include "shared/app_flow_utils.h"
#include "shared/utf8_utils.h"
#include <dirent.h>
#include <cerrno>
#include <deque>
#include <new>
#include <sys/stat.h>
#include <vector>
#ifdef __3DS__
#include <3ds.h>
#endif
namespace library_walk {
namespace {
struct Directory {
  DIR *posix=nullptr;
  std::string path;
#ifdef __3DS__
  FS_Archive archive{};
  Handle handle=0;
  bool archive_open=false;
  FS_DirectoryEntry batch[16];
  u32 index=0,count=0;
#endif
  // Probing mode: trust d_type and skip dot names so no lstat is spent on them.
  bool probe=false;
  ~Directory() { Close(); }
  void Close() {
    if(posix) {closedir(posix);posix=nullptr;}
#ifdef __3DS__
    if(handle) {FSDIR_Close(handle);handle=0;}
    if(archive_open) {FSUSER_CloseArchive(archive);archive_open=false;}
    index=count=0;
#endif
    path.clear();
  }
  bool Open(const std::string &name) {
    Close(); path=name;
#ifdef __3DS__
    if(name.compare(0,6,"sdmc:/")==0 &&
       R_SUCCEEDED(FSUSER_OpenArchive(&archive,ARCHIVE_SDMC,fsMakePath(PATH_EMPTY,"")))) {
      archive_open=true;
      const std::string relative=name.substr(5);
      if(R_SUCCEEDED(FSUSER_OpenDirectory(&handle,archive,fsMakePath(PATH_ASCII,relative.c_str())))) return true;
      FSUSER_CloseArchive(archive); archive_open=false;handle=0;
    }
#endif
    posix=opendir(name.c_str());
    return posix!=nullptr;
  }
  bool Active() const {
#ifdef __3DS__
    if(handle) return true;
#endif
    return posix!=nullptr;
  }
  int Next(Entry *entry) {
#ifdef __3DS__
    if(handle) {
      if(index==count) {
        index=count=0;
        if(R_FAILED(FSDIR_Read(handle,&count,16,batch))) return -1;
        if(!count) return 0;
      }
      const FS_DirectoryEntry &value=batch[index++];
      if(!utf8_utils::Utf16NameToUtf8(value.name,&entry->name)) {entry->name.clear();return 1;}
      entry->directory=(value.attributes&FS_ATTRIBUTE_DIRECTORY)!=0;
      entry->path=path+"/"+entry->name;
      return 1;
    }
#endif
    errno=0;
    dirent *value=readdir(posix);
    if(!value) return errno ? -1 : 0;
    entry->name=value->d_name; entry->path=path+"/"+entry->name;
    if(probe) {
      if(entry->name[0]=='.') {entry->directory=false;return 1;}
      if(value->d_type==DT_DIR || value->d_type==DT_REG) {entry->directory=value->d_type==DT_DIR;return 1;}
    }
    struct stat st;
    // lstat deliberately excludes links in the POSIX fallback/host backend.
    if(lstat(entry->path.c_str(),&st)) return 2; // Entry failed; directory remains usable.
    entry->directory=S_ISDIR(st.st_mode);
    if(!entry->directory && !S_ISREG(st.st_mode)) entry->name.clear();
    return 1;
  }
};
struct Pending {std::string path,name;size_t depth;};
}
// The 3DS directory batch is about 9 KB, so the probe state lives on the heap.
bool ContainsBook(const std::string &root,size_t depth) {
  std::unique_ptr<Directory> dir(new(std::nothrow) Directory);
  if(!dir) return false;
  dir->probe=true;
  std::vector<Pending> stack;
  stack.push_back({root,std::string(),depth});
  Entry entry;
  while(!stack.empty()) {
    const Pending current=stack.back();stack.pop_back();
    if(!dir->Open(current.path)) continue;
    int rc;
    // Direct files first; subfolders are only visited once this one is exhausted.
    while((rc=dir->Next(&entry))>0) {
      if(rc==2 || entry.name.empty() || entry.name[0]=='.') continue;
      if(entry.directory) {
        if(current.depth<kMaxFolderDepth) stack.push_back({entry.path,entry.name,current.depth+1});
      } else if(app_flow_utils::ShouldIndexBookFilename(entry.name.c_str()) &&
                app_flow_utils::DetectBookFormat(entry.name.c_str())!=FORMAT_UNDEF) return true;
    }
    dir->Close();
  }
  return false;
}
struct Cursor::State {
  RootSource roots=nullptr;void *context=nullptr;
  size_t index=0,errors=0,depth=1;bool children=false;
  std::deque<Pending> pending;
  Directory directory;
};
Cursor::Cursor():state_(new(std::nothrow) State) {}
Cursor::~Cursor() {}
bool Cursor::Start(RootSource roots,void *context,bool children) {
  Close();if(!state_ || !roots) return false;
  state_->roots=roots;state_->context=context;state_->children=children;
  state_->index=state_->errors=0;state_->depth=1;return true;
}
void Cursor::Close() {if(state_) {state_->directory.Close();state_->pending.clear();state_->roots=nullptr;}}
size_t Cursor::Errors() const {return state_ ? state_->errors : 0;}
Step Cursor::Next(Entry *entry) {
  if(!state_ || !state_->roots || !entry) return Step::End;
  auto &s=*state_;
  if(s.directory.Active()) {
    const int rc=s.directory.Next(entry);
    if(rc==2) {++s.errors;return Step::Skip;}
    if(rc<=0) {if(rc<0) ++s.errors;s.directory.Close();return Step::Skip;}
    if(entry->directory) {
      if(!entry->name.empty() && entry->name[0]!='.' && s.depth<kMaxFolderDepth)
        s.pending.push_back({entry->path,entry->name,s.depth+1});
      return Step::Skip;
    }
  } else if(!s.pending.empty()) {
    // Previous directory is closed: vet the next nested folder, then open it.
    const Pending next=s.pending.front();s.pending.pop_front();
    if(!ContainsBook(next.path,next.depth)) return Step::Skip;
    entry->path=next.path;entry->name=next.name;entry->directory=true;s.depth=next.depth;
    if(!s.directory.Open(entry->path)) ++s.errors;
    return Step::Item;
  } else {
    if(!s.roots(s.context,s.index++,entry)) {Close();return Step::End;}
    s.depth=1;
    if(entry->directory && s.children && !s.directory.Open(entry->path)) ++s.errors;
  }
  if(entry->name.empty() || entry->name[0]=='.' ||
     (!entry->directory && !app_flow_utils::ShouldIndexBookFilename(entry->name.c_str()))) return Step::Skip;
  return Step::Item;
}
}

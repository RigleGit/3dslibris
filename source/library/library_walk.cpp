#include "library/library_walk.h"
#include "shared/app_flow_utils.h"
#include "shared/utf8_utils.h"
#include <dirent.h>
#include <cerrno>
#include <deque>
#include <unordered_set>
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
    struct stat st;
    // lstat deliberately excludes links in the POSIX fallback/host backend.
    if(lstat(entry->path.c_str(),&st)) return 2; // Entry failed; directory remains usable.
    entry->directory=S_ISDIR(st.st_mode);
    if(!entry->directory && !S_ISREG(st.st_mode)) entry->name.clear();
    return 1;
  }
};
struct Pending {std::string path,name;size_t depth;};
const size_t kVetEntriesPerStep=16;
}
// Resumable search for a supported book below one folder. Plain
// opendir/readdir: no SD archive is opened per folder, and names are rejected
// by extension before any path is built or stat is spent. Step() reads at most
// `budget` entries, so a caller can interleave other work between calls.
namespace {
struct Vetter {
  enum Result {More,Found,NotFound};
  struct Level {std::string path;size_t depth;};
  std::vector<Level> stack;
  DIR *dp=nullptr;
  Level current;
  std::vector<std::string> subfolders;
  std::string root,found_path;
  ~Vetter() {Close();}
  void Start(const std::string &path,size_t depth) {
    Close();root=path;stack.push_back({path,depth});
  }
  void Close() {
    if(dp) {closedir(dp);dp=nullptr;}
    stack.clear();subfolders.clear();
  }
  // budget==0 runs to completion. Unreadable folders are counted in errors.
  Result Step(size_t budget,size_t *errors) {
    size_t used=0;
    while(true) {
      if(!dp) {
        if(stack.empty()) return NotFound;
        current=stack.back();stack.pop_back();
        dp=opendir(current.path.c_str());
        if(!dp) {if(errors) ++*errors;continue;}
        subfolders.clear();
      }
      // Direct files first; subfolders are only visited once this one is closed.
      while(!budget || used<budget) {
        ++used;
        dirent *ent=readdir(dp);
        if(!ent) {
          closedir(dp);dp=nullptr;
          for(size_t i=subfolders.size();i-->0;)
            stack.push_back({current.path+"/"+subfolders[i],current.depth+1});
          break;
        }
        if(ent->d_name[0]=='.') continue;
        bool directory=ent->d_type==DT_DIR;
        if(!directory) {
          if(!app_flow_utils::ShouldIndexBookFilename(ent->d_name) ||
             app_flow_utils::DetectBookFormat(ent->d_name)==FORMAT_UNDEF) {
            if(ent->d_type!=DT_UNKNOWN) continue;
          } else if(ent->d_type==DT_REG) return Hit();
          if(ent->d_type!=DT_UNKNOWN && ent->d_type!=DT_LNK) continue;
          struct stat st;
          // lstat keeps links out, as in the cursor; no recursion through symlinks.
          if(lstat((current.path+"/"+ent->d_name).c_str(),&st)) continue;
          directory=S_ISDIR(st.st_mode);
          if(!directory) {
            if(S_ISREG(st.st_mode) && app_flow_utils::ShouldIndexBookFilename(ent->d_name) &&
               app_flow_utils::DetectBookFormat(ent->d_name)!=FORMAT_UNDEF) return Hit();
            continue;
          }
        }
        if(current.depth<kMaxFolderDepth) subfolders.push_back(ent->d_name);
      }
      if(dp) return More;
    }
  }
  Result Hit() {found_path=current.path;Close();return Found;}
  // After Found: every folder from just below the start down to the book's
  // folder holds a book, so vetting them later can be answered from memory.
  void RecordChain(std::unordered_set<std::string> *known) const {
    for(size_t at=root.size();at<found_path.size();) {
      at=found_path.find('/',at+1);
      known->insert(found_path.substr(0,at==std::string::npos ? found_path.size() : at));
      if(at==std::string::npos) break;
    }
  }
};
} // namespace
bool ContainsBook(const std::string &root,size_t depth) {
  Vetter vet;vet.Start(root,depth);
  return vet.Step(0,nullptr)==Vetter::Found;
}
struct Cursor::State {
  RootSource roots=nullptr;void *context=nullptr;
  size_t index=0,errors=0,depth=1;bool children=false;
  std::deque<Pending> pending;
  Directory directory;
  Vetter vet;Pending target;bool vetting=false;
  std::unordered_set<std::string> known; // Folders already proven to hold a book.
};
Cursor::Cursor():state_(new(std::nothrow) State) {}
Cursor::~Cursor() {}
bool Cursor::Start(RootSource roots,void *context,bool children) {
  Close();if(!state_ || !roots) return false;
  state_->roots=roots;state_->context=context;state_->children=children;
  state_->index=state_->errors=0;state_->depth=1;return true;
}
void Cursor::Close() {
  if(!state_) return;
  state_->directory.Close();state_->pending.clear();state_->roots=nullptr;
  state_->vet.Close();state_->vetting=false;state_->known.clear();
}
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
  } else if(s.vetting || !s.pending.empty()) {
    // Previous directory is closed: vet the next nested folder, then open it.
    // Vetting is resumable: a few entries per call, Skip until it is decided.
    if(!s.vetting) {
      s.target=s.pending.front();s.pending.pop_front();
      if(s.known.erase(s.target.path)==0) {
        s.vet.Start(s.target.path,s.target.depth);s.vetting=true;
      }
    }
    if(s.vetting) {
      const Vetter::Result result=s.vet.Step(kVetEntriesPerStep,&s.errors);
      if(result==Vetter::More) return Step::Skip;
      s.vetting=false;
      if(result==Vetter::NotFound) return Step::Skip;
      s.vet.RecordChain(&s.known);
    }
    const Pending next=s.target;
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

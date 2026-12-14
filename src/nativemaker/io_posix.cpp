#include "psp_nativemaker/io.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <sstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#include <linux/fs.h>
#endif
#include <utility>
namespace psp_nativemaker {
namespace {
constexpr std::string_view layout_name=".nativemaker-iso-layout.tsv";
constexpr std::uint32_t invalid=0x80010016, badfd=0x80010009, denied=0x8001000d, readonly=0x8001001e, noent=0x80010002, ioerr=0x80010005, nodev=0x80010013, badptr=0x800200d3, async_busy=0x80020329, no_async=0x8002032a;
std::uint32_t error(int e) {
    switch(e){case ENODEV:return nodev;case ENOENT:return noent;case EBADF:return badfd;case EACCES:case EPERM:case ELOOP:return denied;case EROFS:return readonly;case EEXIST:return 0x80010011;case ENOTDIR:return 0x80010014;case ENOTEMPTY:return 0x8001005a;case EXDEV:return 0x80020322;case EISDIR:return 0x80010015;case ENOSPC:return 0x8001001c;case EINVAL:case EOVERFLOW:return invalid;case EMFILE:case ENFILE:return 0x80010018;default:return ioerr;}
}
struct Fd {int n=-1; explicit Fd(int fd=-1):n(fd){} ~Fd(){if(n>=0)::close(n);} Fd(Fd&& x) noexcept:n(std::exchange(x.n,-1)){} Fd& operator=(Fd&& x) noexcept{if(this!=&x){if(n>=0)::close(n);n=std::exchange(x.n,-1);}return *this;} Fd(const Fd&)=delete;};
std::string lower(std::string_view s){std::string r(s);for(char &c:r)if(c>='A'&&c<='Z')c=char(c-'A'+'a');return r;}
std::string upper(std::string_view s){std::string r(s);for(char &c:r)if(c>='a'&&c<='z')c=char(c-'a'+'A');return r;}
// Exact matches first, then a unique ASCII case-folded match. No symlink following.
std::string resolve_name(int dir,std::string_view requested){
    std::string name(requested);struct stat st{};
    if(::fstatat(dir,name.c_str(),&st,AT_SYMLINK_NOFOLLOW)==0)return name;
    Fd copy(::openat(dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC));if(copy.n<0)throw errno;
    DIR *d=::fdopendir(copy.n);if(!d)throw errno;copy.n=-1;
    std::string found;bool ambiguous=false;auto key=lower(name);
    errno=0;while(auto *entry=::readdir(d)){if(lower(entry->d_name)==key){if(!found.empty())ambiguous=true;found=entry->d_name;}}
    const int e=errno;::closedir(d);if(e)throw e;if(ambiguous)throw EINVAL;return found.empty()?name:found;
}
std::optional<std::string> guest_path(const psprecomp::GuestMemory &m,std::uint32_t p){
    if(!p)return {};
    std::string s;for(unsigned i=0;i<1024;++i){if(std::uint64_t(p)+i>0xffffffffull || !m.contains(p+i,1))return {};auto c=m.load8(p+i);if(!c)return s;s+=char(c);}return {};
}
std::uint64_t wide_error(std::uint32_t e){return 0xffffffff00000000ull|e;}
std::uint64_t result64(std::uint32_t v){return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(v)));}
}
struct DeviceIo::Impl {
    static constexpr std::uint64_t sector_size=2048;
    struct Extent {std::string path;std::uint64_t length,padded;dev_t dev;ino_t ino;};
    struct DiscLayout {std::map<std::uint32_t,Extent> extents;std::map<std::string,std::uint32_t> by_path;bool original_sectors=false;};
    struct RawView {std::uint64_t base,length,cursor,file_length;};
    struct Mount {Fd fd;bool writable;bool available=true;std::uint64_t generation=0;std::shared_ptr<DiscLayout> layout{};}; struct File{Fd fd;bool read,write;std::string device;std::uint64_t generation;std::optional<RawView> raw{};};
    struct Path {Fd dir;std::string leaf;bool writable;std::string device;std::uint64_t generation;std::string relative;};
    struct DirEntry {std::string name;struct stat meta;std::optional<std::uint32_t> lbn;};
    struct Directory {std::vector<DirEntry> entries;std::size_t next{};bool writable;std::string device;std::uint64_t generation;};
    std::shared_ptr<psprecomp::UidSource> uids;std::map<std::string,Mount> mounts;std::map<std::uint32_t,File> files;std::map<std::uint32_t,Directory> dirs;
    struct AsyncConfig {std::int32_t priority=-1;std::uint32_t callback{},argument{};};
    struct Job {bool ready{};std::uint64_t result{},deadline{},token{},serial{};std::function<std::uint64_t()> operation;};
    std::map<std::uint32_t,Job> jobs;std::map<std::uint32_t,AsyncConfig> async_config;std::int32_t default_priority=-1;std::uint64_t job_serial{};
    static constexpr std::size_t stdio_capacity=1024*1024;
    std::array<std::vector<std::uint8_t>,3> stdio;
    std::array<bool,3> stdio_open{true,true,true};
    std::size_t stdin_offset{};
    std::optional<std::uint32_t> executing;bool async_installed{};
    bool busy(std::uint32_t id) const {return jobs.contains(id)&&executing!=id;}
    bool exists(std::uint32_t id) const {return files.contains(id)||jobs.contains(id);}
    std::uint32_t allocate_fd() const {std::uint32_t id=3;while(id<64&&exists(id))++id;return id;}
    bool accessible(std::string_view device,std::uint64_t generation)const{auto i=mounts.find(std::string(device));return i!=mounts.end()&&i->second.available&&i->second.generation==generation;}
    Path resolve(std::string_view path,bool allow_root=false){
        auto colon=path.find(':');if(colon==path.npos)throw ENODEV;
        auto it=mounts.find(lower(path.substr(0,colon)));if(it==mounts.end()||!it->second.available)throw ENODEV;
        auto rest=path.substr(colon+1);if(rest.empty()||rest.front()!='/')throw EINVAL;
        Fd dir(::openat(it->second.fd.n,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC));if(dir.n<0)throw errno;
        std::vector<std::string> parts;
        while(!rest.empty()){auto slash=rest.find('/');auto part=rest.substr(0,slash);if(!part.empty()&&part!="."){if(part==".."||part.find_first_of(":\\\0",0,3)!=part.npos)throw EACCES;parts.emplace_back(part);}if(slash==rest.npos)break;rest.remove_prefix(slash+1);}
        if(parts.empty()){if(allow_root)return {std::move(dir),".",it->second.writable,it->first,it->second.generation,""};throw EISDIR;}
        // Host-only metadata is never part of the guest namespace.
        if(it->second.layout&&it->second.layout->original_sectors&&lower(parts.front())==layout_name)throw ENOENT;
        std::string relative;
        for(std::size_t i=0;i+1<parts.size();++i){auto n=resolve_name(dir.n,parts[i]);relative+=n+"/";Fd next(::openat(dir.n,n.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));if(next.n<0)throw errno;dir=std::move(next);}
        auto leaf=resolve_name(dir.n,parts.back());relative+=leaf;return {std::move(dir),std::move(leaf),it->second.writable,it->first,it->second.generation,std::move(relative)};
    }
    static void index_disc(DiscLayout &layout,int dir,std::string prefix,std::uint64_t &next,unsigned depth){
        if(depth>64)throw std::runtime_error("Disc tree depth limit");
        Fd copy(::openat(dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC));if(copy.n<0)throw std::runtime_error("Disc directory scan failed");
        DIR *raw=::fdopendir(copy.n);if(!raw)throw std::runtime_error("Disc directory scan failed");copy.n=-1;
        std::unique_ptr<DIR,int(*)(DIR*)> listing(raw,::closedir);std::vector<std::string> names;
        for(;;){errno=0;auto *e=::readdir(raw);if(!e){if(errno)throw std::runtime_error("Disc directory scan failed");break;}std::string n=e->d_name;if(n=="."||n=="..")continue;if(names.size()>=100000)throw std::runtime_error("Disc directory entry limit");names.push_back(std::move(n));}
        std::sort(names.begin(),names.end());
        for(auto &name:names){if(prefix.empty()&&layout.original_sectors&&lower(name)==layout_name){if(name!=layout_name)throw std::runtime_error("Reserved disc metadata name collision");continue;}struct stat st{};if(::fstatat(dir,name.c_str(),&st,AT_SYMLINK_NOFOLLOW)<0)throw std::runtime_error("Disc entry stat failed");
            if(!S_ISDIR(st.st_mode)&&!S_ISREG(st.st_mode))continue;
            if(name.find_first_of(":\\")!=name.npos||prefix.size()+name.size()>1000)throw std::runtime_error("Invalid disc tree path");
            auto path=prefix+name;
            if(S_ISDIR(st.st_mode)){Fd sub(::openat(dir,name.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));if(sub.n<0)throw std::runtime_error("Disc directory open failed");index_disc(layout,sub.n,path+"/",next,depth+1);continue;}
            if(st.st_size<0||std::uint64_t(st.st_size)>0xffffffffu||layout.extents.size()>=100000)throw std::runtime_error("Disc file or extent limit");
            auto size=static_cast<std::uint64_t>(st.st_size),sectors=std::max<std::uint64_t>(1,(size+sector_size-1)/sector_size);
            if(next+sectors>0x100000000ull)throw std::runtime_error("Disc sector address limit");
            const auto lbn=static_cast<std::uint32_t>(next);layout.by_path.emplace(path,lbn);layout.extents.emplace(lbn,Extent{std::move(path),size,sectors*sector_size,st.st_dev,st.st_ino});next+=sectors;
        }
    }
    // Optional host-generated ISO extent manifest. Every named file must match
    // the indexed tree exactly; unsupported overlapping extents are rejected.
    static void apply_original_layout(DiscLayout &layout,int fd){
        struct stat st{};if(::fstat(fd,&st)<0||!S_ISREG(st.st_mode)||st.st_size<0||st.st_size>16*1024*1024)throw std::runtime_error("Invalid ISO layout manifest");
        std::string text(static_cast<std::size_t>(st.st_size),'\0');std::size_t done=0;
        while(done<text.size()){auto n=::read(fd,text.data()+done,text.size()-done);if(n<0&&errno==EINTR)continue;if(n<=0)throw std::runtime_error("Truncated ISO layout manifest");done+=static_cast<std::size_t>(n);}
        std::istringstream stream(text);std::string line;
        if(!std::getline(stream,line)||line!="NATIVEMAKER_ISO_EXTENTS_V1")throw std::runtime_error("Unknown ISO layout manifest format");
        DiscLayout original;original.original_sectors=true;
        auto number=[](std::string_view x){std::uint32_t v{};auto [end,err]=std::from_chars(x.data(),x.data()+x.size(),v);if(x.empty()||err!=std::errc{}||end!=x.data()+x.size())throw std::runtime_error("Invalid ISO layout number");return v;};
        while(std::getline(stream,line)){
            auto a=line.find('\t'),b=a==line.npos?a:line.find('\t',a+1);
            if(a==line.npos||b==line.npos||line.find('\t',b+1)!=line.npos)throw std::runtime_error("Invalid ISO layout record");
            auto lbn=number(std::string_view(line).substr(0,a)),size=number(std::string_view(line).substr(a+1,b-a-1));auto path=line.substr(b+1);
            auto old=layout.by_path.find(path);if(old==layout.by_path.end())throw std::runtime_error("ISO layout path not in tree");
            auto extent=layout.extents.at(old->second);if(size!=extent.length)throw std::runtime_error("ISO layout file size mismatch");
            extent.padded=(std::uint64_t(size)+sector_size-1)/sector_size*sector_size;
            if(std::uint64_t(lbn)+extent.padded/sector_size>0x100000000ull||!original.by_path.emplace(path,lbn).second||!original.extents.emplace(lbn,std::move(extent)).second)throw std::runtime_error("Duplicate or out-of-range ISO layout extent");
        }
        if(original.by_path.size()!=layout.by_path.size())throw std::runtime_error("Incomplete ISO layout manifest");
        std::uint64_t end=0;for(const auto &[lbn,extent]:original.extents){if(lbn<end)throw std::runtime_error("Overlapping ISO layout extents unsupported");end=std::uint64_t(lbn)+extent.padded/sector_size;}
        layout=std::move(original);
    }
    // A strict supported subset of PSP raw paths: hexadecimal LBN and byte length.
    static std::optional<std::pair<std::uint32_t,std::uint32_t>> raw_path(std::string_view rest){
        constexpr std::string_view prefix="/sce_lbn",separator="_size";
        if(!rest.starts_with(prefix))return {};
        rest.remove_prefix(prefix.size());auto at=rest.find(separator);if(at==rest.npos)return {};
        auto hex=[](std::string_view s)->std::optional<std::uint32_t>{if(s.starts_with("0x"))s.remove_prefix(2);if(s.empty()||s.size()>8)return {};std::uint32_t v{};auto [end,err]=std::from_chars(s.data(),s.data()+s.size(),v,16);if(err!=std::errc{}||end!=s.data()+s.size())return {};return v;};
        auto lbn=hex(rest.substr(0,at)),size=hex(rest.substr(at+separator.size()));if(!lbn||!size)return {};return std::pair{*lbn,*size};
    }
    std::uint32_t open_raw(std::uint32_t id,std::string_view path,std::uint32_t flags){
        auto colon=path.find(':');auto device=lower(path.substr(0,colon));auto m=mounts.find(device);
        if(m==mounts.end()||!m->second.available)return nodev;
        if(!m->second.layout)return noent;
        if(flags!=1)return (flags&2)?readonly:invalid;
        auto range=raw_path(lower(path.substr(colon+1)));if(!range)return invalid;
        auto [start,length]=*range;auto &extents=m->second.layout->extents;auto it=extents.upper_bound(start);if(it==extents.begin())return noent;--it;
        auto &extent=it->second;auto offset=std::uint64_t(start-it->first)*sector_size;
        if(offset>=extent.padded||length>extent.padded-offset)return invalid; // no cross-file or fabricated ISO metadata reads
        auto p=resolve(device+":/"+extent.path);Fd fd(::openat(p.dir.n,p.leaf.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));if(fd.n<0)return error(errno);
        struct stat st{};if(::fstat(fd.n,&st)<0)return error(errno);
        if(!S_ISREG(st.st_mode)||st.st_size<0||std::uint64_t(st.st_size)!=extent.length||st.st_dev!=extent.dev||st.st_ino!=extent.ino)return ioerr;
        files.emplace(id,File{std::move(fd),true,false,p.device,p.generation,RawView{offset,length,0,extent.length}});return id;
    }

};
DeviceIo::DeviceIo(std::shared_ptr<psprecomp::UidSource> uids):impl_(std::make_unique<Impl>()){if(!uids)throw std::invalid_argument("UID source required");impl_->uids=std::move(uids);}
DeviceIo::~DeviceIo()=default;
void DeviceIo::mount(std::string device,const std::filesystem::path &root,bool writable){
    device=lower(device);if(device.empty()||device.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_")!=device.npos||impl_->mounts.contains(device))throw std::invalid_argument("Invalid or duplicate device mount");
    Fd fd(::open(root.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));if(fd.n<0)throw std::runtime_error("Cannot open device root");impl_->mounts.emplace(std::move(device),Impl::Mount{std::move(fd),writable});
}
void DeviceIo::mount_disc_tree(std::string device,const std::filesystem::path &root){
    device=lower(device);mount(device,root,false);auto &m=impl_->mounts.at(device);
    try{auto layout=std::make_shared<Impl::DiscLayout>();
        Fd manifest(::openat(m.fd.n,layout_name.data(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));
        if(manifest.n<0&&errno!=ENOENT)throw std::runtime_error("Cannot open ISO layout manifest");
        layout->original_sectors=manifest.n>=0;
        std::uint64_t next=0x100;Impl::index_disc(*layout,m.fd.n,"",next,0);
        if(manifest.n>=0)Impl::apply_original_layout(*layout,manifest.n);
        m.layout=std::move(layout);}
    catch(...){impl_->mounts.erase(device);throw;}
}
void DeviceIo::set_available(std::string_view device,bool available){auto i=impl_->mounts.find(lower(device));if(i==impl_->mounts.end())throw std::invalid_argument("Unknown mount");if(i->second.available!=available){if(!available)++i->second.generation;i->second.available=available;}}
std::uint32_t DeviceIo::open(std::string_view path,std::uint32_t flags,std::uint32_t mode){
    auto id=impl_->allocate_fd();if(id==64)return 0x80010018;return open_at(id,path,flags,mode);
}
std::uint32_t DeviceIo::open_at(std::uint32_t id,std::string_view path,std::uint32_t flags,std::uint32_t mode){
    if(id<3||id>=64||impl_->files.contains(id)||impl_->busy(id))return async_busy;
    try{auto colon=path.find(':');if(colon!=path.npos&&lower(path.substr(colon+1)).starts_with("/sce_lbn"))return impl_->open_raw(id,path,flags);
        // Compatibility subset: read-only named UMD files opened with the
        // observed high read hint. PPSSPP's access conversion ignores this bit;
        // its physical PSP semantics are unverified. No writable, raw-sector,
        // memory-stick or unrelated high-flag access is broadened.
        if(flags==0x02000001u&&colon!=path.npos){auto mount=impl_->mounts.find(lower(path.substr(0,colon)));if(mount!=impl_->mounts.end()&&mount->second.layout&&!mount->second.writable)flags=1;}
        const auto access=flags&3u;bool rd=access&1,wr=access&2;
        if(!access || (flags&~0xf03u) || (!wr&&(flags&0x700u)) || ((flags&0x800u)&&!(flags&0x200u)))return invalid;
        auto p=impl_->resolve(path);if(!p.writable && (wr||(flags&0x200)))return readonly;
        int f=access==3?O_RDWR:wr?O_WRONLY:O_RDONLY;if(flags&0x100)f|=O_APPEND;if(flags&0x200)f|=O_CREAT;if(flags&0x400)f|=O_TRUNC;if(flags&0x800)f|=O_EXCL;
        // Check existing type before truncating; open no-follow and nonblocking to avoid special-file waits.
        struct stat st{};if(::fstatat(p.dir.n,p.leaf.c_str(),&st,AT_SYMLINK_NOFOLLOW)==0&&!S_ISREG(st.st_mode))return S_ISDIR(st.st_mode)?0x80010015u:denied;
        Fd fd(::openat(p.dir.n,p.leaf.c_str(),f|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,mode&0777u));if(fd.n<0)return error(errno);
        if(::fstat(fd.n,&st)<0||!S_ISREG(st.st_mode))return denied;
        impl_->files.emplace(id,Impl::File{std::move(fd),rd,wr,p.device,p.generation});return id;
    }catch(int e){return e==ENODEV?nodev:error(e);}
}
std::optional<std::vector<std::uint8_t>> DeviceIo::read_file(std::string_view path,std::size_t limit){
    try{auto colon=path.find(':');if(colon!=path.npos&&lower(path.substr(colon+1)).starts_with("/sce_lbn")){
        auto id=impl_->allocate_fd();if(id==64||impl_->open_raw(id,path,1)!=id)return {};
        struct Guard{DeviceIo &io;std::uint32_t id;~Guard(){io.close(id);}} guard{*this,id};
        const auto &file=impl_->files.at(id);const auto &v=*file.raw;if(v.length>limit)return {};
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(v.length),0);
        const auto count=v.base<v.file_length?std::min(v.length,v.file_length-v.base):0;
        std::size_t done=0;while(done<count){auto n=::pread(file.fd.n,bytes.data()+done,static_cast<std::size_t>(count-done),static_cast<off_t>(v.base+done));if(n<0&&errno==EINTR)continue;if(n<=0)return {};done+=static_cast<std::size_t>(n);}return bytes;
        }
        auto p=impl_->resolve(path);Fd fd(::openat(p.dir.n,p.leaf.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));
        struct stat st{};if(fd.n<0||::fstat(fd.n,&st)<0||!S_ISREG(st.st_mode)||st.st_size<0||std::uint64_t(st.st_size)>limit)return {};
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(st.st_size));std::size_t done=0;
        while(done<bytes.size()){auto n=::read(fd.n,bytes.data()+done,bytes.size()-done);if(n<0&&errno==EINTR)continue;if(n<=0)return {};done+=static_cast<std::size_t>(n);}
        std::uint8_t extra;ssize_t n;do{n=::read(fd.n,&extra,1);}while(n<0&&errno==EINTR);if(n!=0)return {};return bytes;
    }catch(int){return {};}
}
void DeviceIo::set_stdin(std::span<const std::uint8_t> bytes){
    if(bytes.size()>Impl::stdio_capacity)throw std::invalid_argument("Virtual stdin exceeds capacity");
    impl_->stdio[0].assign(bytes.begin(),bytes.end());impl_->stdin_offset=0;
}
std::vector<std::uint8_t> DeviceIo::take_output(std::uint32_t fd){
    if(fd!=1&&fd!=2)throw std::invalid_argument("Not an output stream");
    return std::exchange(impl_->stdio[fd],{});
}
std::uint32_t DeviceIo::close(std::uint32_t id){if(id<3){if(!impl_->stdio_open[id])return badfd;impl_->stdio_open[id]=false;return 0;}if(impl_->busy(id))return async_busy;auto i=impl_->files.find(id);if(i==impl_->files.end())return badfd;int fd=std::exchange(i->second.fd.n,-1);impl_->files.erase(i);if(!impl_->jobs.contains(id))impl_->async_config.erase(id);return ::close(fd)==0?0:error(errno);}
std::uint32_t DeviceIo::read(psprecomp::GuestMemory &m,std::uint32_t id,std::uint32_t ptr,std::uint32_t size){
    if(id<3){
        if(id!=0||!impl_->stdio_open[id])return badfd;
        if(size>0x7fffffffu)return invalid;
        if(!size)return 0;
        if(!ptr||!m.contains(ptr,size))return badptr;
        auto &in=impl_->stdio[0];auto n=std::min<std::size_t>(size,in.size()-impl_->stdin_offset);
        if(n)m.copy_in(ptr,std::span(in).subspan(impl_->stdin_offset,n));
        impl_->stdin_offset+=n;return static_cast<std::uint32_t>(n);
    }
    if(impl_->busy(id))return async_busy;
    auto i=impl_->files.find(id);if(i==impl_->files.end()||!i->second.read)return badfd;if(!impl_->accessible(i->second.device,i->second.generation))return nodev;if(!size)return 0;if(size>0x7fffffffu)return invalid;if(!ptr||!m.contains(ptr,size))return badptr;
    if(i->second.raw){auto &v=*i->second.raw;if(v.cursor>=v.length)return 0;auto count=std::min<std::uint64_t>(size,v.length-v.cursor);std::array<std::uint8_t,65536> buf{};std::uint32_t done=0;
        while(done<count){auto pos=v.base+v.cursor;auto k=std::min<std::uint64_t>(count-done,buf.size());if(pos<v.file_length){k=std::min(k,v.file_length-pos);auto n=::pread(i->second.fd.n,buf.data(),static_cast<std::size_t>(k),static_cast<off_t>(pos));if(n<0){if(errno==EINTR)continue;return done?done:error(errno);}if(!n)return done?done:ioerr;k=static_cast<std::uint64_t>(n);}else std::fill_n(buf.begin(),static_cast<std::size_t>(k),0);
            m.copy_in(ptr+done,std::span(buf.data(),static_cast<std::size_t>(k)));v.cursor+=k;done+=static_cast<std::uint32_t>(k);}return done;}
    std::array<std::uint8_t,65536> buf{};std::uint32_t done=0;while(done<size){auto n=::read(i->second.fd.n,buf.data(),std::min<std::size_t>(size-done,buf.size()));if(n<0){if(errno==EINTR)continue;return done?done:error(errno);}if(!n)break;m.copy_in(ptr+done,std::span(buf.data(),static_cast<std::size_t>(n)));done+=static_cast<std::uint32_t>(n);}return done;
}
std::uint32_t DeviceIo::write(const psprecomp::GuestMemory &m,std::uint32_t id,std::uint32_t ptr,std::uint32_t size){
    if(id<3){
        if(id==0||!impl_->stdio_open[id])return badfd;
        if(size>0x7fffffffu)return invalid;
        if(!size)return 0;
        if(!ptr||!m.contains(ptr,size))return badptr;
        auto &out=impl_->stdio[id];auto n=std::min<std::size_t>(size,Impl::stdio_capacity-out.size());
        if(!n)return 0x8001001cu;
        auto old=out.size();out.resize(old+n);m.copy_out(ptr,std::span(out).subspan(old,n));return static_cast<std::uint32_t>(n);
    }
    if(impl_->busy(id))return async_busy;
    auto i=impl_->files.find(id);if(i==impl_->files.end()||!i->second.write)return badfd;if(!impl_->accessible(i->second.device,i->second.generation))return nodev;if(!size)return 0;if(size>0x7fffffffu)return invalid;if(!ptr||!m.contains(ptr,size))return badptr;
    std::array<std::uint8_t,65536> buf{};std::uint32_t done=0;while(done<size){auto k=std::min<std::size_t>(size-done,buf.size());m.copy_out(ptr+done,std::span(buf.data(),k));auto n=::write(i->second.fd.n,buf.data(),k);if(n<0){if(errno==EINTR)continue;return done?done:error(errno);}if(!n)return done?done:ioerr;done+=static_cast<std::uint32_t>(n);}return done;
}
std::uint64_t DeviceIo::seek(std::uint32_t id,std::int64_t offset,std::uint32_t whence){if(impl_->busy(id))return wide_error(async_busy);auto i=impl_->files.find(id);if(i==impl_->files.end())return wide_error(badfd);if(!impl_->accessible(i->second.device,i->second.generation))return wide_error(nodev);if(whence>2)return wide_error(invalid);if(i->second.raw){auto &v=*i->second.raw;auto base=whence==0?0ull:whence==1?v.cursor:v.length;std::uint64_t result;
    if(offset<0){auto magnitude=std::uint64_t(-(offset+1))+1;if(magnitude>base)return wide_error(invalid);result=base-magnitude;}else{if(std::uint64_t(offset)>std::uint64_t(std::numeric_limits<std::int64_t>::max())-base)return wide_error(invalid);result=base+static_cast<std::uint64_t>(offset);}v.cursor=result;return result;}auto n=::lseek(i->second.fd.n,offset,whence==0?SEEK_SET:whence==1?SEEK_CUR:SEEK_END);return n<0?wide_error(error(errno)):static_cast<std::uint64_t>(n);}
std::uint32_t DeviceIo::dopen(std::string_view path){
    try{auto p=impl_->resolve(path,true);Fd fd(::openat(p.dir.n,p.leaf.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));if(fd.n<0)return error(errno);
        DIR *raw=::fdopendir(fd.n);if(!raw)return error(errno);fd.n=-1;
        std::unique_ptr<DIR,int(*)(DIR*)> dir(raw,::closedir);Impl::Directory listing{{},0,p.writable,p.device,p.generation};
        for(;;){errno=0;auto *entry=::readdir(dir.get());if(!entry){if(errno)return error(errno);break;}std::string n(entry->d_name);if(n=="."||n=="..")continue;
            struct stat st{};if(::fstatat(::dirfd(dir.get()),n.c_str(),&st,AT_SYMLINK_NOFOLLOW)<0)return error(errno);if(!S_ISDIR(st.st_mode)&&!S_ISREG(st.st_mode))continue;std::optional<std::uint32_t> lbn;auto &layout=impl_->mounts.at(p.device).layout;
            if(layout&&layout->original_sectors&&p.relative.empty()&&n==layout_name)continue;
            if(layout){if(S_ISDIR(st.st_mode))lbn=0;else {auto key=p.relative.empty()?n:p.relative+"/"+n;auto at=layout->by_path.find(key);if(at==layout->by_path.end())return ioerr;auto &e=layout->extents.at(at->second);if(st.st_size<0||std::uint64_t(st.st_size)!=e.length||st.st_dev!=e.dev||st.st_ino!=e.ino)return ioerr;lbn=at->second;}}
            listing.entries.push_back({std::move(n),st,lbn});}
        // Keep legacy uppercase UMD display names only for unique folded names.
        // Colliding names must retain their exact spelling so every listed entry
        // can be reopened and maps to its own synthetic extent.
        if(impl_->mounts.at(p.device).layout){
            std::map<std::string,std::size_t> folded_counts;
            for(const auto &entry:listing.entries)++folded_counts[upper(entry.name)];
            for(auto &entry:listing.entries){auto folded=upper(entry.name);if(folded_counts.at(folded)==1)entry.name=std::move(folded);}
        }
        std::sort(listing.entries.begin(),listing.entries.end(),[](auto &a,auto &b){return a.name<b.name;});
        auto id=impl_->uids->allocate();if(!id)return 0x80010018;impl_->dirs.emplace(id,std::move(listing));return id;
    }catch(int e){return error(e);}
}
namespace {
void date(psprecomp::GuestMemory &m,std::uint32_t p,std::time_t seconds){
    std::tm t{};if(!::gmtime_r(&seconds,&t)){m.zero(p,16);return;}
    const int values[]={t.tm_year+1900,t.tm_mon+1,t.tm_mday,t.tm_hour,t.tm_min,t.tm_sec};
    for(unsigned i=0;i<6;++i)m.store16(p+i*2,static_cast<std::uint16_t>(values[i]));
    m.store32(p+12,0);
}
// SceIoStat: only the public fields and, on UMD, the first private
// word are written. The remaining caller-owned words stay untouched.
void write_stat(psprecomp::GuestMemory&m,std::uint32_t p,const struct stat&st,bool writable,std::optional<std::uint32_t> lbn,std::optional<std::uint64_t> size={}){
    const bool directory=S_ISDIR(st.st_mode);const auto perm=writable?0777u:0555u;
    m.store32(p,(directory?0x1000u:0x2000u)|perm);m.store32(p+4,(directory?0x10u:0x20u)|((writable||lbn.has_value())?0u:1u));
    const auto n=size.value_or(directory?0ull:static_cast<std::uint64_t>(st.st_size));m.store32(p+8,std::uint32_t(n));m.store32(p+12,std::uint32_t(n>>32));
    date(m,p+16,st.st_ctime);date(m,p+32,st.st_atime);date(m,p+48,st.st_mtime);
    if(lbn)m.store32(p+64,*lbn);
}
}
std::uint32_t DeviceIo::getstat(psprecomp::GuestMemory&m,std::string_view path,std::uint32_t out){
    if(!out||(out&3)||std::uint64_t(out)+88>0x100000000ull||!m.contains(out,88))return badptr;
    try{
        const auto colon=path.find(':');if(colon==path.npos)return nodev;
        auto device=lower(path.substr(0,colon));auto mount=impl_->mounts.find(device);
        if(mount==impl_->mounts.end()||!mount->second.available)return nodev;
        auto &layout=mount->second.layout;std::optional<std::uint32_t> lbn;std::optional<std::uint64_t> raw_size;const Impl::Extent* extent=nullptr;
        std::string named(path);const auto rest=lower(path.substr(colon+1));
        if(rest.starts_with("/sce_lbn")){
            if(!layout)return noent;
            auto range=Impl::raw_path(rest);if(!range)return invalid;
            const auto [start,length]=*range;auto it=layout->extents.upper_bound(start);if(it==layout->extents.begin())return noent;--it;
            extent=&it->second;const auto offset=std::uint64_t(start-it->first)*Impl::sector_size;
            if(offset>=extent->padded||length>extent->padded-offset)return invalid;
            named=device+":/"+extent->path;lbn=start;raw_size=length;
        }
        auto p=impl_->resolve(named,true);if(p.relative.empty())return invalid;
        struct stat st{};if(::fstatat(p.dir.n,p.leaf.c_str(),&st,AT_SYMLINK_NOFOLLOW)<0)return error(errno);
        if(!S_ISDIR(st.st_mode)&&!S_ISREG(st.st_mode))return denied;
        if(S_ISREG(st.st_mode)&&st.st_size<0)return ioerr;
        if(layout){
            if(S_ISDIR(st.st_mode)){if(extent)return ioerr;lbn=0;}
            else {auto at=layout->by_path.find(p.relative);if(at==layout->by_path.end())return ioerr;auto &e=layout->extents.at(at->second);
                if((extent&&extent!=&e)||std::uint64_t(st.st_size)!=e.length||st.st_dev!=e.dev||st.st_ino!=e.ino)return ioerr;
                if(!lbn)lbn=at->second;
            }
        }
        write_stat(m,out,st,p.writable&&((st.st_mode&0222)!=0),lbn,raw_size);return 0;
    }catch(int e){return error(e);}
}
std::uint32_t DeviceIo::dread(psprecomp::GuestMemory &m,std::uint32_t id,std::uint32_t p){
    auto i=impl_->dirs.find(id);if(i==impl_->dirs.end())return 0x80020323u;if(!p||(p&3)||!m.contains(p,352))return badptr;
    auto &d=i->second;if(!impl_->accessible(d.device,d.generation))return nodev;if(d.next==d.entries.size()){m.store8(p+88,0);return 0;}
    auto &e=d.entries[d.next];write_stat(m,p,e.meta,d.writable,e.lbn);
    m.zero(p+88,256);for(std::size_t j=0;j<std::min<std::size_t>(255,e.name.size());++j)m.store8(p+88+static_cast<std::uint32_t>(j),static_cast<std::uint8_t>(e.name[j]));
    ++d.next;return 1;
}
std::uint32_t DeviceIo::dclose(std::uint32_t id){return impl_->dirs.erase(id)?0:0x80020323u;}
std::uint32_t DeviceIo::mkdir(std::string_view path,std::uint32_t mode){try{auto p=impl_->resolve(path);if(!p.writable)return readonly;return ::mkdirat(p.dir.n,p.leaf.c_str(),mode&0777u)==0?0:error(errno);}catch(int e){return e==ENODEV?nodev:error(e);}}
// Directory and file removal use the same descriptor-relative, no-follow
// resolution as open/stat. Never recursively delete a directory or follow links.
std::uint32_t DeviceIo::remove(std::string_view path){
    try{auto p=impl_->resolve(path);if(!p.writable)return readonly;
        struct stat st{};if(::fstatat(p.dir.n,p.leaf.c_str(),&st,AT_SYMLINK_NOFOLLOW)<0)return error(errno);
        if(S_ISDIR(st.st_mode))return error(EISDIR);if(!S_ISREG(st.st_mode))return denied;
        return ::unlinkat(p.dir.n,p.leaf.c_str(),0)==0?0:error(errno);
    }catch(int e){return error(e);}
}
std::uint32_t DeviceIo::rmdir(std::string_view path){
    try{auto p=impl_->resolve(path);if(!p.writable)return readonly;
        struct stat st{};if(::fstatat(p.dir.n,p.leaf.c_str(),&st,AT_SYMLINK_NOFOLLOW)<0)return error(errno);
        if(S_ISLNK(st.st_mode))return denied;if(!S_ISDIR(st.st_mode))return error(ENOTDIR);
        return ::unlinkat(p.dir.n,p.leaf.c_str(),AT_REMOVEDIR)==0?0:error(errno);
    }catch(int e){return error(e);}
}
std::uint32_t DeviceIo::rename(std::string_view from,std::string_view to){
    if(from.find_first_of("*?")!=from.npos||to.find_first_of("*?")!=to.npos)return invalid;
    try{
        auto a=impl_->resolve(from);if(!a.writable)return readonly;
        struct stat source{};if(::fstatat(a.dir.n,a.leaf.c_str(),&source,AT_SYMLINK_NOFOLLOW)<0)return error(errno);
        if(!S_ISREG(source.st_mode)&&!S_ISDIR(source.st_mode))return denied;
        // PSP rename is a rename within the original directory. A bare leaf
        // denotes that directory; require explicitly named paths to agree.
        std::string target(to);
        if(to.find(':')==to.npos){
            if(to.empty()||to.find_first_of("/\\")!=to.npos||to=="."||to=="..")return invalid;
            target=std::string(from.substr(0,from.find_last_of('/')+1))+target;
        }
        auto b=impl_->resolve(target);if(a.device!=b.device)return error(EXDEV);if(!b.writable)return readonly;
        struct stat da{},db{};if(::fstat(a.dir.n,&da)<0||::fstat(b.dir.n,&db)<0)return error(errno);
        if(da.st_dev!=db.st_dev||da.st_ino!=db.st_ino)return invalid;
        struct stat dest{};if(::fstatat(b.dir.n,b.leaf.c_str(),&dest,AT_SYMLINK_NOFOLLOW)==0)return S_ISLNK(dest.st_mode)?denied:error(EEXIST);
        if(errno!=ENOENT)return error(errno);
#if defined(__linux__) && defined(SYS_renameat2)
        // Atomic no-overwrite: even a host-side race cannot overwrite an existing entry.
        return ::syscall(SYS_renameat2,a.dir.n,a.leaf.c_str(),b.dir.n,b.leaf.c_str(),RENAME_NOREPLACE)==0?0:error(errno);
#else
        // Do not replace a destination on hosts lacking an atomic no-replace primitive.
        return 0x80000004u;
#endif
    }catch(int e){return error(e);}
}
std::uint32_t DeviceIo::devctl(psprecomp::GuestMemory &m,std::string_view device,std::uint32_t command,std::uint32_t in,std::uint32_t in_size,std::uint32_t out,std::uint32_t out_size){
    constexpr std::uint32_t bad_params=0x80220081u,unsupported=0x80000004u;
    auto name=lower(device);
    if(name!="ms0:"&&name!="fatms0:"&&name!="mscmhc0:"&&name!="memstick:")return unsupported;
    auto i=impl_->mounts.find("ms0");bool inserted=i!=impl_->mounts.end()&&i->second.available;
    auto pointer=[&](std::uint32_t p,std::uint32_t n){return p&&!(p&3)&&std::uint64_t(p)+n<=0x100000000ull&&m.contains(p,n);};
    auto write32=[&](std::uint32_t v){if(in||in_size||out_size<4||!pointer(out,4))return bad_params;m.store32(out,v);return 0u;};
    switch(command){
    case 0x02025801u: return write32(inserted?4u:1u); // driver status
    case 0x02025806u: return write32(inserted?1u:2u); // insertion status
    case 0x02425823u: return write32(inserted?1u:0u); // mounted FAT availability
    case 0x02425824u: {
        if(!inserted)return nodev;
        struct statvfs fs{};if(::fstatvfs(i->second.fd.n,&fs)<0)return error(errno);
        return write32((!i->second.writable||(fs.f_flag&ST_RDONLY))?1u:0u);
    }
    case 0x02425818u: {
        if(!inserted)return nodev;
        if(in_size<4||!pointer(in,4)||out||out_size)return bad_params;
        auto dest=m.load32(in);if(!pointer(dest,20))return bad_params;
        auto a=psprecomp::GuestMemory::canonical(in),b=psprecomp::GuestMemory::canonical(dest);
        if(a<std::uint64_t(b)+20&&b<std::uint64_t(a)+4)return bad_params;
        struct statvfs fs{};if(::fstatvfs(i->second.fd.n,&fs)<0)return error(errno);
        // Present the actual backing filesystem capacity in provisional PSP geometry.
        constexpr std::uint64_t cluster=32768;constexpr std::uint32_t max=0xffffffffu;
        auto clusters=[&](std::uint64_t count){auto unit=std::uint64_t(fs.f_frsize?fs.f_frsize:fs.f_bsize);if(!unit)return 0u;if(count>std::uint64_t(max)*cluster/unit)return max;return static_cast<std::uint32_t>((count*unit)/cluster);};
        auto total=clusters(fs.f_blocks);auto avail=std::min(total,clusters(fs.f_bavail));
        if(!i->second.writable||(fs.f_flag&ST_RDONLY))avail=0;
        m.store32(dest,total);m.store32(dest+4,avail);m.store32(dest+8,total);m.store32(dest+12,512);m.store32(dest+16,64);return 0;
    }
    default:return unsupported;
    }
}
std::shared_ptr<DeviceIo> install_device_io(psprecomp::Runtime &rt){
    auto io=std::make_shared<DeviceIo>(rt.uid_source());auto add=[&](auto nid,auto fn){rt.register_hle("IoFileMgrForUser",nid,fn);};
    add(0x54F5FB11u,[io](auto&r,auto&c){auto out=r.guest_arg(c,4),len=r.guest_arg(c,5);auto path=guest_path(r.memory(),c.gpr[4]);if(!path||!out||!len){c.set_gpr(2,badptr);return;}c.set_gpr(2,io->devctl(r.memory(),*path,c.gpr[5],c.gpr[6],c.gpr[7],*out,*len));});
    add(0x109F50BCu,[io](auto &r,auto &c){auto path=guest_path(r.memory(),c.gpr[4]);c.set_gpr(2,path?io->open(*path,c.gpr[5],c.gpr[6]):badptr);});
    add(0x810C4BC3u,[io](auto &,auto &c){c.set_gpr(2,io->close(c.gpr[4]));});
    add(0x6A638D83u,[io](auto &r,auto &c){c.set_gpr(2,io->read(r.memory(),c.gpr[4],c.gpr[5],c.gpr[6]));});
    add(0x42EC03ACu,[io](auto &r,auto &c){c.set_gpr(2,io->write(r.memory(),c.gpr[4],c.gpr[5],c.gpr[6]));});
    // 64-bit offset occupies aligned argument words 2 and 3; whence is word 4.
    add(0x27EB27B8u,[io](auto &r,auto &c){auto whence=r.guest_arg(c,4);auto v=whence?io->seek(c.gpr[4],std::bit_cast<std::int64_t>(std::uint64_t(c.gpr[6])|(std::uint64_t(c.gpr[7])<<32)),*whence):wide_error(badptr);c.set_gpr(2,std::uint32_t(v));c.set_gpr(3,std::uint32_t(v>>32));});
    add(0x68963324u,[io](auto &,auto &c){auto v=io->seek(c.gpr[4],std::bit_cast<std::int32_t>(c.gpr[5]),c.gpr[6]);c.set_gpr(2,std::uint32_t(v));});
    add(0xACE946E8u,[io](auto &r,auto &c){auto path=guest_path(r.memory(),c.gpr[4]);c.set_gpr(2,path?io->getstat(r.memory(),*path,c.gpr[5]):badptr);});
    add(0x06A70004u,[io](auto &r,auto &c){auto path=guest_path(r.memory(),c.gpr[4]);c.set_gpr(2,path?io->mkdir(*path,c.gpr[5]):badptr);});
    add(0x779103A0u,[io](auto&r,auto&c){auto a=guest_path(r.memory(),c.gpr[4]),b=guest_path(r.memory(),c.gpr[5]);c.set_gpr(2,a&&b?io->rename(*a,*b):badptr);});
    add(0xF27A9C51u,[io](auto&r,auto&c){auto path=guest_path(r.memory(),c.gpr[4]);c.set_gpr(2,path?io->remove(*path):badptr);});
    add(0x1117C65Fu,[io](auto&r,auto&c){auto path=guest_path(r.memory(),c.gpr[4]);c.set_gpr(2,path?io->rmdir(*path):badptr);});
    add(0xB29DDF9Cu,[io](auto &r,auto &c){auto path=guest_path(r.memory(),c.gpr[4]);c.set_gpr(2,path?io->dopen(*path):badptr);});
    add(0xE3EB004Cu,[io](auto &r,auto &c){c.set_gpr(2,io->dread(r.memory(),c.gpr[4],c.gpr[5]));});
    add(0xEB092469u,[io](auto &,auto &c){c.set_gpr(2,io->dclose(c.gpr[4]));});
    rt.register_hle("StdioForUser",0x172D316Eu,[](auto &,auto &c){c.set_gpr(2,0);});
    rt.register_hle("StdioForUser",0xA6BAB2E9u,[](auto &,auto &c){c.set_gpr(2,1);});
    rt.register_hle("StdioForUser",0xF78BA90Au,[](auto &,auto &c){c.set_gpr(2,2);});
    return io;
}
void install_async_device_io(psprecomp::Runtime &rt,const std::shared_ptr<DeviceIo> &io,const std::shared_ptr<Scheduler> &scheduler,const std::shared_ptr<VirtualClock> &clock,std::uint32_t latency){
    if(!io||!scheduler||!clock||!latency||io->impl_->async_installed)throw std::invalid_argument("Invalid or duplicate async IO installation");
    io->impl_->async_installed=true;auto *raw=io.get();std::weak_ptr<DeviceIo> weak=io;
    auto schedule=[weak,scheduler](std::uint32_t id,std::uint64_t when,std::uint32_t priority){
        return scheduler->schedule_event(when,[weak,id](Scheduler &s){
            auto device=weak.lock();if(!device)return;auto &state=*device->impl_;auto i=state.jobs.find(id);if(i==state.jobs.end()||i->second.ready)return;
            struct Scope {DeviceIo::Impl &state;~Scope(){state.executing.reset();}} scope{state};state.executing=id;
            auto &job=i->second;job.result=job.operation();job.operation={};job.ready=true;job.token=0;
            auto cfg=state.async_config.find(id);if(cfg!=state.async_config.end()&&cfg->second.callback){if(s.notify_callback(cfg->second.callback,cfg->second.argument)!=0)cfg->second.callback=0;}
        },priority);
    };
    auto priority=[raw,scheduler](std::uint32_t id){auto &st=*raw->impl_;auto it=st.async_config.find(id);auto p=it==st.async_config.end()?st.default_priority:it->second.priority;return p<0?scheduler->current_priority():static_cast<std::uint32_t>(p);};
    auto submit=[raw,clock,latency,schedule,priority](std::uint32_t id,std::function<std::uint64_t()> op,bool opening=false)->std::uint32_t {
        auto &st=*raw->impl_;if(st.jobs.contains(id))return async_busy;if(!opening&&!st.files.contains(id))return badfd;
        if(clock->now()>std::numeric_limits<std::uint64_t>::max()-latency||st.job_serial==std::numeric_limits<std::uint64_t>::max())return invalid;
        st.async_config.try_emplace(id,DeviceIo::Impl::AsyncConfig{st.default_priority,0,0});
        auto when=clock->now()+latency;auto [i,inserted]=st.jobs.emplace(id,DeviceIo::Impl::Job{false,0,when,0,++st.job_serial,std::move(op)});if(!inserted)return async_busy;
        try{i->second.token=schedule(id,when,priority(id));}catch(...){st.jobs.erase(i);throw;}return 0;
    };
    auto consume=[io](psprecomp::GuestMemory &mem,std::uint32_t id,std::uint32_t out,std::uint64_t serial=0)->std::optional<std::uint32_t>{
        auto &st=*io->impl_;if(!out||(out&3)||!mem.contains(out,8))return badptr;
        auto i=st.jobs.find(id);if(i==st.jobs.end())return st.files.contains(id)?no_async:badfd;if(serial&&i->second.serial!=serial)return no_async;if(!i->second.ready)return {};
        auto v=i->second.result;mem.store32(out,std::uint32_t(v));mem.store32(out+4,std::uint32_t(v>>32));st.jobs.erase(i);if(!st.files.contains(id))st.async_config.erase(id);return 0;
    };
    auto add=[&](auto nid,auto fn){rt.register_hle("IoFileMgrForUser",nid,fn);};
    add(0x89AA9906u,[io,submit,raw](auto &r,auto &c){auto path=guest_path(r.memory(),c.gpr[4]);if(!path){c.set_gpr(2,badptr);return;}auto id=raw->impl_->allocate_fd();if(id==64){c.set_gpr(2,0x80010018u);return;}auto flags=c.gpr[5],mode=c.gpr[6];auto status=submit(id,[raw,id,path=*path,flags,mode]{return result64(raw->open_at(id,path,flags,mode));},true);c.set_gpr(2,status?status:id);});
    add(0xA0B5A7C2u,[io,submit,raw](auto &r,auto &c){auto id=c.gpr[4],p=c.gpr[5],n=c.gpr[6];if(n>0x7fffffffu){c.set_gpr(2,invalid);return;}if(n&&(!p||!r.memory().contains(p,n))){c.set_gpr(2,badptr);return;}auto *m=&r.memory();c.set_gpr(2,submit(id,[raw,m,id,p,n]{return result64(raw->read(*m,id,p,n));}));});
    add(0x0FACAB19u,[io,submit,raw](auto &r,auto &c){auto id=c.gpr[4],p=c.gpr[5],n=c.gpr[6];if(n>0x7fffffffu){c.set_gpr(2,invalid);return;}if(n&&(!p||!r.memory().contains(p,n))){c.set_gpr(2,badptr);return;}auto *m=&r.memory();c.set_gpr(2,submit(id,[raw,m,id,p,n]{return result64(raw->write(*m,id,p,n));}));});
    add(0x71B19E77u,[io,submit,raw](auto &r,auto &c){auto w=r.guest_arg(c,4);auto id=c.gpr[4];if(!w){c.set_gpr(2,badptr);return;}auto offset=std::bit_cast<std::int64_t>(std::uint64_t(c.gpr[6])|(std::uint64_t(c.gpr[7])<<32));auto whence=*w;if(whence>2){c.set_gpr(2,invalid);return;}c.set_gpr(2,submit(id,[raw,id,offset,whence]{return raw->seek(id,offset,whence);}));});
    add(0x1B385D8Fu,[io,submit,raw](auto &,auto &c){auto id=c.gpr[4],whence=c.gpr[6];auto offset=std::bit_cast<std::int32_t>(c.gpr[5]);if(whence>2){c.set_gpr(2,invalid);return;}c.set_gpr(2,submit(id,[raw,id,offset,whence]{return raw->seek(id,offset,whence);}));});
    add(0xFF5940B6u,[io,submit,raw](auto &,auto &c){auto id=c.gpr[4];c.set_gpr(2,submit(id,[raw,id]{return result64(raw->close(id));}));});
    auto wait=[io,scheduler,consume](auto &r,auto &c,bool cb,bool poll,std::uint32_t out){auto id=c.gpr[4];auto *m=&r.memory();
        if(poll){c.set_gpr(2,consume(*m,id,out).value_or(1));return;}
        auto &jobs=io->impl_->jobs;auto i=jobs.find(id);auto serial=i==jobs.end()?0:i->second.serial;
        c.set_gpr(2,scheduler->wait_external(id,[consume,m,id,out,serial]{return consume(*m,id,out,serial);},cb));
    };
    add(0x3251EA56u,[wait](auto &r,auto &c){wait(r,c,false,true,c.gpr[5]);});
    add(0xE23EEC33u,[wait](auto &r,auto &c){wait(r,c,false,false,c.gpr[5]);});
    add(0x35DBD746u,[wait](auto &r,auto &c){wait(r,c,true,false,c.gpr[5]);});
    add(0xCB05F8D6u,[wait](auto &r,auto &c){wait(r,c,false,c.gpr[5]!=0,c.gpr[6]);});
    add(0xA12A0514u,[io,scheduler](auto &,auto &c){auto id=c.gpr[4],cb=c.gpr[5];auto &st=*io->impl_;if(!st.exists(id)){c.set_gpr(2,badfd);return;}if(cb&&!scheduler->has_callback(cb)){c.set_gpr(2,0x800201a1u);return;}auto [i,inserted]=st.async_config.try_emplace(id,DeviceIo::Impl::AsyncConfig{st.default_priority,0,0});i->second.callback=cb;i->second.argument=c.gpr[6];c.set_gpr(2,0);});
    add(0xB293727Fu,[io,scheduler,schedule](auto &,auto &c){auto id=c.gpr[4];auto p=std::bit_cast<std::int32_t>(c.gpr[5]);auto &st=*io->impl_;if(p!=-1&&(p<8||p>119)){c.set_gpr(2,0x80020193u);return;}if(id==0xffffffffu){st.default_priority=p;c.set_gpr(2,0);return;}if(!st.exists(id)){c.set_gpr(2,badfd);return;}auto &cfg=st.async_config[id];cfg.priority=p;auto job=st.jobs.find(id);if(job!=st.jobs.end()&&!job->second.ready){auto token=schedule(id,job->second.deadline,p<0?scheduler->current_priority():static_cast<std::uint32_t>(p));scheduler->cancel_event(job->second.token);job->second.token=token;}c.set_gpr(2,0);});
}

}

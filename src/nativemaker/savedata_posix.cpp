#include "psp_nativemaker/savedata.hpp"
#include "psprecomp/sha256.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
namespace psp_nativemaker {
namespace {
constexpr std::array<std::uint8_t,8> magic{'N','M','S','A','V','E','1',0};
constexpr std::size_t header=76,metadata=1284;
struct Fd{int fd=-1;explicit Fd(int f):fd(f){}~Fd(){if(fd>=0)::close(fd);}Fd(const Fd&)=delete;};
SaveStatus io_error(int e){switch(e){case ENOENT:return SaveStatus::NotFound;case ENODEV:return SaveStatus::NoDevice;case EROFS:case EACCES:case EPERM:return SaveStatus::Protected;case ENOSPC:case EDQUOT:return SaveStatus::NoSpace;case EEXIST:return SaveStatus::Exists;case ELOOP:return SaveStatus::Corrupt;default:return SaveStatus::Io;}}
std::string name(const SaveKey&k){auto encode=[](std::string s){for(auto&c:s)if(c>='a'&&c<='z')c=char(c-'a'+'A');return std::to_string(s.size())+"_"+s;};return "g"+encode(k.game)+"_s"+encode(k.slot)+"_f"+encode(k.file)+".nmsave";}
bool read_all(int fd,std::vector<std::uint8_t>&b){std::size_t n=0;while(n<b.size()){auto r=::read(fd,b.data()+n,b.size()-n);if(r<0&&errno==EINTR)continue;if(r<=0)return false;n+=static_cast<std::size_t>(r);}std::uint8_t extra;ssize_t r;do{r=::read(fd,&extra,1);}while(r<0&&errno==EINTR);return r==0;}
SaveStatus write_all(int fd,const std::vector<std::uint8_t>&b){std::size_t n=0;while(n<b.size()){auto r=::write(fd,b.data()+n,b.size()-n);if(r<0&&errno==EINTR)continue;if(r<0)return io_error(errno);if(!r)return SaveStatus::Io;n+=static_cast<std::size_t>(r);}return ::fsync(fd)==0?SaveStatus::Ok:io_error(errno);}
class PosixSavedata final:public SavedataStore{
    Fd root_;static std::atomic<std::uint64_t> serial_;
public:
    explicit PosixSavedata(const std::filesystem::path&p):root_(::open(p.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW)){if(root_.fd<0)throw std::runtime_error("Cannot open dedicated native savedata root");}
    SaveRead load(const SaveKey&k)override{
        if(!valid_save_key(k))return {SaveStatus::Invalid,{}};
        auto n=name(k);Fd f(::openat(root_.fd,n.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));if(f.fd<0)return {io_error(errno),{}};
        struct stat st{};if(::fstat(f.fd,&st)<0)return {SaveStatus::Io,{}};if(!S_ISREG(st.st_mode)||st.st_size<static_cast<off_t>(header+metadata)||std::uint64_t(st.st_size)>header+metadata+savedata_max_bytes)return {SaveStatus::Corrupt,{}};
        std::vector<std::uint8_t>b(static_cast<std::size_t>(st.st_size));if(!read_all(f.fd,b)||!std::equal(magic.begin(),magic.end(),b.begin()))return {SaveStatus::Corrupt,{}};
        std::uint32_t len=0;for(unsigned j=0;j<4;++j)len|=std::uint32_t(b[8+j])<<(8*j);if(len!=b.size()-header-metadata)return {SaveStatus::Corrupt,{}};
        auto digest=psprecomp::sha256_bytes(b.data()+header,b.size()-header);if(!std::equal(digest.begin(),digest.end(),b.begin()+12))return {SaveStatus::Corrupt,{}};
        SaveRecord result;std::copy_n(b.begin()+header,metadata,result.metadata.begin());result.data.assign(b.begin()+header+metadata,b.end());return {SaveStatus::Ok,std::move(result)};
    }
    SaveStatus save(const SaveKey&k,const SaveRecord&r,bool overwrite)override{
        if(!valid_save_key(k)||r.data.size()>savedata_max_bytes)return SaveStatus::Invalid;
        auto previous=load(k).status;if(previous!=SaveStatus::Ok&&previous!=SaveStatus::NotFound)return previous;if(previous==SaveStatus::Ok&&!overwrite)return SaveStatus::Exists;
        auto n=name(k);std::vector<std::uint8_t>b(header+metadata+r.data.size());std::copy(magic.begin(),magic.end(),b.begin());auto len=static_cast<std::uint32_t>(r.data.size());for(unsigned j=0;j<4;++j)b[8+j]=static_cast<std::uint8_t>(len>>(8*j));std::copy(r.metadata.begin(),r.metadata.end(),b.begin()+header);std::copy(r.data.begin(),r.data.end(),b.begin()+header+metadata);auto digest=psprecomp::sha256_bytes(b.data()+header,b.size()-header);std::copy(digest.begin(),digest.end(),b.begin()+12);
        auto temp=".nmsave-tmp-"+std::to_string(::getpid())+"-"+std::to_string(++serial_);Fd f(::openat(root_.fd,temp.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600));if(f.fd<0)return io_error(errno);
        struct Cleanup{int fd;std::string name;~Cleanup(){::unlinkat(fd,name.c_str(),0);}} cleanup{root_.fd,temp};auto result=write_all(f.fd,b);if(result!=SaveStatus::Ok)return result;
        // New files use an atomic no-replace link. Existing native files are replaced only with explicit permission.
        int rc=previous==SaveStatus::NotFound?::linkat(root_.fd,temp.c_str(),root_.fd,n.c_str(),0) : ::renameat(root_.fd,temp.c_str(),root_.fd,n.c_str());
        if(rc<0)return io_error(errno);
        if(previous==SaveStatus::NotFound && ::unlinkat(root_.fd,temp.c_str(),0)<0)return io_error(errno);
        return ::fsync(root_.fd)==0?SaveStatus::Ok:io_error(errno);
    }
};
std::atomic<std::uint64_t> PosixSavedata::serial_{0};
}
std::shared_ptr<SavedataStore> make_posix_savedata_store(const std::filesystem::path&root){return std::make_shared<PosixSavedata>(root);}
}

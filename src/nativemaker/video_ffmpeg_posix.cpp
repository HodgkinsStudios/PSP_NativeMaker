#include "psp_nativemaker/video.hpp"
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <cerrno>
extern char **environ;
namespace psp_nativemaker {
VideoDecoder ffmpeg_avc_decoder(std::string executable){return [executable=std::move(executable)](std::span<const std::uint8_t> es,std::uint32_t w,std::uint32_t h,std::uint32_t max_frames)->std::optional<std::vector<VideoFrame>>{
 if(executable.empty()||executable.front()!='/'||!w||!h||w>480||h>272||!max_frames||max_frames>600||es.empty()||es.size()>64*1024*1024)return {};
 // Each PAM image is self-describing; no forced resizing or inferred dimensions.
 auto prefix="P7\nWIDTH "+std::to_string(w)+"\nHEIGHT "+std::to_string(h)+"\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n";auto frame_bytes=std::uint64_t(w)*h*4;auto limit=(frame_bytes+prefix.size())*(max_frames+1);if(limit>65*1024*1024)return {};
 auto pattern=(std::filesystem::temp_directory_path()/"nmavc-XXXXXX").string();std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);if(!mkdtemp(name.data()))return {};
 struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code ec;std::filesystem::remove_all(p,ec);}} guard{std::string(name.data())};
 auto input=(guard.p/"input.h264").string(),output=(guard.p/"output.pam").string();{std::ofstream f(input,std::ios::binary);f.write(reinterpret_cast<const char*>(es.data()),static_cast<std::streamsize>(es.size()));if(!f)return {};}
 std::vector<std::string> args{executable,"-v","error","-xerror","-nostdin","-protocol_whitelist","file","-threads","1","-filter_threads","1","-max_pixels","1048576","-f","h264","-i",input,"-map","0:v:0","-an","-frames:v",std::to_string(max_frames+1),"-pix_fmt","rgba","-c:v","pam","-f","image2pipe","-fs",std::to_string(limit),"-y",output};
 std::vector<char*> argv;for(auto&a:args)argv.push_back(a.data());argv.push_back(nullptr);posix_spawn_file_actions_t actions;if(posix_spawn_file_actions_init(&actions))return {};
 int error=posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,"/dev/null",O_WRONLY,0);if(!error)error=posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);if(!error)error=posix_spawn_file_actions_addopen(&actions,STDIN_FILENO,"/dev/null",O_RDONLY,0);pid_t pid{};if(!error)error=posix_spawn(&pid,executable.c_str(),&actions,nullptr,argv.data(),environ);posix_spawn_file_actions_destroy(&actions);if(error)return {};
 auto until=std::chrono::steady_clock::now()+std::chrono::seconds(15);int status=0;for(;;){auto result=waitpid(pid,&status,WNOHANG);if(result==pid)break;if(result<0&&errno!=EINTR)return {};if(std::chrono::steady_clock::now()>=until){kill(pid,SIGKILL);while(waitpid(pid,&status,0)<0&&errno==EINTR){}return {};}std::this_thread::sleep_for(std::chrono::milliseconds(2));}if(!WIFEXITED(status)||WEXITSTATUS(status)!=0)return {};
 std::error_code ec;auto size=std::filesystem::file_size(output,ec);auto unit=frame_bytes+prefix.size();if(ec||!size||size%unit||size/unit>max_frames)return {};
 std::ifstream f(output,std::ios::binary);std::vector<VideoFrame> result;for(std::uint64_t i=0;i<size/unit;++i){std::string head(prefix.size(),'\0');f.read(head.data(),static_cast<std::streamsize>(head.size()));if(!f||head!=prefix)return {};VideoFrame frame{w,h,std::vector<std::uint8_t>(frame_bytes)};f.read(reinterpret_cast<char*>(frame.rgba.data()),static_cast<std::streamsize>(frame_bytes));if(!f)return {};result.push_back(std::move(frame));}return result;
};}

namespace {
class PipeFrameReader final:public VideoFrameReader {
    std::filesystem::path dir_;pid_t pid_=-1;int fd_=-1;unsigned width_,height_,expected_,read_=0;bool done_=false;
    std::string prefix_;
    using Clock=std::chrono::steady_clock;
    // Read only a bounded PAM frame, with a deadline for a stalled decoder.
    // Pipe backpressure prevents it buffering a full clip in host RAM.
    bool read_exact(std::span<std::uint8_t> out,Clock::time_point end){
        while(!out.empty()){
            auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(end-Clock::now()).count();if(remaining<=0)return false;
            pollfd p{fd_,POLLIN,0};int n=::poll(&p,1,static_cast<int>(remaining));if(n<0&&errno==EINTR)continue;if(n<=0)return false;
            auto got=::read(fd_,out.data(),out.size());if(got<0&&errno==EINTR)continue;if(got<=0)return false;out=out.subspan(static_cast<std::size_t>(got));
        }return true;
    }
    void reap(bool terminate) noexcept{
        if(fd_>=0){::close(fd_);fd_=-1;}
        if(pid_>0){if(terminate)::kill(pid_,SIGKILL);int status;while(::waitpid(pid_,&status,0)<0&&errno==EINTR){}pid_=-1;}
    }
public:
    PipeFrameReader(std::filesystem::path dir,unsigned w,unsigned h,unsigned count):dir_(std::move(dir)),width_(w),height_(h),expected_(count),prefix_("P7\nWIDTH "+std::to_string(w)+"\nHEIGHT "+std::to_string(h)+"\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n"){}
    ~PipeFrameReader() override{reap(true);std::error_code ec;std::filesystem::remove_all(dir_,ec);}
    bool start(const std::string& executable,std::span<const std::uint8_t> es){
        auto input=(dir_/"input.h264").string();{std::ofstream f(input,std::ios::binary);f.write(reinterpret_cast<const char*>(es.data()),static_cast<std::streamsize>(es.size()));if(!f)return false;}
        int pipefd[2];if(::pipe(pipefd)!=0)return false;
        // Reserve descriptors >=3 in hosts with closed stdin/stdout/stderr.
        int rd=::fcntl(pipefd[0],F_DUPFD_CLOEXEC,3),wr=::fcntl(pipefd[1],F_DUPFD_CLOEXEC,3);::close(pipefd[0]);::close(pipefd[1]);
        if(rd<0||wr<0){if(rd>=0)::close(rd);if(wr>=0)::close(wr);return false;}
        fd_=rd;
        std::vector<std::string> args{executable,"-v","error","-xerror","-nostdin","-protocol_whitelist","file,pipe","-threads","1","-filter_threads","1","-max_pixels","1048576","-f","h264","-i",input,"-map","0:v:0","-an","-frames:v",std::to_string(expected_+1),"-pix_fmt","rgba","-c:v","pam","-f","image2pipe","pipe:1"};
        std::vector<char*> argv;for(auto&a:args)argv.push_back(a.data());argv.push_back(nullptr);
        posix_spawn_file_actions_t a;int err=posix_spawn_file_actions_init(&a);if(err){::close(wr);return false;}
        err=posix_spawn_file_actions_adddup2(&a,wr,STDOUT_FILENO);if(!err)err=posix_spawn_file_actions_addclose(&a,wr);if(!err)err=posix_spawn_file_actions_addclose(&a,rd);if(!err)err=posix_spawn_file_actions_addopen(&a,STDERR_FILENO,"/dev/null",O_WRONLY,0);if(!err)err=posix_spawn_file_actions_addopen(&a,STDIN_FILENO,"/dev/null",O_RDONLY,0);
        if(!err)err=posix_spawn(&pid_,executable.c_str(),&a,nullptr,argv.data(),environ);posix_spawn_file_actions_destroy(&a);::close(wr);if(err){pid_=-1;return false;}return true;
    }
    std::optional<VideoFrame> next() override{
        if(done_||pid_<0||read_>=expected_)return {};
        auto deadline=Clock::now()+std::chrono::seconds(15);std::string head(prefix_.size(),'\0');
        if(!read_exact({reinterpret_cast<std::uint8_t*>(head.data()),head.size()},deadline)||head!=prefix_){reap(true);return {};}
        VideoFrame f{width_,height_,std::vector<std::uint8_t>(std::size_t(width_)*height_*4)};
        if(!read_exact(f.rgba,deadline)){reap(true);return {};}++read_;return f;
    }
    bool finish() override{
        if(done_)return true;if(pid_<0||read_!=expected_)return false;
        // An extra frame or byte is an error; a real EOF and successful exit
        // are required before the last frame can be published.
        auto end=Clock::now()+std::chrono::seconds(15);for(;;){auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(end-Clock::now()).count();if(ms<=0){reap(true);return false;}pollfd p{fd_,POLLIN,0};int n=::poll(&p,1,static_cast<int>(ms));if(n<0&&errno==EINTR)continue;if(n<=0){reap(true);return false;}unsigned char c;auto got=::read(fd_,&c,1);if(got<0&&errno==EINTR)continue;if(got!=0){reap(true);return false;}break;}
        ::close(fd_);fd_=-1;
        for(;;){int status=0;auto p=::waitpid(pid_,&status,WNOHANG);if(p==pid_){pid_=-1;done_=WIFEXITED(status)&&WEXITSTATUS(status)==0;return done_;}if(p<0&&errno!=EINTR){pid_=-1;return false;}if(Clock::now()>=end){reap(true);return false;}std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    }
};
}
VideoStreamDecoder ffmpeg_avc_stream_decoder(std::string executable){return [executable=std::move(executable)](std::span<const std::uint8_t> es,std::uint32_t w,std::uint32_t h,std::uint32_t count)->std::unique_ptr<VideoFrameReader>{
    if(executable.empty()||executable.front()!='/'||es.empty()||es.size()>64*1024*1024||!w||!h||w>480||h>272||!count||count>8192)return {};
    auto pattern=(std::filesystem::temp_directory_path()/"nmavc-stream-XXXXXX").string();std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);if(!mkdtemp(name.data()))return {};
    auto reader=std::make_unique<PipeFrameReader>(std::string(name.data()),w,h,count);if(!reader->start(executable,es))return {};return reader;
};}
}

#pragma once
// Experimental host-only PCM sink. Stream an open-ended PCM WAV to ffplay
// over a bounded nonblocking pipe. No guest time changes or runtime dependency.
#include <array>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
extern char **environ;
namespace nm_host_tools {
class PcmPlayer {
    int fd_=-1;pid_t child_=-1;int status_=-1;bool failed_=false;
    std::uint64_t submitted_=0,dropped_=0;
    // Fixed host-only queue: 371 ms at 44.1 kHz. No guest clock adjustment.
    static constexpr std::size_t capacity_=16384;
    std::array<std::uint8_t,capacity_*4> queue_{};
    std::size_t head_=0,queued_=0,peak_=0;
    void discard_queue()noexcept{dropped_+=queued_;queued_=0;head_=0;}
    static void close_fd(int&fd)noexcept{if(fd>=0){::close(fd);fd=-1;}}
    static void check(int code,const char*what){if(code)throw std::runtime_error(std::string(what)+": errno "+std::to_string(code));}
    void reap()noexcept{if(child_<=0)return;int s=0;auto r=::waitpid(child_,&s,WNOHANG);if(r==child_){status_=s;child_=-1;if(!WIFEXITED(s)||WEXITSTATUS(s)!=0)failed_=true;}else if(r<0&&errno==ECHILD){child_=-1;failed_=true;}}
    bool send(const void*data,std::size_t bytes)noexcept{if(fd_<0)return false;ssize_t n;do{n=::write(fd_,data,bytes);}while(n<0&&errno==EINTR);if(n==static_cast<ssize_t>(bytes))return true;if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK))return false;failed_=true;close_fd(fd_);return false;}
public:
    explicit PcmPlayer(const std::filesystem::path& path){
        if(!path.is_absolute()||::access(path.c_str(),X_OK)!=0)throw std::invalid_argument("Audio player must be an absolute executable path");
        // Only this standalone host process ignores SIGPIPE. Reset it in the
        // spawned player; a dead sink must not terminate native game execution.
        struct sigaction ignore{};ignore.sa_handler=SIG_IGN;sigemptyset(&ignore.sa_mask);if(sigaction(SIGPIPE,&ignore,nullptr)<0)check(errno,"SIGPIPE setup");
        int p[2];if(::pipe(p)<0)check(errno,"PCM pipe creation");
        posix_spawn_file_actions_t actions;posix_spawnattr_t attr;bool ai=false,at=false;
        try{
            for(auto&i:p){if(i<3){int newfd=fcntl(i,F_DUPFD_CLOEXEC,3);if(newfd<0)check(errno,"PCM fd duplication");::close(i);i=newfd;}else if(fcntl(i,F_SETFD,FD_CLOEXEC)<0)check(errno,"PCM fd close-on-exec");}
            if(fcntl(p[1],F_SETFL,O_NONBLOCK)<0)check(errno,"PCM nonblocking pipe");
            if(fpathconf(p[1],_PC_PIPE_BUF)<512)throw std::runtime_error("Insufficient atomic PCM pipe capacity");
            check(posix_spawn_file_actions_init(&actions),"PCM spawn actions");ai=true;
            check(posix_spawn_file_actions_adddup2(&actions,p[0],STDIN_FILENO),"PCM stdin");
            check(posix_spawn_file_actions_addclose(&actions,p[0]),"PCM read close");check(posix_spawn_file_actions_addclose(&actions,p[1]),"PCM write close");
            check(posix_spawnattr_init(&attr),"PCM spawn attributes");at=true;sigset_t defaults;sigemptyset(&defaults);sigaddset(&defaults,SIGPIPE);
            check(posix_spawnattr_setsigdefault(&attr,&defaults),"PCM child signal defaults");check(posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSIGDEF),"PCM child signal flags");
            std::array<std::string,9> args={path.string(),"-nodisp","-autoexit","-loglevel","error","-f","wav","-i","pipe:0"};
            std::array<char*,10> argv{};for(unsigned i=0;i<9;++i)argv[i]=args[i].data();
            check(posix_spawn(&child_,path.c_str(),&actions,&attr,argv.data(),environ),"PCM player launch");
            posix_spawnattr_destroy(&attr);at=false;posix_spawn_file_actions_destroy(&actions);ai=false;
            close_fd(p[0]);fd_=p[1];p[1]=-1;
            // Unknown length RIFF/data sentinel for a streaming WAV. This
            // carries the format itself rather than relying on ffplay's
            // version-dependent raw PCM channel-layout option names.
            const std::array<std::uint8_t,44> header={'R','I','F','F',255,255,255,255,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,0x44,0xac,0,0,0x10,0xb1,2,0,4,0,16,0,'d','a','t','a',255,255,255,255};
            if(!send(header.data(),header.size()))throw std::runtime_error("PCM stream header failed");
        }catch(...){if(ai)posix_spawn_file_actions_destroy(&actions);if(at)posix_spawnattr_destroy(&attr);close_fd(p[0]);close_fd(p[1]);finish();throw;}
    }
    PcmPlayer(const PcmPlayer&)=delete;PcmPlayer& operator=(const PcmPlayer&)=delete;
    ~PcmPlayer(){finish();}
    bool running()noexcept{reap();return child_>0;}
    // Keep the GUI and guest scheduler nonblocking. The pipe writes are no
    // larger than POSIX PIPE_BUF, so a successful write commits whole frames.
    void pump()noexcept{
        reap();if(child_<=0||fd_<0){if(queued_){failed_=true;discard_queue();}return;}
        while(queued_){
            const auto n=std::min({std::size_t(128),queued_,capacity_-head_});
            if(!send(queue_.data()+head_*4,n*4)){if(fd_<0){discard_queue();}break;}
            head_=(head_+n)%capacity_;queued_-=n;submitted_+=n;
        }
    }
    void push(const std::int16_t* pcm,std::uint32_t frames)noexcept{
        pump();if(child_<=0||fd_<0){failed_=true;dropped_+=frames;return;}
        for(std::uint32_t i=0;i<frames;){
            if(queued_==capacity_){pump();if(fd_<0||child_<=0||queued_==capacity_){dropped_+=frames-i;break;}}
            const auto tail=(head_+queued_)%capacity_;
            const auto n=std::min({std::size_t(frames-i),capacity_-queued_,capacity_-tail});
            for(std::size_t j=0;j<n*2;++j){auto v=static_cast<std::uint16_t>(pcm[std::size_t(i)*2+j]);queue_[tail*4+2*j]=v&255;queue_[tail*4+2*j+1]=v>>8;}
            queued_+=n;peak_=std::max(peak_,queued_);i+=static_cast<std::uint32_t>(n);pump();
            if(fd_<0||child_<=0){dropped_+=frames-i;break;}
        }
    }
    void finish(bool drain=true)noexcept{
        if(drain){const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(2500);
            while(queued_&&fd_>=0&&std::chrono::steady_clock::now()<until){pump();if(queued_&&fd_>=0){pollfd p{fd_,POLLOUT,0};::poll(&p,1,20);}}
        }
        // A timed-out normal drain is a failed sink, even if the child exits zero.
        if(drain && queued_) failed_=true;
        discard_queue();close_fd(fd_);if(child_<=0)return;
        // Give the player time to consume its own bounded internal queue at
        // normal exit. Interactive window close remains a shorter abort.
        for(int i=0;i<(drain?300:25)&&child_>0;++i){reap();if(child_>0)std::this_thread::sleep_for(std::chrono::milliseconds(20));}
        if(child_>0){failed_=true;::kill(child_,SIGTERM);for(int i=0;i<25&&child_>0;++i){reap();if(child_>0)std::this_thread::sleep_for(std::chrono::milliseconds(20));}}
        if(child_>0){::kill(child_,SIGKILL);int s;pid_t r;do{r=::waitpid(child_,&s,0);}while(r<0&&errno==EINTR);if(r==child_)status_=s;child_=-1;}
        if(status_>=0&&(!WIFEXITED(status_)||WEXITSTATUS(status_)!=0))failed_=true;
    }
    std::size_t queued()const noexcept{return queued_;}std::size_t peak_queued()const noexcept{return peak_;}
    bool failed()const noexcept{return failed_;}std::uint64_t submitted()const noexcept{return submitted_;}std::uint64_t dropped()const noexcept{return dropped_;}
};
}

#include "psp_nativemaker/atrac.hpp"
#include <bit>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <fcntl.h>
extern char **environ;
namespace psp_nativemaker {
AtracDecoder ffmpeg_atrac_decoder(std::string executable){
    // Host explicitly supplies a trusted executable; guest data never forms a command.
    return [executable=std::move(executable)](std::span<const std::uint8_t>b,const AtracTrack&t)->std::optional<std::vector<std::int16_t>>{
        if(executable.empty()||executable.front()!='/')return {};
        auto pattern=(std::filesystem::temp_directory_path()/"nmatrac-XXXXXX").string();
        std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);if(!mkdtemp(name.data()))return {};
        struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code ec;std::filesystem::remove_all(p,ec);}} guard{std::string(name.data())};
        auto input=(guard.p/"input.wav").string(),output=(guard.p/"output.pcm").string();
        {std::ofstream f(input,std::ios::binary);f.write(reinterpret_cast<const char*>(b.data()),static_cast<std::streamsize>(b.size()));if(!f)return {};}
        const auto expected=std::uint64_t(t.data_size/t.bytes_per_frame)*t.samples_per_frame*4;
        if(expected>64*1024*1024)return {};
        // Fixed format, no network protocols, no shell, capped output and wall time.
        std::vector<std::string> args{executable,"-v","error","-xerror","-nostdin","-protocol_whitelist","file","-threads","1","-filter_threads","1","-f","wav","-i",input,"-map","0:a:0","-af","asetpts=N/SR/TB","-ac","2","-ar","44100","-f","s16le","-fs",std::to_string(expected),"-y",output};
        std::vector<char*> argv;for(auto &a:args)argv.push_back(a.data());argv.push_back(nullptr);
        posix_spawn_file_actions_t actions;if(posix_spawn_file_actions_init(&actions))return {};
        int error=posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,"/dev/null",O_WRONLY,0);
        if(!error)error=posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,"/dev/null",O_WRONLY,0);
        if(!error)error=posix_spawn_file_actions_addopen(&actions,STDIN_FILENO,"/dev/null",O_RDONLY,0);
        pid_t pid{};if(!error)error=posix_spawn(&pid,executable.c_str(),&actions,nullptr,argv.data(),environ);posix_spawn_file_actions_destroy(&actions);if(error)return {};
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(15);int status=0;
        for(;;){auto result=waitpid(pid,&status,WNOHANG);if(result==pid)break;if(result<0&&errno!=EINTR)return {};if(std::chrono::steady_clock::now()>=until){kill(pid,SIGKILL);while(waitpid(pid,&status,0)<0&&errno==EINTR){}return {};}std::this_thread::sleep_for(std::chrono::milliseconds(2));}
        if(!WIFEXITED(status)||WEXITSTATUS(status)!=0)return {};
        std::error_code ec;auto size=std::filesystem::file_size(output,ec);if(ec||size!=expected)return {};
        std::ifstream f(output,std::ios::binary);std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));f.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(size));if(!f)return {};
        std::vector<std::int16_t> result(bytes.size()/2);for(std::size_t i=0;i<result.size();++i){auto word=static_cast<std::uint16_t>(std::uint16_t(bytes[2*i])|(std::uint16_t(bytes[2*i+1])<<8));result[i]=std::bit_cast<std::int16_t>(word);}return result;
    };
}
}

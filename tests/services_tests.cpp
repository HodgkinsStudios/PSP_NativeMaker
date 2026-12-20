#include "psp_nativemaker/partition.hpp"
#include "psp_nativemaker/sync.hpp"
#include "psp_nativemaker/io.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <chrono>
#include <sstream>
#include <map>
#ifdef PSP_NATIVEMAKER_POSIX_IO
#include <sys/statvfs.h>
#endif
using namespace psp_nativemaker;
void check(bool b,const char *s){if(!b)throw std::runtime_error(s);}
int main(){try{
    psprecomp::Runtime a,b;auto p=install_user_partition(a,0x08810000,0x08820000);auto s=install_sync_objects(a),t=install_sync_objects(b);
    auto other_partition=install_user_partition(b,0x08810000,0x08820000);
    auto version_call=[](psprecomp::Runtime &r,std::uint32_t nid,std::uint32_t value=0){auto &c=r.cpu();c.set_gpr(4,value);r.invoke_import("SysMemUserForUser",nid,c);return c.gpr[2];};
    check(!p->compiled_sdk_version()&&!p->compiler_version()&&version_call(a,0xFC114573)==0,"unset toolchain metadata");
    for(auto [nid,value]:std::array<std::pair<std::uint32_t,std::uint32_t>,4>{{{0x7591C7DBu,0x03060010u},{0x342061E5u,0x03070001u},{0x315AD3A0u,0x03090002u},{0x315AD3A0u,0x12345678u}}}){
        check(version_call(a,nid,value)==0&&p->compiled_sdk_version()==value&&version_call(a,0xFC114573)==value,"SDK setter and guest getter roundtrip");
    }
    check(version_call(a,0xF77D77CB,0x04030102)==0&&p->compiler_version()==0x04030102&&version_call(a,0xFC114573)==0x12345678,"compiler metadata independent of SDK");
    check(version_call(b,0xFC114573)==0&&!other_partition->compiled_sdk_version()&&!other_partition->compiler_version(),"metadata isolated by runtime");
    check(version_call(a,0x315AD3A0,0)==0&&p->compiled_sdk_version().has_value()&&version_call(a,0xFC114573)==0,"explicit zero recorded");
    auto block=*p->allocate(256,Allocation::Low);auto sem=s->create_sema(0,1,3),ev=s->create_event(0,5);
    check(block!=sem&&sem!=ev&&ev!=block,"UID domains");check(t->poll(sem,1)==0x80020199,"runtime isolation");
    check(s->poll(sem,1)==0&&s->poll(sem,1)==0x800201ad,"semaphore depletion");check(s->signal(sem,3)==0&&s->signal(sem,1)==0x800201ae,"semaphore overflow atomic");check(s->poll(sem,3)==0,"semaphore preserved after overflow");check(s->poll(sem,0)==0x800201bd&&s->signal(sem,-1)==0x800201bd,"invalid semaphore count");
    check(s->delete_sema(sem)==0&&s->signal(sem,1)==0x80020199,"semaphore lifetime");check(s->create_sema(0,3,2)==0x800201bd,"invalid initial count");
    std::uint32_t observed=0;check(s->poll_event(ev,3,0,observed)==0x800201af&&observed==5,"AND condition miss");check(s->poll_event(ev,3,0x21,observed)==0&&observed==5,"OR clear matched mask");check(s->poll_event(ev,4,0,observed)==0&&observed==4,"remaining bits");check(s->set_event(ev,8)==0&&s->clear_event(ev,8)==0,"event set and keep mask");check(s->poll_event(ev,8,0x10,observed)==0&&observed==8,"clear all");check(s->poll_event(ev,8,0,observed)==0x800201af&&observed==0,"cleared bits");check(s->poll_event(ev,1,0x30,observed)==0x80020195,"invalid mode");check(s->delete_event(ev)==0&&s->set_event(ev,1)==0x8002019a,"event lifetime");
    auto &c=a.cpu();auto &m=a.memory();constexpr std::uint32_t path=0x08801000,buf=0x08802000,sp=0x08803000;
    m.copy_in(path,std::array<std::uint8_t,2>{'s',0});c.set_gpr(4,path);c.set_gpr(5,0);c.set_gpr(6,1);c.set_gpr(7,2);c.set_gpr(29,sp);m.store32(sp+16,0);a.invoke_import("ThreadManForUser",0xD6DA4BA1,c);auto uid=c.gpr[2];check(uid<0x80000000&&uid!=block&&uid!=sem,"HLE sema create");c.set_gpr(4,uid);c.set_gpr(5,1);a.invoke_import("ThreadManForUser",0x58B1F937,c);check(c.gpr[2]==0,"HLE poll");check(!a.has_hle("ThreadManForUser",0x4E3A1105)&&!a.has_hle("ThreadManForUser",0x402FCF22),"blocking calls not silently bound");
#ifdef PSP_NATIVEMAKER_POSIX_IO
    namespace fs=std::filesystem;auto root=fs::temp_directory_path()/("nm-services-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup{fs::path p;~Cleanup(){std::error_code ec;fs::remove_all(p,ec);}} cleanup{root};fs::create_directories(root/"Disc"/"PSP_GAME");fs::create_directories(root/"Save");std::ofstream(root/"Disc"/"PSP_GAME"/"Data.BIN",std::ios::binary)<<"abcdef";std::ofstream(root/"private")<<"outside";fs::create_symlink(root/"private",root/"Disc"/"link");fs::create_directory_symlink(root,root/"Disc"/"escape");
    auto io=install_device_io(a),other=install_device_io(b);io->mount("disc0",root/"Disc");io->mount("ms0",root/"Save",true);other->mount("disc0",root/"Disc");
    auto ctl=[&](unsigned command,unsigned input=0,unsigned insize=0,unsigned output=0x08802000,unsigned outsize=4){return io->devctl(m,"ms0:",command,input,insize,output,outsize);};
    check(ctl(0x02025801)==0&&m.load32(buf)==4,"inserted driver");check(ctl(0x02025806)==0&&m.load32(buf)==1,"inserted state");check(ctl(0x02425823)==0&&m.load32(buf)==1,"FAT availability");check(ctl(0x02425824)==0&&m.load32(buf)==0,"writable mount");
    m.store32(buf,0x11223344);check(ctl(0x02425856)==0x80000004&&m.load32(buf)==0x11223344,"unknown control not fake success");check(ctl(0x02025806,0,0,buf,3)==0x80220081&&m.load32(buf)==0x11223344,"invalid length no write");
    m.store32(buf+32,buf+64);check(ctl(0x02425818,buf+32,4,0,0)==0,"real capacity query");struct statvfs disk{};check(::statvfs((root/"Save").c_str(),&disk)==0,"reference capacity");auto expected=static_cast<unsigned>(std::min<std::uint64_t>(0xffffffffu,std::uint64_t(disk.f_blocks)*(disk.f_frsize?disk.f_frsize:disk.f_bsize)/32768));check(m.load32(buf+64)==expected&&m.load32(buf+68)<=expected&&m.load32(buf+76)==512&&m.load32(buf+80)==64,"capacity geometry and real blocks");m.store32(buf+32,(buf+32)|0x40000000);check(ctl(0x02425818,buf+32,4,0,0)==0x80220081,"capacity pointer alias rejected");
    io->set_available("ms0",false);check(ctl(0x02025801)==0&&m.load32(buf)==1&&ctl(0x02025806)==0&&m.load32(buf)==2&&ctl(0x02425823)==0&&m.load32(buf)==0,"ejected state");check(ctl(0x02425824)==0x80010013,"ejected protection query fails");io->set_available("ms0",true);
    other->mount("ms0",root/"Disc");check(other->devctl(b.memory(),"fatms0:",0x02425824,0,0,buf,4)==0&&b.memory().load32(buf)==1,"read-only mounted device");
    const std::string dev="ms0:";for(unsigned j=0;j<=dev.size();++j)m.store8(path+j,dev.c_str()[j]);c.set_gpr(4,path);c.set_gpr(5,0x02025806);c.set_gpr(6,0);c.set_gpr(7,0);c.set_gpr(29,sp);m.store32(sp+16,buf);m.store32(sp+20,4);a.invoke_import("IoFileMgrForUser",0x54f5fb11,c);check(c.gpr[2]==0&&m.load32(buf)==1,"o32 devctl ABI");
    for(auto [nid,fd]:std::array<std::pair<unsigned,unsigned>,3>{{{0x172D316E,0},{0xA6BAB2E9,1},{0xF78BA90A,2}}}){a.invoke_import("StdioForUser",nid,c);check(c.gpr[2]==fd,"standard stream handle");}
    io->set_stdin(std::array<std::uint8_t,4>{'a',0,'b','c'});check(io->read(m,0,0,2)==0x800200d3&&io->read(m,0,buf,3)==3&&m.load8(buf+1)==0&&m.load8(buf+2)=='b',"stdin binary and invalid pointer atomic");check(io->read(m,0,buf+3,5)==1&&io->read(m,0,buf,1)==0,"stdin short read EOF");check(io->write(m,1,buf,4)==4&&io->write(m,2,buf+2,2)==2&&other->take_output(1).empty(),"stdio per-instance output");check(io->take_output(1)==std::vector<std::uint8_t>({'a',0,'b','c'})&&io->take_output(1).empty()&&io->take_output(2)==std::vector<std::uint8_t>({'b','c'}),"stdout stderr drain");
    check(io->read(m,1,buf,1)==0x80010009&&io->write(m,0,buf,1)==0x80010009&&io->seek(1,0,0)==0xffffffff80010009ull,"direction and seek rejection");
    check(io->write(m,1,0x09000000,1024*1024)==1024*1024&&io->write(m,1,buf,1)==0x8001001c&&io->take_output(1).size()==1024*1024,"bounded output");check(io->close(2)==0&&io->write(m,2,buf,1)==0x80010009&&io->close(2)==0x80010009,"closed stream lifetime");
    const std::string filename="DISC0:/psp_game/data.bin";for(std::size_t i=0;i<=filename.size();++i)m.store8(path+static_cast<std::uint32_t>(i),static_cast<std::uint8_t>(filename.c_str()[i]));
    c.set_gpr(4,path);c.set_gpr(5,1);c.set_gpr(6,0);a.invoke_import("IoFileMgrForUser",0x109F50BC,c);auto fd=c.gpr[2];check(fd==3,"open HLE casefold descriptor");check(other->close(fd)==0x80010009,"fd isolation");
    c.set_gpr(4,fd);c.set_gpr(5,buf);c.set_gpr(6,3);a.invoke_import("IoFileMgrForUser",0x6A638D83,c);check(c.gpr[2]==3&&m.load8(buf)=='a'&&m.load8(buf+2)=='c',"read HLE");
    check(io->read(m,fd,0,1)==0x800200d3,"invalid buffer no position mutation");
    c.set_gpr(4,fd);c.set_gpr(6,0xfffffffe);c.set_gpr(7,0xffffffff);c.set_gpr(29,sp);m.store32(sp+16,2);a.invoke_import("IoFileMgrForUser",0x27EB27B8,c);check(c.gpr[2]==4&&c.gpr[3]==0,"signed 64-bit o32 seek");check(io->read(m,fd,buf,9)==2&&m.load8(buf)=='e'&&m.load8(buf+1)=='f'&&io->read(m,fd,buf,1)==0,"short read and EOF");
    check(io->write(m,fd,buf,1)==0x80010009,"read handle write denied");check(io->close(fd)==0&&io->close(fd)==0x80010009,"close lifetime");check(io->open(filename,2,0)==0x8001001e,"read-only mount");check(io->open("disc0:/../private",1,0)==0x8001000d,"parent traversal denied");check(io->open("disc0:/link",1,0)==0x8001000d,"file symlink denied");check(io->open("disc0:/escape/private",1,0)>=0x80000000,"directory symlink denied");check(io->open("host0:/private",1,0)==0x80010013,"unknown device");
    check(io->mkdir("ms0:/SaveData",0777)==0&&io->mkdir("ms0:/savedata",0777)==0x80010011,"mkdir casefold");auto out=io->open("ms0:/savedata/out",0x603,0666);check(out<0x80000000,"create writable file");check(io->write(m,out,buf,2)==2&&io->seek(out,0,0)==0&&io->read(m,out,buf+8,2)==2&&m.load8(buf+8)=='e',"read write roundtrip");check(io->seek(out,0x100000005ll,0)==0x100000005ull,"large offset");check(io->close(out)==0,"close output");check(io->open("ms0:/savedata/out",0xa02,0666)==0x80010011,"exclusive create");out=io->open("ms0:/savedata/out",0x102,0666);check(out<0x80000000&&io->seek(out,0,0)==0&&io->write(m,out,buf,2)==2&&io->close(out)==0&&fs::file_size(root/"Save"/"SaveData"/"out")==4,"append despite seek");check(!a.has_hle("IoFileMgrForUser",0x89AA9906),"async not stubbed");
    // Real mount-confined filesystem mutation, never an overwrite or recursive deletion.
    check(io->mkdir("ms0:/mutation",0777)==0,"mutation directory");
    std::ofstream(root/"Save"/"mutation"/"first")<<"first";
    std::ofstream(root/"Save"/"mutation"/"other")<<"other";
    fs::create_symlink(root/"private",root/"Save"/"mutation"/"link");
    fs::create_directory_symlink(root,root/"Save"/"escape");
    check(io->rename("ms0:/mutation/first","other")==0x80010011,"rename no overwrite");
    check(io->rename("ms0:/mutation/first","first")==0x80010011,"rename same name");
    check(io->rename("ms0:/mutation/first","ms0:/mutation/o?her")==0x80010016,"rename wildcards rejected");
    check(io->rename("ms0:/mutation/first","disc0:/new")==0x80020322,"rename across devices rejected");
    check(io->rename("ms0:/mutation/first","ms0:/savedata/new")==0x80010016,"rename different parent rejected");
    check(io->rename("ms0:/mutation/link","renamed")==0x8001000d&&io->remove("ms0:/mutation/link")==0x8001000d,"symlink mutation rejected");
    check(io->remove("ms0:/escape/private")>=0x80000000&&fs::exists(root/"private"),"parent symlink stays confined");
    check(io->remove("disc0:/PSP_GAME/Data.BIN")==0x8001001e,"disc removal rejected");
    check(io->rmdir("ms0:/mutation")==0x8001005a&&io->remove("ms0:/mutation")==0x80010015,"nonempty dir preserved");
    const auto path_arg=[&](unsigned address,std::string_view value){for(unsigned i=0;i<value.size();++i)m.store8(address+i,value[i]);m.store8(address+value.size(),0);};
    path_arg(path,"ms0:/MUTATION/FIRST");path_arg(path+512,"ms0:/mutation/new");c.set_gpr(4,path);c.set_gpr(5,path+512);a.invoke_import("IoFileMgrForUser",0x779103A0,c);
#ifdef __linux__
    check(c.gpr[2]==0&&!fs::exists(root/"Save"/"mutation"/"first"),"rename HLE moves actual file");
    {std::ifstream moved(root/"Save"/"mutation"/"new");std::string data;moved>>data;check(data=="first","renamed bytes preserved");}
    path_arg(path,"ms0:/mutation/new");c.set_gpr(4,path);a.invoke_import("IoFileMgrForUser",0xF27A9C51,c);check(c.gpr[2]==0&&!fs::exists(root/"Save"/"mutation"/"new"),"remove HLE deletes actual file");
#endif
    check(io->remove("ms0:/mutation/missing")==0x80010002&&io->rmdir("ms0:/mutation/other")==0x80010014,"mutation missing and wrong type");
    check(io->mkdir("ms0:/empty",0777)==0,"empty directory");path_arg(path,"ms0:/empty");c.set_gpr(4,path);a.invoke_import("IoFileMgrForUser",0x1117C65F,c);check(c.gpr[2]==0&&!fs::exists(root/"Save"/"empty"),"rmdir HLE");
    io->set_available("ms0",false);check(io->remove("ms0:/mutation/other")==0x80010013,"ejected mutation");io->set_available("ms0",true);
    // SceIoStat must describe actual files and leave private words alone.
    for(unsigned j=0;j<88;j+=4)m.store32(buf+j,0xdeadbeef);
    check(io->getstat(m,"ms0:/savedata/OUT",buf)==0&&m.load32(buf)==(0x2000|0777)&&m.load32(buf+4)==0x20&&m.load32(buf+8)==4&&m.load32(buf+12)==0,"FAT file stat");
    check(m.load16(buf+16)>=1970&&m.load16(buf+18)>=1&&m.load16(buf+18)<=12,"stat date layout");
    for(unsigned j=64;j<88;j+=4)check(m.load32(buf+j)==0xdeadbeef,"FAT private fields preserved");
    check(io->getstat(m,"ms0:/savedata",buf)==0&&m.load32(buf)==(0x1000|0777)&&m.load32(buf+4)==0x10&&m.load32(buf+8)==0,"directory stat");
    fs::permissions(root/"Save"/"SaveData"/"out",fs::perms::owner_read,fs::perm_options::replace);
    check(io->getstat(m,"ms0:/savedata/out",buf)==0&&m.load32(buf)==(0x2000|0555)&&m.load32(buf+4)==0x21,"read-only FAT stat");
    m.store32(buf,0xdeadbeef);
    check(io->getstat(m,"ms0:/missing",buf)==0x80010002&&io->getstat(m,"ms0:/",buf)==0x80010016&&io->getstat(m,"disc0:/link",buf)==0x8001000d&&io->getstat(m,"disc0:/../private",buf)==0x8001000d&&io->getstat(m,"ms0:/savedata",buf+1)==0x800200d3&&m.load32(buf)==0xdeadbeef,"stat error paths preserve output");
    io->set_available("ms0",false);check(io->getstat(m,"ms0:/savedata",buf)==0x80010013&&m.load32(buf)==0xdeadbeef,"ejected stat");io->set_available("ms0",true);
    for(unsigned j=0;j<=filename.size();++j)m.store8(path+j,filename.c_str()[j]);c.set_gpr(4,path);c.set_gpr(5,buf);a.invoke_import("IoFileMgrForUser",0xACE946E8,c);check(c.gpr[2]==0&&m.load32(buf+8)==6,"HLE stat ABI");
    // PSP descriptors and kernel object UIDs are separate namespaces.
    std::vector<std::uint32_t> fds;for(unsigned j=3;j<64;++j){auto x=io->open(filename,1,0);check(x==j,"bounded fd table");fds.push_back(x);}check(io->open(filename,1,0)==0x80010018,"fd exhaustion");for(auto x:fds)check(io->close(x)==0,"close fd table");
    auto dir=io->dopen("disc0:/PSP_GAME");check(dir>=0x100&&dir<0x80000000&&dir!=uid&&dir!=block,"directory UID");m.store32(buf+64,0xdeadbeef);m.store32(buf+344,0x12345678);check(io->dread(m,dir,0)==0x800200d3,"invalid dirent no advance");check(io->dread(m,dir,buf)==1&&m.read_c_string(buf+88)=="Data.BIN"&&m.load32(buf+8)==6&&m.load32(buf+64)==0xdeadbeef&&m.load32(buf+344)==0x12345678,"dirent layout and untouched private");check(io->dread(m,dir,buf)==0&&m.load8(buf+88)==0,"dir EOF");check(io->dclose(dir)==0&&io->dread(m,dir,buf)==0x80020323,"dir close");dir=io->dopen("disc0:/");check(io->dread(m,dir,buf)==1&&m.read_c_string(buf+88)=="PSP_GAME"&&io->dread(m,dir,buf)==0,"root listing excludes symlinks");check(io->dclose(dir)==0,"root close");
    // Explicit virtual UMD mapping from actual files, not original ISO sectors.
    {std::ofstream f(root/"Disc"/"PSP_GAME"/"Large.BIN",std::ios::binary);for(unsigned j=0;j<2050;++j)f.put(static_cast<char>(j%251));}
    io->mount_disc_tree("umdtest",root/"Disc");other->mount_disc_tree("umdtest",root/"Disc");
    dir=io->dopen("UMDTEST:/psp_game");m.store32(buf+68,0xaabbccdd);m.store32(buf+344,0x12345678);
    check(io->dread(m,dir,buf)==1&&m.read_c_string(buf+88)=="DATA.BIN"&&m.load32(buf+4)==0x20&&m.load32(buf+64)==0x100&&m.load32(buf+68)==0xaabbccdd&&m.load32(buf+344)==0x12345678,"explicit UMD dirent sector and preserved private fields");
    check(io->dread(m,dir,buf)==1&&m.read_c_string(buf+88)=="LARGE.BIN"&&m.load32(buf+64)==0x101,"deterministic consecutive sector extents");auto lbn=m.load32(buf+64);check(io->dclose(dir)==0,"sector directory close");
    auto named=io->open("umdtest:/PSP_GAME/DATA.BIN",1,0);check(named<64&&io->read(m,named,buf,6)==6&&m.load8(buf)=='a'&&io->close(named)==0,"uppercase UMD lookup reads original host file");
    auto hinted=io->open("UMDTEST:/psp_game/data.bin",0x02000001,0);check(hinted<64&&io->read(m,hinted,buf,6)==6&&m.load8(buf)=='a'&&m.load8(buf+5)=='f'&&io->write(m,hinted,buf,1)==0x80010009&&io->close(hinted)==0,"scoped disc read hint transfers actual bytes");
    check(io->open("umdtest:/psp_game/data.bin",0x02000003,0)==0x80010016&&io->open("umdtest:/psp_game/data.bin",0x04000001,0)==0x80010016&&io->open("ms0:/savedata/out",0x02000001,0)==0x80010016&&io->open(filename,0x02000001,0)==0x80010016,"hint cannot broaden other access");
    // Case variants must remain independently accessible, even with different contents.
    fs::create_directories(root/"Ambiguous"/"Folder");fs::create_directories(root/"Ambiguous"/"FOLDER");
    std::ofstream(root/"Ambiguous"/"file")<<"x";std::ofstream(root/"Ambiguous"/"FILE")<<"y";
    std::ofstream(root/"Ambiguous"/"Folder"/"child")<<"z";std::ofstream(root/"Ambiguous"/"FOLDER"/"child")<<"w";
    io->mount_disc_tree("ambig",root/"Ambiguous");
    dir=io->dopen("ambig:/");std::map<std::string,unsigned> variants;
    while(io->dread(m,dir,buf)==1)variants.emplace(m.read_c_string(buf+88),m.load32(buf+64));
    check(io->dclose(dir)==0&&variants.size()==4&&variants.contains("FILE")&&variants.contains("file")&&variants.contains("FOLDER")&&variants.contains("Folder"),"case variants retain exact listing names");
    check(variants.at("FILE")!=variants.at("file"),"case variants have separate extents");
    for(auto [name,byte]:std::array<std::pair<const char*,char>,4>{{{"FILE",'y'},{"file",'x'},{"FOLDER/child",'w'},{"Folder/child",'z'}}}){
        auto f=io->open(std::string("ambig:/")+name,1,0);check(f<64&&io->read(m,f,buf,1)==1&&m.load8(buf)==byte&&io->close(f)==0,"exact case selects correct content");
    }
    check(io->open("ambig:/FiLe",1,0)==0x80010016&&io->dopen("ambig:/FoLdEr")==0x80010016,"ambiguous folded paths rejected");
    for(auto [name,byte]:std::array<std::pair<const char*,char>,2>{{{"FILE",'y'},{"file",'x'}}}){
        std::ostringstream raw_name;raw_name<<"ambig:/sce_lbn0x"<<std::hex<<variants.at(name)<<"_size0x1";
        auto f=io->open(raw_name.str(),1,0);check(f<64&&io->read(m,f,buf,1)==1&&m.load8(buf)==byte&&io->close(f)==0,"case variant raw extent content");
    }
    fs::create_directories(root/"Mapped");std::ofstream(root/"Mapped"/"test.bin")<<"abc";std::ofstream(root/"Mapped"/"other.bin")<<"xyz";
    auto manifest=root/"Mapped"/".nativemaker-iso-layout.tsv";
    auto write_layout=[&](const char *data){std::ofstream(manifest)<<"NATIVEMAKER_ISO_EXTENTS_V1\n"<<data;};
    write_layout("900\t3\ttest.bin\n500\t3\tother.bin\n");io->mount_disc_tree("mapped",root/"Mapped");
    dir=io->dopen("mapped:/");check(io->dread(m,dir,buf)==1&&m.read_c_string(buf+88)=="OTHER.BIN"&&m.load32(buf+64)==500&&io->dread(m,dir,buf)==1&&m.read_c_string(buf+88)=="TEST.BIN"&&m.load32(buf+64)==900&&io->dread(m,dir,buf)==0&&io->dclose(dir)==0,"original LBNs and hidden metadata");
    check(io->open("mapped:/.nativemaker-iso-layout.tsv",1,0)==0x80010002,"host layout metadata inaccessible");
    for(unsigned j=64;j<88;j+=4)m.store32(buf+j,0xdeadbeef);
    check(io->getstat(m,"mapped:/TEST.BIN",buf)==0&&m.load32(buf)==(0x2000|0555)&&m.load32(buf+4)==0x20&&m.load32(buf+8)==3&&m.load32(buf+64)==900&&m.load32(buf+68)==0xdeadbeef,"UMD stat original LBN and private fields");
    check(io->getstat(m,"mapped:/sce_lbn0x384_size0x4",buf)==0&&m.load32(buf+8)==4&&m.load32(buf+64)==900,"raw extent stat");
    check(io->getstat(m,"mapped:/.nativemaker-iso-layout.tsv",buf)==0x80010002&&io->getstat(m,"mapped:/sce_lbn0x384_size0x801",buf)==0x80010016&&m.load32(buf+8)==4,"stat metadata hiding and bounded raw ranges");
    auto mapped=io->open("mapped:/sce_lbn0x384_size0x3",1,0);check(mapped<64&&io->read(m,mapped,buf,3)==3&&m.load8(buf)=='a'&&io->close(mapped)==0,"original raw LBN resolves actual file");
    auto raw_module=io->read_file("mapped:/sce_lbn0x384_size0x4");check(raw_module&&*raw_module==std::vector<std::uint8_t>({'a','b','c',0})&&!io->read_file("mapped:/sce_lbn0x384_size0x4",3),"raw module source and bounded padding");
    for(auto invalid_map:{"900\t3\ttest.bin\n","900\t4\ttest.bin\n500\t3\tother.bin\n","900\t3\ttest.bin\n900\t3\tother.bin\n","900\t3\t../private\n500\t3\tother.bin\n"}){
        write_layout(invalid_map);bool rejected=false;try{io->mount_disc_tree("badmap",root/"Mapped");}catch(const std::runtime_error&){rejected=true;}check(rejected&&io->dopen("badmap:/")==0x80010013,"malformed layout rejected atomically");
    }
    auto raw_path=[](unsigned sector,unsigned size){std::ostringstream s;s<<"umdtest:/sce_lbn0x"<<std::hex<<sector<<"_size0x"<<size;return s.str();};
    auto raw=io->open(raw_path(lbn+1,2048),1,0);check(raw<64,"interior sector open");check(io->read(m,raw,buf,4)==4&&m.load8(buf)==2048%251&&m.load8(buf+1)==2049%251&&m.load16(buf+2)==0,"file bytes and zero sector padding");check(io->seek(raw,-2,2)==2046&&io->read(m,raw,buf,4)==2&&m.load16(buf)==0&&io->read(m,raw,buf,1)==0,"bounded sector view EOF");check(io->seek(raw,-1,0)==0xffffffff80010016ull&&io->write(m,raw,buf,1)==0x80010009,"negative seek and raw write denied");check(io->close(raw)==0,"raw close");
    check(io->open(raw_path(lbn+1,2049),1,0)==0x80010016&&io->open(raw_path(lbn,1),2,0)==0x8001001e&&io->open("umdtest:/sce_lbn0x100_size0xZ",1,0)==0x80010016&&io->open("disc0:/sce_lbn100_size6",1,0)==0x80010002,"reject invalid/unmapped raw access");
    dir=other->dopen("umdtest:/PSP_GAME");check(other->dread(b.memory(),dir,buf)==1&&b.memory().load32(buf+64)==0x100&&other->dread(b.memory(),dir,buf)==1&&b.memory().load32(buf+64)==lbn,"independent deterministic map");check(other->dclose(dir)==0,"independent close");
    raw=io->open(raw_path(0x100,6),1,0);check(raw<64&&io->read(m,raw,buf,6)==6&&m.load8(buf)=='a'&&m.load8(buf+5)=='f',"actual file-backed raw read");io->set_available("umdtest",false);check(io->read(m,raw,buf,1)==0x80010013,"raw media ejection");io->set_available("umdtest",true);check(io->read(m,raw,buf,1)==0x80010013&&io->close(raw)==0,"stale raw handle after insertion");
    fs::rename(root/"Disc"/"PSP_GAME"/"Data.BIN",root/"Disc"/"PSP_GAME"/"old.bin");std::ofstream(root/"Disc"/"PSP_GAME"/"Data.BIN")<<"ghijkl";check(io->open(raw_path(0x100,6),1,0)==0x80010005,"replaced extent rejected");

#endif
    std::cout<<"Kernel object and device I/O tests passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}

#include "psp_nativemaker/utility_dialogs.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t wrong_status=0x80110001u,invalid_address=0x80110002u,invalid_size=0x80110004u,wrong_type=0x80110005u,unsupported=0x80000004u,bad_arg=0x800200d2u;
constexpr std::uint32_t params_size=64,field_size=52,max_fields=8,max_text=1024;
constexpr std::uint64_t transition_us=1000;
bool pointer(const psprecomp::GuestMemory&m,std::uint32_t p,std::size_t n,unsigned align=4){return p&&!(p&(align-1))&&m.contains(p,n)&&std::uint64_t(p)+n<=0x100000000ull;}
std::optional<std::u16string> read_text(const psprecomp::GuestMemory&m,std::uint32_t p){if(!p)return std::u16string{};std::u16string out;for(unsigned i=0;i<=max_text;++i){if(std::uint64_t(p)+2*i>0xfffffffeull||!pointer(m,p+2*i,2,2))return {};auto c=m.load16(p+2*i);if(!c)return out;if(c>=0xd800&&c<=0xdfff)return {};out.push_back(static_cast<char16_t>(c));}return {};}
bool allowed_text(std::u16string_view s,std::uint32_t type,std::uint32_t limit){if(s.size()>limit)return false;for(auto c:s){if(c==0||c==u'\r'||c==u'\n'||(c>=0xd800&&c<=0xdfff)||c<32||c==127)return false;if(type==0)continue;unsigned bit=0;if(c>=u'0'&&c<=u'9')bit=1;else if(c>=u'a'&&c<=u'z')bit=4;else if(c>=u'A'&&c<=u'Z')bit=8;else if(c>=32&&c<=126)bit=2;if(!(type&bit))return false;}return true;}
struct Range{std::uint32_t begin;std::uint64_t end;};
Range range(std::uint32_t p,std::size_t n){auto b=psprecomp::GuestMemory::canonical(p);return {b,std::uint64_t(b)+n};}
bool overlap(Range a,Range b){return a.begin<b.end&&b.begin<a.end;}
}
UtilityDialogs::UtilityDialogs(psprecomp::Runtime&r,std::shared_ptr<VirtualClock>c,bool enabled,std::shared_ptr<SavedataStore> savedata,bool message_enabled):rt_(r),clock_(std::move(c)),osk_enabled_(enabled),message_enabled_(message_enabled),store_(std::move(savedata)){if(!clock_)throw std::invalid_argument("Missing dialog clock");}
void UtilityDialogs::set_status(Status s){status_=s;if(osk_&&descriptor_intact()){std::uint32_t v=0;switch(s){case Status::Initialize:v=1;break;case Status::Running:v=3;break;case Status::Finished:v=4;break;case Status::Shutdown:v=5;break;case Status::None:break;}rt_.memory().store32(osk_->params+56,v);}if(s==Status::Initialize||s==Status::Shutdown)deadline_=clock_->now()+std::min(transition_us,std::numeric_limits<std::uint64_t>::max()-clock_->now());}
void UtilityDialogs::refresh(){if(status_==Status::Initialize&&clock_->now()>=deadline_)set_status(Status::Running);}
bool UtilityDialogs::descriptor_intact()const{if(!osk_)return false;auto &o=*osk_;auto&m=rt_.memory();if(!pointer(m,o.params,params_size)||m.load32(o.params)!=params_size||m.load32(o.params+48)!=o.fields.size()||m.load32(o.params+52)!=o.fields_ptr)return false;for(auto&f:o.fields)if(!pointer(m,f.address,field_size)||m.load32(f.address+36)!=f.length||m.load32(f.address+40)!=f.output||m.load32(f.address+48)!=f.limit||!pointer(m,f.output,std::size_t(f.length)*2,2))return false;return true;}
std::uint32_t UtilityDialogs::osk_init(std::uint32_t p){
    if(kind_!=Kind::None)return wrong_status;
    if(!osk_enabled_)return unsupported;
    auto&m=rt_.memory();
    if(!pointer(m,p,4))return invalid_address;
    if(m.load32(p)!=params_size)return invalid_size;
    if(!pointer(m,p,params_size))return invalid_address;
    auto count=m.load32(p+48),fields=m.load32(p+52);if(!count||count>max_fields)return bad_arg;if(!pointer(m,fields,std::size_t(count)*field_size))return invalid_address;
    std::vector<Range> ranges{range(p,params_size),range(fields,std::size_t(count)*field_size)};if(overlap(ranges[0],ranges[1]))return invalid_address;
    Osk pending{};pending.params=p;pending.fields_ptr=fields;
    for(unsigned i=0;i<count;++i){auto at=fields+i*field_size;auto language=m.load32(at+8),type=m.load32(at+16),lines=m.load32(at+20),length=m.load32(at+36),out=m.load32(at+40),limit=m.load32(at+48);
        if(language>10||type>15||lines!=1||m.load32(at)||m.load32(at+4)||m.load32(at+12)||m.load32(at+24))return unsupported;
        if(!length||length>max_text+1)return bad_arg;
        if(!pointer(m,out,std::size_t(length)*2,2))return invalid_address;
        auto region=range(out,std::size_t(length)*2);
        if(std::any_of(ranges.begin(),ranges.end(),[&](auto r){return overlap(r,region);}))return invalid_address;
        ranges.push_back(region);
        auto desc=read_text(m,m.load32(at+28)),initial=read_text(m,m.load32(at+32));if(!desc||!initial)return invalid_address;auto allowed=limit?std::min(limit,length-1):length-1;if(!allowed_text(*initial,type,allowed))return bad_arg;
        pending.fields.push_back({{std::move(*desc),std::move(*initial),allowed,type,language},at,out,length,limit});
    }
    osk_=std::move(pending);kind_=Kind::Osk;set_status(Status::Initialize);return 0;
}
std::optional<UtilityDialogs::OskRequest> UtilityDialogs::pending_osk(){refresh();if(kind_!=Kind::Osk||status_!=Status::Running||!osk_||osk_->response||!descriptor_intact())return {};OskRequest r;for(auto&f:osk_->fields)r.fields.push_back(f.value);return r;}
bool UtilityDialogs::submit_osk(std::vector<std::u16string> fields,bool cancelled){auto request=pending_osk();if(!request)return false;if(cancelled){fields.clear();for(auto&f:request->fields)fields.push_back(f.initial);}if(fields.size()!=request->fields.size())return false;for(unsigned i=0;i<fields.size();++i){auto&f=request->fields[i];if(!allowed_text(fields[i],f.input_type,f.max_chars))return false;}osk_->response=std::move(fields);osk_->cancelled=cancelled;return true;}
std::uint32_t UtilityDialogs::osk_update(std::uint32_t speed){refresh();if(kind_!=Kind::Osk)return kind_==Kind::None?wrong_status:wrong_type;if(status_!=Status::Running)return wrong_status;if(speed>3)return bad_arg;if(!descriptor_intact())return invalid_address;if(!osk_->response)return 0;auto&o=*osk_;auto&m=rt_.memory();
    // All pointers and lengths are preflighted before any result bytes are committed.
    for(unsigned i=0;i<o.fields.size();++i){auto&f=o.fields[i];auto&s=(*o.response)[i];m.zero(f.output,std::size_t(f.length)*2);for(unsigned j=0;j<s.size();++j)m.store16(f.output+2*j,s[j]);m.store32(f.address+44,o.cancelled?1u:(s==f.value.initial?0u:2u));}
    m.store32(o.params+28,o.cancelled?1u:0u);set_status(Status::Finished);return 0;
}
// Supported message-dialog parameter layouts are the PSP SDK's 572, 580
// and 708-byte versions. Host policy is explicit: no UI means unsupported,
// not an invented button response. Timing is the existing provisional utility
// lifecycle; hardware fade, text rendering and error timing are not modeled.
bool UtilityDialogs::message_intact()const{
    if(!message_)return false;const auto &q=*message_;auto&m=rt_.memory();
    if(!pointer(m,q.params,q.size)||m.load32(q.params)!=q.size)return false;
    std::vector<std::uint8_t> current(q.size);m.copy_out(q.params,current);return current==q.snapshot;
}
std::uint32_t UtilityDialogs::message_init(std::uint32_t p){
    if(kind_!=Kind::None)return wrong_status;
    if(!message_enabled_)return unsupported;
    auto&m=rt_.memory();if(!pointer(m,p,4))return invalid_address;
    auto size=m.load32(p);if(size!=572&&size!=580&&size!=708)return invalid_size;
    if(!pointer(m,p,size))return invalid_address;
    auto type=m.load32(p+52),error=m.load32(p+56),options=size>=580?m.load32(p+572):0;
    if(type>1)return bad_arg;
    if(type==0&&!(error&0x80000000u))return 0x80110502u;
    const unsigned allowed=size==572?0u:size==580?(type==1?0x111u:0u):0x1b3u;
    if((options&~allowed)||((options&0x100)&&!(options&0x10))||((options&0x30)==0x30)||((options&3)==3))return 0x80110501u;
    Message q{};q.params=p;q.size=size;q.snapshot.resize(size);m.copy_out(p,q.snapshot);
    auto text=[&](unsigned at,unsigned n){auto first=q.snapshot.begin()+at,last=first+n;return std::string(first,std::find(first,last,0));};
    auto&v=q.request;v.is_error=type==0;v.error_code=error;if(!v.is_error)v.text=text(60,512);
    v.yes_no=(options&0x10)!=0;v.ok=(options&0x20)!=0;v.can_cancel=!(options&0x80);v.default_no=(options&0x100)!=0;
    // Reject a dialog that has no possible host action in the supported subset.
    if(!v.yes_no&&!v.ok&&!v.can_cancel)return 0x80110501u;
    if(size==708){v.ok_label=text(580,64);v.cancel_label=text(644,64);}
    message_=std::move(q);kind_=Kind::Message;set_status(Status::Initialize);return 0;
}
std::optional<UtilityDialogs::MessageRequest> UtilityDialogs::pending_message(){
    refresh();if(kind_!=Kind::Message||status_!=Status::Running||!message_||message_->response||message_->aborted||!message_intact())return {};
    return message_->request;
}
bool UtilityDialogs::submit_message(MessageButton b){
    auto request=pending_message();if(!request)return false;
    switch(b){case MessageButton::YesOrOk:if(!request->yes_no&&!request->ok)return false;break;case MessageButton::No:if(!request->yes_no)return false;break;case MessageButton::Cancel:if(!request->can_cancel)return false;break;default:return false;}
    message_->response=b;return true;
}
std::uint32_t UtilityDialogs::message_abort(){
    refresh();if(kind_!=Kind::Message)return kind_==Kind::None?wrong_status:wrong_type;
    if(status_!=Status::Running)return wrong_status;
    if(!message_intact())return invalid_address;
    message_->aborted=true;message_->response.reset();return 0;
}
std::uint32_t UtilityDialogs::message_update(std::uint32_t speed){
    refresh();if(kind_!=Kind::Message)return kind_==Kind::None?wrong_status:wrong_type;
    if(status_!=Status::Running)return wrong_status;if(speed>3)return bad_arg;
    if(!message_intact())return invalid_address;auto&q=*message_;if(!q.response&&!q.aborted)return 0;
    auto&m=rt_.memory();unsigned button=q.aborted?0:static_cast<unsigned>(*q.response);
    if(button==3&&q.size==580&&!q.request.yes_no)button=0;
    m.store32(q.params+48,0);if(q.size>=580)m.store32(q.params+576,button);
    set_status(Status::Finished);return 0;
}
std::uint32_t UtilityDialogs::savedata_init(std::uint32_t p){
    if(kind_!=Kind::None)return wrong_status;
    if(!store_)return unsupported;
    auto&m=rt_.memory();constexpr unsigned size=1536;
    if(!pointer(m,p,4))return invalid_address;
    if(m.load32(p)!=size)return invalid_size;
    if(!pointer(m,p,size))return invalid_address;
    auto mode=m.load32(p+48),overwrite=m.load32(p+56);
    if(mode>1||m.load32(p+52)||(overwrite!=0&&overwrite!=1&&overwrite!=16)||m.load32(p+96))return unsupported;
    // Accessory assets, secure keys, selection lists, and advanced queries are not silently ignored.
    for(unsigned i=1412;i<size;++i)if(m.load8(p+i))return unsupported;
    auto str=[&](unsigned at,unsigned n)->std::optional<std::string>{std::string r;for(unsigned i=0;i<n;++i){auto c=m.load8(p+at+i);if(!c)return r;r+=char(c);}return {};};
    auto game=str(60,13),slot=str(76,20),file=str(100,13);if(!game||!slot||!file)return bad_arg;
    Save pending{};pending.params=p;pending.key={*game,*slot,*file};pending.write=mode==1;pending.overwrite=overwrite!=0;pending.buffer=m.load32(p+116);pending.capacity=m.load32(p+120);pending.size=m.load32(p+124);
    if(!valid_save_key(pending.key)||pending.capacity>savedata_max_bytes||(pending.write&&pending.size>pending.capacity))return bad_arg;
    if(pending.capacity&&(!pointer(m,pending.buffer,pending.capacity,1)||overlap(range(p,size),range(pending.buffer,pending.capacity))))return invalid_address;
    m.copy_out(p,pending.snapshot);save_=std::move(pending);kind_=Kind::Savedata;set_status(Status::Initialize);return 0;
}
std::uint32_t UtilityDialogs::savedata_update(std::uint32_t speed){
    refresh();if(kind_!=Kind::Savedata)return kind_==Kind::None?wrong_status:wrong_type;
    if(status_!=Status::Running)return wrong_status;
    if(speed>3)return bad_arg;
    auto &s=*save_;auto&m=rt_.memory();std::array<std::uint8_t,1536> current{};
    if(!pointer(m,s.params,current.size()))return invalid_address;
    m.copy_out(s.params,current);if(current!=s.snapshot)return invalid_address;
    SaveStatus result=SaveStatus::Io;
    try{
        if(s.write){SaveRecord r;m.copy_out(s.params+128,r.metadata);r.data.resize(s.size);if(s.size)m.copy_out(s.buffer,r.data);result=store_->save(s.key,r,s.overwrite);}
        else{auto r=store_->load(s.key);result=r.status;if(result==SaveStatus::Ok){if(r.record.data.size()>s.capacity)result=SaveStatus::Invalid;else{if(!r.record.data.empty())m.copy_in(s.buffer,r.record.data);m.copy_in(s.params+128,r.record.metadata);m.store32(s.params+124,static_cast<std::uint32_t>(r.record.data.size()));}}}
    }catch(const std::exception&){result=SaveStatus::Io;}
    std::uint32_t code=0;if(result!=SaveStatus::Ok){if(s.write){switch(result){case SaveStatus::NoDevice:code=0x80110381u;break;case SaveStatus::Protected:code=0x80110384u;break;case SaveStatus::NoSpace:code=0x80110383u;break;case SaveStatus::Invalid:code=0x80110388u;break;default:code=0x80110385u;break;}}else{switch(result){case SaveStatus::NotFound:code=0x80110307u;break;case SaveStatus::Corrupt:code=0x80110306u;break;case SaveStatus::NoDevice:code=0x80110301u;break;case SaveStatus::Invalid:code=0x80110308u;break;default:code=0x80110305u;break;}}}
    m.store32(s.params+28,code);set_status(Status::Finished);return 0;
}
std::uint32_t UtilityDialogs::get_status(Kind k){refresh();if(kind_==Kind::None)return 0;if(kind_!=k)return wrong_type;auto v=static_cast<std::uint32_t>(status_);if(status_==Status::Shutdown&&clock_->now()>=deadline_){set_status(Status::None);osk_.reset();save_.reset();message_.reset();kind_=Kind::None;}return v;}
std::uint32_t UtilityDialogs::shutdown(Kind k){refresh();if(kind_!=k)return kind_==Kind::None?wrong_status:wrong_type;if(status_!=Status::Finished)return wrong_status;set_status(Status::Shutdown);return 0;}
void UtilityDialogs::install_imports(const std::shared_ptr<UtilityDialogs>&s){auto add=[&](auto nid,auto f){rt_.register_hle("sceUtility",nid,[s,f](auto&,auto&c){c.set_gpr(2,f(*s,c));});};add(0xf6269b82u,[](auto&s,auto&c){return s.osk_init(c.gpr[4]);});add(0x4b85c861u,[](auto&s,auto&c){return s.osk_update(c.gpr[4]);});add(0xf3f76017u,[](auto&s,auto&){return s.get_status(Kind::Osk);});add(0x3dfaeba9u,[](auto&s,auto&){return s.shutdown(Kind::Osk);});add(0x50c4cd57u,[](auto&s,auto&c){return s.savedata_init(c.gpr[4]);});add(0xd4b95ffbu,[](auto&s,auto&c){return s.savedata_update(c.gpr[4]);});add(0x8874dbe0u,[](auto&s,auto&){return s.get_status(Kind::Savedata);});add(0x9790b33cu,[](auto&s,auto&){return s.shutdown(Kind::Savedata);});
    add(0x2ad8e239u,[](auto&s,auto&c){return s.message_init(c.gpr[4]);});add(0x95fc253bu,[](auto&s,auto&c){return s.message_update(c.gpr[4]);});add(0x9a1c91d7u,[](auto&s,auto&){return s.get_status(Kind::Message);});add(0x67af3428u,[](auto&s,auto&){return s.shutdown(Kind::Message);});add(0x4928bd96u,[](auto&s,auto&){return s.message_abort();});}
std::shared_ptr<UtilityDialogs> install_utility_dialogs(psprecomp::Runtime&r,const std::shared_ptr<VirtualClock>&c,bool enabled,std::shared_ptr<SavedataStore> savedata,bool message_enabled){auto s=std::make_shared<UtilityDialogs>(r,c,enabled,std::move(savedata),message_enabled);s->install_imports(s);return s;}
}

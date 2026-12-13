#include "psp_nativemaker/savedata.hpp"
#include <algorithm>
#include <string_view>
namespace psp_nativemaker {
namespace {bool component(std::string_view s,std::size_t n,bool empty=false){if((s.empty()&&!empty)||s.size()>n||s=="."||s=="..")return false;return std::all_of(s.begin(),s.end(),[](unsigned char c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.';});}}
bool valid_save_key(const SaveKey& k)noexcept{return component(k.game,12)&&component(k.slot,19,true)&&component(k.file,12);}
}

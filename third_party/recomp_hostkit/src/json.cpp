#include "recomp_hostkit/json.hpp"
#include <charconv>
namespace rhk {
namespace {
[[noreturn]]void invalid(){throw std::runtime_error("Invalid lobby metadata");}
class Parser {
 std::string_view s;std::size_t p=0,nodes=0;
 char peek()const{return p<s.size()?s[p]:0;}
 char take(){if(p==s.size())invalid();return s[p++];}
 void space(){while(peek()==' '||peek()=='\n'||peek()=='\r'||peek()=='\t')++p;}
 std::string text(){
  if(take()!='"')invalid();std::string out;
  for(;;){unsigned char c=take();if(c=='"')return out;if(c=='\\'){
    switch(take()){case '"':c='"';break;case '\\':c='\\';break;case '/':c='/';break;case 'b':c='\b';break;case 'f':c='\f';break;case 'n':c='\n';break;case 'r':c='\r';break;case 't':c='\t';break;
     case 'u':{unsigned v=0;for(unsigned i=0;i<4;++i){char x=take();unsigned d=x>='0'&&x<='9'?x-'0':x>='a'&&x<='f'?x-'a'+10:x>='A'&&x<='F'?x-'A'+10:16;if(d==16)invalid();v=v*16+d;}if(v>127)invalid();c=static_cast<unsigned char>(v);break;}default:invalid();}
   }else if(c<32||c>126)invalid();if(out.size()>=512)invalid();out.push_back(char(c));
  }
 }
 Json value(unsigned depth){
  space();if(depth>8||++nodes>4096)invalid();Json out;
  if(peek()=='"'){out.value=text();return out;}
  if(peek()=='{'){
   ++p;Json::Object object;space();if(peek()=='}'){++p;out.value=std::move(object);return out;}
   for(;;){space();if(peek()!='"'||object.size()>=32)invalid();auto key=text();space();if(take()!=':')invalid();auto v=value(depth+1);if(!object.emplace(std::move(key),std::move(v)).second)invalid();space();char c=take();if(c=='}')break;if(c!=',')invalid();}out.value=std::move(object);return out;
  }
  if(peek()=='['){++p;Json::Array array;space();if(peek()==']'){++p;out.value=std::move(array);return out;}for(;;){if(array.size()>=128)invalid();array.push_back(value(depth+1));space();char c=take();if(c==']')break;if(c!=',')invalid();}out.value=std::move(array);return out;}
  for(auto [word,v]:{std::pair<std::string_view,int>{"true",1},{"false",0},{"null",2}})if(s.substr(p,word.size())==word){p+=word.size();if(v==2)out.value=nullptr;else out.value=bool(v);return out;}
  const auto begin=p;if(peek()<'0'||peek()>'9')invalid();if(peek()=='0')++p;else while(peek()>='0'&&peek()<='9')++p;net::u64 number=0;auto [end,error]=std::from_chars(s.data()+begin,s.data()+p,number);if(error!=std::errc()||end!=s.data()+p)invalid();out.value=number;return out;
 }
public:
 explicit Parser(std::string_view input):s(input){}
 Json parse(){auto v=value(0);space();if(p!=s.size())invalid();return v;}
};
}
const Json& Json::at(std::string_view key)const{const auto& o=object();auto it=o.find(key);if(it==o.end())invalid();return it->second;}
const std::string& Json::text()const{if(auto p=std::get_if<std::string>(&value))return *p;invalid();}
net::u64 Json::integer()const{if(auto p=std::get_if<net::u64>(&value))return *p;invalid();}
bool Json::boolean()const{if(auto p=std::get_if<bool>(&value))return *p;invalid();}
const Json::Array& Json::array()const{if(auto p=std::get_if<Array>(&value))return *p;invalid();}
const Json::Object& Json::object()const{if(auto p=std::get_if<Object>(&value))return *p;invalid();}
Json parse_json(std::string_view text,std::size_t limit){if(limit>65536||text.empty()||text.size()>limit)invalid();return Parser(text).parse();}
std::string json_quote(std::string_view text){if(text.size()>512)invalid();std::string out="\"";const char hex[]="0123456789abcdef";for(unsigned char c:text){if(c>126)invalid();if(c=='"'||c=='\\'){out+='\\';out+=char(c);}else if(c<32){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}else out+=char(c);}return out+'"';}
}

#include "pin.hpp"
#include <algorithm>
#include <cstdio>
#include <stdexcept>
using namespace std::chrono;
using json=nlohmann::json;
static std::string field(const json& f,const char* k){return f.value(k,json::object()).value("stringValue",std::string{});}
bool valid_pin(const std::string& v){return v.size()==4 && std::all_of(v.begin(),v.end(),[](char c){return c>='0'&&c<='9';});}
static std::string date_key(sys_days d){year_month_day y{d}; char b[32];std::snprintf(b,sizeof b,"%04d-%02u-%02u",int(y.year()),unsigned(y.month()),unsigned(y.day()));return b;}
static sys_days parse_date(const std::string& s){int y,m,d;if(s.size()!=10||std::sscanf(s.c_str(),"%d-%d-%d",&y,&m,&d)!=3)throw std::runtime_error("anchorDate");year_month_day a{year{y},month{unsigned(m)},day{unsigned(d)}};if(!a.ok()||date_key(sys_days{a})!=s)throw std::runtime_error("anchorDate");return sys_days{a};}
static sys_days resolve_month_day(year_month m,unsigned d){auto end=unsigned(year_month_day_last{m/std::chrono::last}.day());return sys_days{m/day{std::min(d,end)}};}
// Match the old C# UTF-16 hash for UTF-8 Firestore strings.
static long long hash_seed(const std::string& s){long long h=7;for(size_t i=0;i<s.size();){unsigned c=(unsigned char)s[i++],n=0;if(c>=0xF0){c&=7;n=3;}else if(c>=0xE0){c&=15;n=2;}else if(c>=0xC0){c&=31;n=1;}else if(c>=128)throw std::runtime_error("UTF-8");while(n--){if(i>=s.size())throw std::runtime_error("UTF-8");c=(c<<6)|((unsigned char)s[i++]&63);}if(c>0xFFFF){c-=0x10000;h=(h*31+0xD800+(c>>10))%1000003;c=0xDC00+(c&1023);}h=(h*31+c)%1000003;}return h;}
Pin resolve_pin(const json& f,sys_days today,const std::string& directField){
 auto sched=f.value("pinSchedule",json::object()).value("mapValue",json::object()).value("fields",json::object());
 auto mode=field(sched,"mode");if(mode.empty())mode="daily";
 auto start=today,next=today+days{1};std::string key;
 if(mode=="biweekly"||mode=="30d"){auto anchor=parse_date(field(sched,"anchorDate"));int interval=mode=="biweekly"?15:30;auto delta=(today-anchor).count();auto k=delta/interval;if(delta<0&&delta%interval) --k;start=anchor+days{k*interval};next=start+days{interval};key=mode+":"+date_key(start);}
 else if(mode=="monthly_day"){auto raw=sched.value("dayOfMonth",json::object());int target=1;if(raw.contains("integerValue"))target=std::stoi(raw.at("integerValue").get<std::string>());else if(raw.contains("doubleValue"))target=raw.at("doubleValue").get<int>();target=std::clamp(target,1,31);year_month_day y{today};auto m=y.year()/y.month();auto cur=resolve_month_day(m,unsigned(target));if(today>=cur){start=cur;next=resolve_month_day(m+months{1},unsigned(target));}else{start=resolve_month_day(m-months{1},unsigned(target));next=cur;}key="monthly-"+std::to_string(target)+":"+date_key(start);}
 else if(mode!="daily")throw std::runtime_error("unknown schedule");
 if(!directField.empty()){if(directField=="staffPin"||directField=="ownerPin")throw std::runtime_error("privileged PIN forbidden");auto v=field(f,directField.c_str());if(!valid_pin(v))throw std::runtime_error("invalid direct PIN");return {v,next};}
 auto salt=field(f,"dailySalt");if(salt.empty())throw std::runtime_error("missing dailySalt");auto h=mode=="daily"?hash_seed(salt)+start.time_since_epoch().count()*7:hash_seed(salt+":"+key);auto v=((h*7+13)%10000+10000)%10000;char b[5];std::snprintf(b,sizeof b,"%04lld",v);return {b,next};
}


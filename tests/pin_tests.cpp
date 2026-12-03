#include "pin.hpp"
#include <stdexcept>
using namespace std::chrono;
using nlohmann::json;
void check(bool v){if(!v)throw std::runtime_error("test failed");}
int main(){auto day=sys_days{year{2026}/12/3};json f={{"dailySalt",{{"stringValue","abc"}}},{"staffPin",{{"stringValue","9876"}}}};auto a=resolve_pin(f,day);check(valid_pin(a.value));check(a.value!="9876");check(a.next==day+days{1});check(resolve_pin(f,day+days{1}).value!=a.value);f["publicPin"]={{"stringValue","0012"}};check(resolve_pin(f,day,"publicPin").value=="0012");f["pinSchedule"]["mapValue"]["fields"]={{"mode",{{"stringValue","monthly_day"}}},{"dayOfMonth",{{"integerValue","31"}}}};check(resolve_pin(f,sys_days{year{2027}/2/28}).next==sys_days{year{2027}/3/31});bool rejected=false;try{resolve_pin(f,day,"staffPin");}catch(...){rejected=true;}check(rejected);}

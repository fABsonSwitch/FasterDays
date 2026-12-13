#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
namespace fd {
constexpr int day=24000;
constexpr std::array presets{20,15,12,10,8,5};
constexpr std::array lapses{2,5,10,15,30,60};
constexpr int defaultPreset=3;
constexpr int defaultLapsePreset=2;
constexpr std::array<int,4> ends{12000,13800,22200,24000};
constexpr std::array<int,4> vanilla{600,90,420,90};
struct Settings {bool enabled=true, custom=false; int minutes=10; std::array<int,4> seconds{300,45,210,45}; bool operator==(Settings const&)const=default;};
inline bool validPreset(int x){return x==5||x==8||x==10||x==12||x==15||x==20;}
inline bool validLapse(int x){return x==2||x==5||x==10||x==15||x==30||x==60;}
inline std::array<double,4> durations(Settings s,int lapse=0){std::array<double,4> out{};for(int i=0;i<4;++i)out[i]=lapse?vanilla[i]*lapse/1200.0:!s.enabled?vanilla[i]:s.custom?std::clamp(s.seconds[i],5,vanilla[i]):vanilla[i]*(validPreset(s.minutes)?s.minutes:10)/20.;return out;}
inline double advance(double pos,std::array<double,4> const& secs){double left=1;for(int guard=0;guard<8&&left>1e-9;++guard){auto base=std::floor(pos/day)*day;double phase=pos-base;int i=0;while(i<3&&phase>=ends[i])++i;int start=i?ends[i-1]:0;double rate=(ends[i]-start)/(secs[i]*20.);double need=(ends[i]-phase)/rate;if(left<need-1e-9){pos+=left*rate;break;}pos=base+ends[i];left=std::max(0.,left-need);}return pos;}
inline int integral(double p){return int(std::clamp(std::floor(p+1e-6),0.,double(std::numeric_limits<int>::max())));}
enum class ClockChange { Initial, Normal, Stalled, Gap, External };
inline ClockChange classifyChange(int previous,int actual){if(previous<0)return ClockChange::Initial;auto delta=std::int64_t(actual)-previous;if(delta==0)return ClockChange::Stalled;if(delta==1)return ClockChange::Normal;if(delta>1&&delta<=20)return ClockChange::Gap;return ClockChange::External;}
struct Clock {double phase=0;int base=0,last=-1;void reset(){last=-1;phase=0;base=0;}int step(int actual,std::array<double,4>const& sec,bool allow,bool preserveBoundaries=false){if(actual<0||actual>std::numeric_limits<int>::max()-day){reset();return actual;}if(!allow||last<0||std::int64_t(actual)!=std::int64_t(last)+1){last=actual;base=actual/day*day;phase=actual-base;return actual;}phase=advance(phase,sec);if(phase>=day-1e-7 && base<=std::numeric_limits<int>::max()-day){base+=day;phase=std::max(0.,phase-day);}int target=std::max(actual,integral(base+phase));if(preserveBoundaries){auto oldBase=std::int64_t(last/day)*day;for(int end:ends){auto b=oldBase+end;if(last<b&&b>=actual&&b<=target){target=int(b);break;}}}last=target;return target;}};
}

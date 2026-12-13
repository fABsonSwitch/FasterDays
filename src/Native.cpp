#include "Clock.h"
#include "ll/api/Versions.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "ll/api/event/server/ServerStartedEvent.h"
#include "ll/api/service/Bedrock.h"
#include "mc/world/level/clock/WorldClockRegistry.h"
#include "mc/deps/core/string/HashedString.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/command/CommandHandle.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/storage/GameRules.h"
#include "mc/world/level/storage/GameRuleId.h"
#include "mc/world/actor/player/Player.h"
#include <Windows.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <cstddef>
#include <mutex>
#include <string>
#include <numeric>
#include <string_view>
#include <vector>
namespace fd {
using Wall=std::chrono::steady_clock; using json=nlohmann::json;

class SleepLease {using Fn=std::uint32_t(*)() noexcept; HMODULE module{}; Fn query{}; Wall::time_point next{}; public:
 ~SleepLease(){clear();} void clear(){query=nullptr;if(module){FreeLibrary(module);module=nullptr;}next={};}
 bool active(Wall::time_point now){if(now>=next){clear();next=now+std::chrono::seconds(2);if(GetModuleHandleExW(0,L"CinematicSleep.dll",&module)){auto abi=reinterpret_cast<Fn>(GetProcAddress(module,"csFasterDaysLeaseAbi"));if(abi&&abi()==1)query=reinterpret_cast<Fn>(GetProcAddress(module,"csFasterDaysLeaseActive"));}}return query&&query()!=0;}
 bool available()const{return query!=nullptr;} bool present()const{return module!=nullptr;}
};
static bool versionOK(){auto v=ll::getLoaderVersion();if(v.major!=26||v.minor!=60||v.patch!=14)return false; wchar_t path[32768];auto n=GetModuleFileNameW(nullptr,path,32768);if(!n||n>=32768)return false;DWORD h=0;auto bytes=GetFileVersionInfoSizeW(path,&h);if(!bytes||bytes>1024*1024)return false;std::vector<std::byte> data(bytes);if(!GetFileVersionInfoW(path,0,bytes,data.data()))return false;VS_FIXEDFILEINFO* f=nullptr;UINT size=0;if(!VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&f),&size)||!f||size<sizeof(*f)||f->dwSignature!=0xfeef04bd)return false;return HIWORD(f->dwFileVersionMS)==1&&LOWORD(f->dwFileVersionMS)==26&&HIWORD(f->dwFileVersionLS)==60&&LOWORD(f->dwFileVersionLS)==5;}
class Mod {
 ll::mod::NativeMod& self=*ll::mod::NativeMod::current();std::mutex mutex;ll::event::ListenerPtr tickListener,stopListener,startListener;
 Settings cfg; std::array<double,4> sec=durations(cfg); Clock clock; SleepLease lease; bool reportedTick=false; Wall::time_point nextReport{}; bool running=false, sleeping=false, configHealthy=true, toggleSeen=false, previousToggle=false; int lapse=0,selectedLapse=10, fallbackTicks=0,lastObserved=-1; Wall::time_point nextRead{},nextSample{}; std::filesystem::path path;std::filesystem::file_time_type stamp{}; Level* world=nullptr; std::string_view reason="No hosted world"; Wall::time_point retryAt{};int dayTime=-1,sampleTime=-1;double speed=0;Wall::time_point sampleAt{};
 void resetSample(){sampleTime=-1;speed=0;nextSample={};}
 void stopLapse(){if(lapse){lapse=0;sec=durations(cfg);clock.reset();resetSample();}}
 void resetWorld(){world=nullptr;clock.reset();sleeping=false;fallbackTicks=0;lapse=0;lastObserved=-1;dayTime=-1;sampleTime=-1;speed=0;nextSample={};retryAt={};sec=durations(cfg);reason="No hosted world";}
 void refresh(Wall::time_point now){if(now<nextRead)return;nextRead=now+std::chrono::seconds(1);std::error_code ec;auto t=std::filesystem::last_write_time(path,ec);if(ec){configHealthy=false;stopLapse();clock.reset();resetSample();return;}if(t==stamp&&configHealthy&&toggleSeen)return;try{std::ifstream in(path);auto j=json::parse(in);Settings s;s.enabled=j.value("enabled",true);s.custom=j.value("custom",false);s.minutes=presets.at(j.value("preset",defaultPreset));s.seconds={j.value("daylight",300),j.value("sunset",45),j.value("night",210),j.value("sunrise",45)};for(int i=0;i<4;i++)s.seconds[i]=std::clamp(s.seconds[i],5,vanilla[i]);int oldLapse=lapse;int l=lapses.at(j.value("timelapsePreset",defaultLapsePreset));bool request=j.value("timelapse",false);if(toggleSeen&&request!=previousToggle){lapse=request&&world?l:0;}if(lapse&&l!=selectedLapse){lapse=l;}if(s!=cfg||lapse!=oldLapse||!configHealthy){clock.reset();resetSample();}cfg=s;selectedLapse=l;previousToggle=request;toggleSeen=true;stamp=t;configHealthy=true;sec=durations(cfg,lapse);}catch(...){configHealthy=false;stopLapse();clock.reset();resetSample();}}
 void tick(Level& level){std::lock_guard lock(mutex);if(!running)return;if(!reportedTick){reportedTick=true;self.getLogger().info("First level tick; clientSide={}",level.isClientSide());}if(level.isClientSide())return;auto now=Wall::now();if(world!=&level){resetWorld();toggleSeen=false;nextRead={};refresh(now);world=&level;}if(now<retryAt)return;refresh(now);auto registry=level.getWorldClockRegistry(); static const HashedString overworld("minecraft:overworld"); auto nativeClock=registry->tryGetClock(overworld); int actual=nativeClock?registry->getTime(overworld):level.getTime();dayTime=actual;if(now>=nextReport){nextReport=now+std::chrono::seconds(30);self.getLogger().info("Host tick: time={} configHealthy={} enabled={} minutes={} custom={} lapse={} reason={}",actual,configHealthy,cfg.enabled,cfg.minutes,cfg.custom,lapse,reason); }
 if(configHealthy&&!lapse&&(!cfg.enabled||(!cfg.custom&&cfg.minutes==20)|| (cfg.custom&&cfg.seconds==vanilla))){clock.reset();sleeping=false;fallbackTicks=0;reason="Vanilla";resetSample();lastObserved=actual;return;}
 bool daylight=level.getGameRules().getBool(GameRuleId{static_cast<int>(GameRules::GameRulesIndex::DoDaylightCycle)},false);
 bool hasPlayers=level.getActivePlayerCount()!=0;
 if(!configHealthy||!daylight||!hasPlayers||actual<0||actual>std::numeric_limits<int>::max()-day){stopLapse();clock.reset();sleeping=false;fallbackTicks=0;reason=!configHealthy?"Invalid config; vanilla":!daylight?"Daylight cycle disabled":actual<0||actual>std::numeric_limits<int>::max()-day?"Clock range guard":"No players";resetSample();lastObserved=actual;return;}
 bool inBed=false;level.forEachPlayer(std::function<bool(Player&)>([&](Player& p){if(p.isSleeping()){inBed=true;return false;}return true;}));
 bool cinematic=lease.active(now);int handoff=lease.available()?40:lease.present()?1200:2;if(sleeping&&!inBed)fallbackTicks=handoff;sleeping=inBed;if(inBed||cinematic){stopLapse();fallbackTicks=cinematic?2:handoff;}else if(fallbackTicks>0)--fallbackTicks;
 bool jump=lastObserved>=0 && std::int64_t(actual)!=std::int64_t(lastObserved)+1;
 if(jump&&lastObserved%day>=12000&&actual/day>lastObserved/day&&actual%day<1200)fallbackTicks=std::max(fallbackTicks,handoff);
 if(jump){stopLapse();resetSample();}
 bool allow=!inBed&&!cinematic&&fallbackTicks==0;int target=clock.step(actual,sec,allow,!lapse);if(target>actual){if(nativeClock)registry->setTime(overworld,target);else level.setTime(target);}dayTime=nativeClock?registry->getTime(overworld):level.getTime();reason=!allow?"Sleep handoff":lapse?"Timelapse":"Normal cycle";lastObserved=dayTime;
 if(!allow){resetSample();}else if(now>=nextSample){if(sampleTime>=0&&target>=sampleTime){double elapsed=std::chrono::duration<double>(now-sampleAt).count();if(elapsed>0)speed=(target-sampleTime)/elapsed/20.;}sampleTime=target;sampleAt=now;nextSample=now+std::chrono::seconds(1);}
 }
 std::string status(){std::lock_guard lock(mutex);auto total=std::accumulate(sec.begin(),sec.end(),0.);return std::string("Faster Days | ")+std::string(reason)+" | day "+(dayTime<0?std::string("--"):std::to_string(dayTime/day))+" | cycle "+std::to_string(total)+" s at 20 TPS | observed "+std::to_string(speed)+"x | sleep bridge "+(lease.available()?"connected":lease.present()?"fallback":"not loaded")+" | timelapse "+(lapse?"on":"off");}
public:
 static Mod& instance(){static Mod m;return m;}
 bool load(){try{path=self.getConfigDir()/"settings.json";std::filesystem::create_directories(path.parent_path());if(!std::filesystem::exists(path)){std::ofstream f(path);f<<json{{"enabled",true},{"custom",false},{"preset",3},{"daylight",300},{"sunset",45},{"night",210},{"sunrise",45},{"timelapse",false},{"timelapsePreset",2}}.dump(2);if(!f)return false;}return true;}catch(...){return false;}}
 bool enable(){if(!versionOK()){reason="Unsupported loader/game; disabled";self.getLogger().warn("Unsupported loader/game; Faster Days inactive.");return true;}try{auto& b=ll::event::EventBus::getInstance();{std::lock_guard lock(mutex);running=true;refresh(Wall::now());}
 tickListener=b.emplaceListener<ll::event::ServerLevelTickEvent>([this](auto& e){try{tick(e.level());}catch(...){std::lock_guard lock(mutex);clock.reset();stopLapse();resetSample();lastObserved=-1;sleeping=false;fallbackTicks=0;retryAt=Wall::now()+std::chrono::seconds(2);reason="Temporary fault; vanilla during retry";self.getLogger().warn("Host tick exception; retry in two seconds");}});
 stopListener=b.emplaceListener<ll::event::ServerStoppingEvent>([this](auto&){std::lock_guard lock(mutex);resetWorld();lease.clear();});
 self.getLogger().info("Runtime listeners: tick={} stop={} config={}",bool(tickListener),bool(stopListener),path.string());
 startListener=b.emplaceListener<ll::event::ServerStartedEvent>([this](auto&){try{if(!ll::service::getCommandRegistry(false)){self.getLogger().warn("Hosted command registry unavailable");return;}auto& cmd=ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand("fasterdays","Faster Days diagnostic",CommandPermissionLevel::Any);cmd.overload().text("status").execute([this](CommandOrigin const&,CommandOutput& out){out.success(status());});self.getLogger().info("Hosted diagnostic command registered");}catch(...){self.getLogger().warn("Hosted command registration failed");}});
 if(!tickListener||!stopListener){disable();return false;}self.getLogger().info("Faster Days runtime enabled");return true;}catch(...){self.getLogger().error("Runtime initialization failed");disable();return false;}}
 bool disable(){auto& b=ll::event::EventBus::getInstance();{std::lock_guard lock(mutex);running=false;resetWorld();lease.clear();}if(tickListener){b.removeListener<ll::event::ServerLevelTickEvent>(tickListener);tickListener.reset();}if(startListener){b.removeListener<ll::event::ServerStartedEvent>(startListener);startListener.reset();}if(stopListener){b.removeListener<ll::event::ServerStoppingEvent>(stopListener);stopListener.reset();}return true;}
};}
LL_REGISTER_MOD(fd::Mod,fd::Mod::instance());

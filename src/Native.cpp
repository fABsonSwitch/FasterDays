#include "Clock.h"
#include "ll/api/Versions.h"
#include "ll/api/mod/NativeMod.h"
#include "ll/api/mod/RegisterHelper.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/memory/Hook.h"
#include "mc/server/ServerLevel.h"
#include "mc/world/level/Tick.h"
#include "ll/api/event/server/ServerStoppingEvent.h"
#include "ll/api/event/server/ServerStartedEvent.h"
#include "ll/api/service/Bedrock.h"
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
#include <optional>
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
static void runHostTick(Level& level) noexcept;
static thread_local unsigned levelTickDepth=0;
LL_TYPE_INSTANCE_HOOK(FdLevelTick, ll::memory::HookPriority::Low, Level, &Level::$tick, void) {
 struct Scope { Scope(){++levelTickDepth;} ~Scope(){--levelTickDepth;} } scope;
 origin(); if(levelTickDepth==1)runHostTick(*this);
}
LL_TYPE_INSTANCE_HOOK(FdServerSubTick, ll::memory::HookPriority::Low, ServerLevel, &ServerLevel::$_subTick, void) {
 origin(); if(levelTickDepth==0)runHostTick(*this);
}
class Mod {
 ll::mod::NativeMod& self=*ll::mod::NativeMod::current();std::mutex mutex;ll::event::ListenerPtr stopListener,startListener; bool levelHook=false,subHook=false,commandReady=false; Wall::time_point nextCommand{}; std::optional<Tick> lastEngineTick; unsigned writeFailures=0;
 Settings cfg; std::array<double,4> sec=durations(cfg); Clock clock; SleepLease lease; bool reportedTick=false; Wall::time_point nextReport{}; bool running=false, sleeping=false, configHealthy=true, toggleSeen=false, previousToggle=false; int lapse=0,selectedLapse=10, fallbackTicks=0,lastObserved=-1; Wall::time_point nextRead{},nextSample{}; std::filesystem::path path;std::filesystem::file_time_type stamp{}; Level* world=nullptr; std::string_view reason="No hosted world"; Wall::time_point retryAt{};int dayTime=-1,sampleTime=-1;double speed=0;Wall::time_point sampleAt{};
 void resetSample(){sampleTime=-1;speed=0;nextSample={};}
 void stopLapse(){if(lapse){lapse=0;sec=durations(cfg);clock.reset();resetSample();}}
 void resetWorld(){reportedTick=false;world=nullptr;lastEngineTick.reset();commandReady=false;nextCommand={};writeFailures=0;nextReport={};clock.reset();sleeping=false;fallbackTicks=0;lapse=0;lastObserved=-1;dayTime=-1;sampleTime=-1;speed=0;nextSample={};retryAt={};sec=durations(cfg);reason="No hosted world";}
 void refresh(Wall::time_point now){if(now<nextRead)return;nextRead=now+std::chrono::milliseconds(250);std::error_code ec;auto t=std::filesystem::last_write_time(path,ec);if(ec){configHealthy=false;stopLapse();clock.reset();resetSample();return;}try{std::ifstream in(path);auto j=json::parse(in);Settings s;s.enabled=j.value("enabled",true);s.custom=j.value("custom",false);s.minutes=presets.at(j.value("preset",defaultPreset));s.seconds={j.value("daylight",300),j.value("sunset",45),j.value("night",210),j.value("sunrise",45)};for(int i=0;i<4;i++)s.seconds[i]=std::clamp(s.seconds[i],5,vanilla[i]);int oldLapse=lapse;int l=lapses.at(j.value("timelapsePreset",defaultLapsePreset));bool request=j.value("timelapse",false);if(toggleSeen&&request!=previousToggle){lapse=request&&world?l:0;}if(lapse&&l!=selectedLapse){lapse=l;}if(s!=cfg||lapse!=oldLapse||!configHealthy){clock.reset();resetSample();writeFailures=0;retryAt={};}cfg=s;selectedLapse=l;previousToggle=request;toggleSeen=true;stamp=t;configHealthy=true;sec=durations(cfg,lapse);}catch(...){configHealthy=false;stopLapse();clock.reset();resetSample();}}
 void ensureCommand(Wall::time_point now){if(commandReady||now<nextCommand)return;nextCommand=now+std::chrono::seconds(2);try{if(!ll::service::getCommandRegistry(false))return;auto& cmd=ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand("fasterdays","Faster Days diagnostic",CommandPermissionLevel::Any);cmd.overload().text("status").execute([this](CommandOrigin const&,CommandOutput& out){out.success(status());});commandReady=true;self.getLogger().info("Hosted diagnostic command registered");}catch(...){self.getLogger().warn("Hosted command registration failed; retry scheduled");}}
 void tick(Level& level){std::lock_guard lock(mutex);if(!running||level.isClientSide())return;auto now=Wall::now();if(world!=&level){bool preserveCommand=world==nullptr&&commandReady;resetWorld();commandReady=preserveCommand;toggleSeen=false;nextRead={};refresh(now);world=&level;}if(!reportedTick){reportedTick=true;self.getLogger().info("First authoritative host tick");}auto engineTick=level.getCurrentTick();if(lastEngineTick&&*lastEngineTick==engineTick)return;lastEngineTick=engineTick;ensureCommand(now);refresh(now);if(now<retryAt)return;int actual=level.getTime();dayTime=actual;if(now>=nextReport){nextReport=now+std::chrono::seconds(30);self.getLogger().info("Host tick: time={} configHealthy={} enabled={} minutes={} custom={} lapse={} observedSpeed={} reason={}",actual,configHealthy,cfg.enabled,cfg.minutes,cfg.custom,lapse,speed,reason); }
 if(configHealthy&&!lapse&&(!cfg.enabled||(!cfg.custom&&cfg.minutes==20)|| (cfg.custom&&cfg.seconds==vanilla))){clock.reset();sleeping=false;fallbackTicks=0;reason="Vanilla";resetSample();lastObserved=actual;return;}
 bool daylight=level.getGameRules().getBool(GameRuleId{static_cast<int>(GameRules::GameRulesIndex::DoDaylightCycle)},false);
 bool hasPlayers=level.getActivePlayerCount()!=0;
 if(!configHealthy||!daylight||!hasPlayers||actual<0||actual>std::numeric_limits<int>::max()-day){stopLapse();clock.reset();sleeping=false;fallbackTicks=0;reason=!configHealthy?"Invalid config; vanilla":!daylight?"Daylight cycle disabled":actual<0||actual>std::numeric_limits<int>::max()-day?"Clock range guard":"No players";resetSample();lastObserved=actual;return;}
 bool inBed=false;level.forEachPlayer(std::function<bool(Player&)>([&](Player& p){if(p.isSleeping()){inBed=true;return false;}return true;}));
 bool cinematic=lease.active(now);int handoff=lease.available()?40:lease.present()?1200:2;if(sleeping&&!inBed)fallbackTicks=handoff;sleeping=inBed;if(inBed||cinematic){stopLapse();fallbackTicks=cinematic?2:handoff;}else if(fallbackTicks>0)--fallbackTicks;
 auto change=classifyChange(lastObserved,actual);bool jump=change==ClockChange::External;
 if(jump&&lastObserved%day>=12000&&actual/day>lastObserved/day&&actual%day<1200)fallbackTicks=std::max(fallbackTicks,handoff);
 if(jump){stopLapse();resetSample();clock.reset();}else if(change==ClockChange::Stalled){reason="Clock paused or duplicate";return;}else if(change==ClockChange::Gap){clock.reset();resetSample();}
 bool allow=!inBed&&!cinematic&&fallbackTicks==0;int target=clock.step(actual,sec,allow,!lapse);if(target>actual)level.setTime(target);dayTime=level.getTime();if(target>actual&&dayTime!=target){++writeFailures;clock.reset();resetSample();lastObserved=dayTime;reason="Clock write rejected";if(writeFailures==1||writeFailures>=3)self.getLogger().warn("Clock write rejected: before={} requested={} readback={}",actual,target,dayTime);if(writeFailures>=3){stopLapse();retryAt=now+std::chrono::seconds(10);writeFailures=0;}return;}if(target>actual)writeFailures=0;reason=!allow?"Sleep handoff":lapse?"Timelapse":"Normal cycle";lastObserved=dayTime;
 if(!allow){resetSample();}else if(now>=nextSample){if(sampleTime>=0&&dayTime>=sampleTime){double elapsed=std::chrono::duration<double>(now-sampleAt).count();if(elapsed>0)speed=(dayTime-sampleTime)/elapsed/20.;}sampleTime=dayTime;sampleAt=now;nextSample=now+std::chrono::seconds(1);}
 }
 std::string status(){std::lock_guard lock(mutex);auto total=std::accumulate(sec.begin(),sec.end(),0.);return std::string("Faster Days | ")+std::string(reason)+" | day "+(dayTime<0?std::string("--"):std::to_string(dayTime/day))+" | cycle "+std::to_string(total)+" s at 20 TPS | observed "+std::to_string(speed)+"x | sleep bridge "+(lease.available()?"connected":lease.present()?"fallback":"not loaded")+" | timelapse "+(lapse?"on":"off");}
public:
 static Mod& instance(){static Mod m;return m;}
 void onTick(Level& level) noexcept {try{tick(level);}catch(...){std::lock_guard lock(mutex);clock.reset();stopLapse();resetSample();lastObserved=-1;sleeping=false;fallbackTicks=0;retryAt=Wall::now()+std::chrono::seconds(2);reason="Temporary fault; vanilla during retry";self.getLogger().warn("Host tick exception; retry in two seconds");}}
 bool load(){try{path=self.getConfigDir()/"settings.json";std::filesystem::create_directories(path.parent_path());if(!std::filesystem::exists(path)){std::ofstream f(path);f<<json{{"enabled",true},{"custom",false},{"preset",3},{"daylight",300},{"sunset",45},{"night",210},{"sunrise",45},{"timelapse",false},{"timelapsePreset",2}}.dump(2);if(!f)return false;}return true;}catch(...){return false;}}
 bool enable(){if(!versionOK()){reason="Unsupported loader/game; disabled";self.getLogger().warn("Unsupported loader/game; Faster Days inactive.");return false;}try{auto& b=ll::event::EventBus::getInstance();{std::lock_guard lock(mutex);running=true;refresh(Wall::now());}
 int levelResult=FdLevelTick::hook();levelHook=levelResult==0;
 int subResult=FdServerSubTick::hook();subHook=subResult==0;
 stopListener=b.emplaceListener<ll::event::ServerStoppingEvent>([this](auto&){std::lock_guard lock(mutex);resetWorld();lease.clear();});
 startListener=b.emplaceListener<ll::event::ServerStartedEvent>([this](auto&){std::lock_guard lock(mutex);ensureCommand(Wall::now());});
 self.getLogger().info("Native hook results: Level::tick={} ServerLevel::_subTick={} stop={} start={} config={}",levelResult,subResult,bool(stopListener),bool(startListener),path.string());
 if((!levelHook&&!subHook)||!stopListener){disable();return false;}self.getLogger().info("Faster Days runtime enabled");return true;}catch(...){self.getLogger().error("Runtime initialization failed");disable();return false;}}
 bool disable(){auto& b=ll::event::EventBus::getInstance();{std::lock_guard lock(mutex);running=false;resetWorld();lease.clear();}if(levelHook){FdLevelTick::unhook();levelHook=false;}if(subHook){FdServerSubTick::unhook();subHook=false;}if(startListener){b.removeListener<ll::event::ServerStartedEvent>(startListener);startListener.reset();}if(stopListener){b.removeListener<ll::event::ServerStoppingEvent>(stopListener);stopListener.reset();}return true;}
};
static void runHostTick(Level& level) noexcept {Mod::instance().onTick(level);}
}
LL_REGISTER_MOD(fd::Mod,fd::Mod::instance());

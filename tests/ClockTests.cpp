#include "Clock.h"
#include <cassert>
#include <iostream>
int main(){for(int m:{5,8,10,12,15,20}){fd::Settings s;s.minutes=m;auto d=fd::durations(s);fd::Clock c;c.step(0,d,true);int t=0;for(int i=0;i<m*60*20*100;i++)t=c.step(t+1,d,true,true);if(t!=2400000)std::cerr<<t<<" expected 2400000\n";assert(t==2400000);}
for(int l:{2,5,10,15,30,60}){fd::Clock c;auto d=fd::durations({},l);c.step(0,d,true);int t=0;for(int i=0;i<l*20*100;++i)t=c.step(t+1,d,true);if(t!=2400000)std::cerr<<t<<" expected 2400000\n";assert(t==2400000);}
fd::Clock c;fd::Settings s;s.custom=true;s.seconds={5,90,123,21};auto d=fd::durations(s);c.step(0,d,true);int t=0;for(int i=0;i<(5+90+123+21)*20;++i)t=c.step(t+1,d,true);assert(t==24000);assert(c.step(50000,d,true)==50000);assert(c.step(50001,d,false)==50001);assert(c.step(50002,d,true)>=50002);c.reset();assert(c.step(9,d,true)==9);std::cout<<"12 presets + custom + external jumps + pause passed\n";}

#include "LiquidTextureAnimation.h"
#include <iostream>
#include <stdexcept>
void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
float distance(float a,float b){float d=std::abs(a-b);return std::min(d,1-d);}
int main(){try{
 for(double period:{55.,90.,95.,105.}){
  LiquidTextureAnimation world,held;std::array<double,2> rate{1/period,0};
  auto start=world.Sample(0,0,false,0x1000,rate);auto other=held.Sample(0,0,false,0x2000,rate);
  require(distance(start[0],other[0])>.01,"Two instances start synchronized");
  for(unsigned frame=1;frame<=unsigned(period*60);frame++){
   auto a=world.Sample(frame,frame/60.,false,0x1000,rate);
   held.Sample(frame,frame/60.,false,0x2000,rate);
   auto repeated=world.Sample(frame,frame/60.+.001,false,0x1000,rate);
   require(a==repeated,"Multiple draw passes advanced the same instance twice");
   double expected=start[0]+frame/60./period;expected-=std::floor(expected);
   require(distance(a[0],float(expected))<1e-6&&a[1]==0,"Authored scroll speed or inactive axis changed");
  }
  auto end=world.Sample(unsigned(period*60),period,false,0x1000,rate);
  require(distance(start[0],end[0])<1e-6,"Native cycle period changed");
  auto paused=world.Sample(unsigned(period*60)+1,period+.5,true,0x1000,rate);
  require(paused==end,"Paused texture moved");
  auto resume=world.Sample(unsigned(period*60)+2,period+.6,false,0x1000,rate);
  require(distance(resume[0],float(std::fmod(double(end[0])+.1/period,1)))<1e-6,"Resume included paused elapsed time");
  std::cout<<"PASS "<<period<<"s: independent phases, authored speed, multi-pass, pause/resume\n";
 }
 LiquidTextureAnimation reverse;std::array<double,2> rate{0,-.1};auto a=reverse.Sample(0,0,false,7,rate);auto b=reverse.Sample(1,.5,false,7,rate);
 require(a[0]==0&&b[0]==0&&distance(b[1],float(std::fmod(a[1]+.95,1)))<1e-6,"Negative V scroll changed direction");
 std::cout<<"PASS negative V scroll\n";
 return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}

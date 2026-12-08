#include "LiquidTextureSlosh.h"
#include <iostream>
#include <stdexcept>
void require(bool b,const char* why){if(!b)throw std::runtime_error(why);}
int main(){try{
 LiquidTextureSlosh resting,held;resting.Sample(0,0,false,{0,0,1});held.Sample(0,0,false,{0,0,1});
 float peak=0;
 for(unsigned f=1;f<=120;f++){
  auto n=resting.Sample(f,f/60.,false,{f%2?.02f:-.02f,0,1});
  if(f>60)peak=std::max(peak,std::abs(n[0]));
  auto duplicate=resting.Sample(f,f/60.+.001,false,{.9f,0,.1f});require(n==duplicate,"Multiple passes advanced texture orientation");
  held.Sample(f,f/60.,false,{.3f,0,std::sqrt(.91f)});
 }
 require(peak<.003f,"Rapid orientation jitter is not suppressed");
 require(std::abs(held.normal[0]-.3f)<.001f,"Basic bulk slosh is not followed");
 auto frozen=held.Sample(121,2.1,true,{0,0,1});require(std::abs(frozen[0]-.3f)<.001f,"Paused texture drifted");
 for(unsigned f=122;f<=182;f++)held.Sample(f,2.1+(f-121)/60.,false,{0,0,1});
 require(std::abs(held.normal[0])<.001f,"Texture failed to settle");
 require(std::abs(resting.normal[0])<.003f,"Held motion contaminated resting frame");
 std::cout<<"PASS bulk direction tracking, jitter attenuation, pause, multi-pass and per-instance isolation\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}

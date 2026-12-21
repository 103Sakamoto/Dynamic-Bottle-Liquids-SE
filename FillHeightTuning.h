#pragma once
#include "Simulation.h"
#include <algorithm>

namespace FillHeightTuning {
 inline double Volume(const nuka::Constants& c,double height){
  double sum=0;
  for(int i=1;i<c.ringCount;++i){auto a=c.rings[i-1],b=c.rings[i];double end=std::min(height,double(b.x));if(end<=a.x)break;
   double r=a.y+(b.y-a.y)*(end-a.x)/(b.x-a.x);sum+=(end-a.x)*(a.y*a.y+a.y*r+r*r)/3;
  }return sum;
 }
 inline double Height(const nuka::Constants& c,float fill){
  double low=c.rings[0].x,high=c.rings[c.ringCount-1].x,target=Volume(c,high)*fill;
  for(int i=0;i<48;++i){double mid=(low+high)*.5;if(Volume(c,mid)<target)low=mid;else high=mid;}
  return ((low+high)*.5-c.rings[0].x)/(c.rings[c.ringCount-1].x-c.rings[0].x);
 }
 inline float Adjust(const nuka::Constants& c,float original,double designedHeight,float points){
  if(points==0)return original; // Exact restoration, never accumulate rounding/drift.
  double fraction=std::clamp(designedHeight+points/100.0,.01,.99);
  double h=c.rings[0].x+fraction*(c.rings[c.ringCount-1].x-c.rings[0].x);
  double total=Volume(c,c.rings[c.ringCount-1].x);
  if(!(total>0))return original;
  return float(std::clamp(Volume(c,h)/total,.000001,.999999));
 }
}

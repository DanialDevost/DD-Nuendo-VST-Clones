#pragma once
// Direct LICE-compatible renderer: no JUCE image, OS graphics context or editor required.
#include "EQCore.h"
#include <cstdint>
#include <cstddef>
namespace ceq_embed {
using Pixel=std::uint32_t;
constexpr Pixel rgba(int r,int g,int b) noexcept {
 return 0xff000000u|(Pixel(r&255)<<16)|(Pixel(g&255)<<8)|Pixel(b&255);
}
struct Bitmap {
 Pixel* data=nullptr; int width=0,height=0,stride=0; bool flipped=false;
 bool valid()const noexcept{return data&&width>0&&height>0&&(stride>=width||stride<=-width);}
 Pixel* row(int y)const noexcept{return data+std::ptrdiff_t(flipped?height-1-y:y)*stride;}
 void put(int x,int y,Pixel c)const noexcept{if(x>=0&&x<width&&y>=0&&y<height)row(y)[x]=c;}
};
struct Snapshot {std::array<ceq::Coeff,6> coeffs{};std::array<ceq::Coeff,6> extraPre{};std::array<ceq::Band,4> bands{};double sr=48000.;bool enabled=true;bool preFiltersActive=false;bool showBandNodes=true;};
struct Plot {int left,top,right,bottom;};
inline Plot plot(int w,int h)noexcept{int m=std::min(3,std::min(w,h)/10);return {m,m,w-1-m,h-1-m};}
inline int fx(double hz,Plot r)noexcept{return r.left+int(std::lround((r.right-r.left)*ceq::hzToX(hz)));}
inline int gy(double db,Plot r)noexcept{return r.top+int(std::lround((r.bottom-r.top)*(.5-std::clamp(db,-24.,24.)/48.)));}
inline void line(Bitmap b,int x0,int y0,int x1,int y1,Pixel c)noexcept{
 int dx=std::abs(x1-x0),sx=x0<x1?1:-1,dy=-std::abs(y1-y0),sy=y0<y1?1:-1,err=dx+dy;
 for(;;){b.put(x0,y0,c);if(x0==x1&&y0==y1)break;int e=2*err;if(e>=dy){err+=dy;x0+=sx;}if(e<=dx){err+=dx;y0+=sy;}}
}
inline bool paint(Bitmap b,const Snapshot& s)noexcept{
 if(!b.valid())return false;
 for(int y=0;y<b.height;++y)std::fill_n(b.row(y),b.width,rgba(24,29,32));
 auto r=plot(b.width,b.height);if(r.right<=r.left||r.bottom<=r.top)return true;
 const auto edge=rgba(69,79,86),grid=rgba(43,51,56),zero=rgba(65,78,70);
 const bool active=s.enabled||s.preFiltersActive;
 const auto curve=active?rgba(80,145,65):rgba(103,118,128);
 const auto fill=active?rgba(43,79,37):rgba(53,63,58);
 int stripe1=fx(100,r),stripe2=fx(1000,r),stripe3=fx(10000,r);
 for(int y=r.top;y<=r.bottom;++y)for(int x=r.left;x<=r.right;++x)b.put(x,y,(x>=stripe1&&x<stripe2)||x>=stripe3?rgba(25,30,33):rgba(18,22,25));
 for(double hz:{20.,50.,100.,200.,500.,1000.,2000.,5000.,10000.,20000.}){int x=fx(hz,r);line(b,x,r.top,x,r.bottom,grid);}
 for(int db=-24;db<=24;db+=6){int y=gy(db,r);line(b,r.left,y,r.right,y,db==0?zero:grid);}
 const int z=gy(0,r);int last=z;
 for(int x=r.left;x<=r.right;++x){
  double hz=ceq::xToHz(double(x-r.left)/(r.right-r.left)),db=0;
  for(auto c:s.coeffs)db+=ceq::response(c,hz,std::max(1000.,s.sr));
  for(auto c:s.extraPre)db+=ceq::response(c,hz,std::max(1000.,s.sr));
  int y=gy(std::isfinite(db)?db:0.,r);
  for(int yy=std::min(y,z);yy<=std::max(y,z);++yy)b.put(x,yy,fill);
  last=y;
 }
 for(int x=r.left;x<=r.right;++x){
  double hz=ceq::xToHz(double(x-r.left)/(r.right-r.left)),db=0;
  for(auto c:s.coeffs)db+=ceq::response(c,hz,std::max(1000.,s.sr));
  for(auto c:s.extraPre)db+=ceq::response(c,hz,std::max(1000.,s.sr));
  int y=gy(std::isfinite(db)?db:0.,r);
  if(x==r.left)b.put(x,y,curve);else line(b,x-1,last,x,y,curve);last=y;
 }
 if(s.showBandNodes&&b.width>=32&&b.height>=20)for(auto band:s.bands){
  int x=fx(band.hz,r),y=gy(band.type==ceq::Type::HighPass||band.type==ceq::Type::LowPass?0.:band.db,r);
  auto c=band.enabled&&s.enabled?rgba(155,193,137):rgba(86,99,108);
  for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx)if(dx*dx+dy*dy<=4)b.put(x+dx,y+dy,c);
 }
 line(b,0,0,b.width-1,0,edge);line(b,0,b.height-1,b.width-1,b.height-1,edge);line(b,0,0,0,b.height-1,edge);line(b,b.width-1,0,b.width-1,b.height-1,edge);
 return true;
}
}

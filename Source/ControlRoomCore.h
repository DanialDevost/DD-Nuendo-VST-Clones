#pragma once
#include <array>
#include <algorithm>
#include <cmath>
namespace cr {
constexpr int N=128;
enum Role {L,R,C,LFE,Ls,Rs,Lrs,Rrs,Tfl,Tfr,Tml,Tmr,Trl,Trr,Lw,Rw};
enum Format {Mono,Stereo,FiveOne,SevenOne,FiveOneTwo,FiveOneFour,SevenOneTwo,SevenOneFour,NineOneSix,FormatCount};
struct Layout {int n; std::array<int,16> role;};
constexpr std::array<Layout,FormatCount> layouts{{
 {1,{C}}, {2,{L,R}}, {6,{L,R,C,LFE,Ls,Rs}}, {8,{L,R,C,LFE,Ls,Rs,Lrs,Rrs}},
 {8,{L,R,C,LFE,Ls,Rs,Tml,Tmr}}, {10,{L,R,C,LFE,Ls,Rs,Tfl,Tfr,Trl,Trr}},
 {10,{L,R,C,LFE,Ls,Rs,Lrs,Rrs,Tml,Tmr}}, {12,{L,R,C,LFE,Ls,Rs,Lrs,Rrs,Tfl,Tfr,Trl,Trr}},
 {16,{L,R,C,LFE,Ls,Rs,Lrs,Rrs,Lw,Rw,Tfl,Tfr,Tml,Tmr,Trl,Trr}}
}};
constexpr const char* formatNames[]={"Mono","Stereo","5.1","7.1","5.1.2","5.1.4","7.1.2","7.1.4","9.1.6"};
constexpr const char* roleNames[]={"L","R","C","LFE","Ls","Rs","Lrs","Rrs","Tfl","Tfr","Tml","Tmr","Trl","Trr","Lw","Rw"};
constexpr int offsets[]={0,16,32,48,64,80,96,112,120,122,124};
constexpr int monitorOffsets[]={0,12,20,22};
constexpr int monitorFormats[]={SevenOneFour,SevenOne,Stereo,Stereo};
constexpr int destOffsets[]={24,26,28};
using Matrix=std::array<std::array<float,N>,N>;
inline float gain(float db){return std::pow(10.f,std::clamp(db,-80.f,0.f)/20.f);}
inline void patch(Matrix& m,int in,int inf,int out,int outf,float level){
 const auto& a=layouts[std::clamp(inf,0,int(FormatCount)-1)];const auto& b=layouts[std::clamp(outf,0,int(FormatCount)-1)];
 constexpr float k=.70710678f;
 auto find=[&](int role){for(int j=0;j<b.n;++j)if(b.role[j]==role)return j;return -1;};
 for(int i=0;i<a.n;++i){
  int role=a.role[i];
  auto send=[&](int dest,float v){int j=find(dest);if(j<0)return false;m[out+j][in+i]+=level*v;return true;};
  if(send(role,1.f))continue;
  switch(role){
   case C:send(L,k);send(R,k);break;
   case LFE:break;
   case Lw:send(L,k);break;case Rw:send(R,k);break;
   case Ls:if(!send(Lrs,k))send(L,k);break;case Rs:if(!send(Rrs,k))send(R,k);break;
   case Lrs:if(!send(Ls,k))send(L,k);break;case Rrs:if(!send(Rs,k))send(R,k);break;
   case Tfl:if(!send(Tml,k))send(L,k);break;case Tfr:if(!send(Tmr,k))send(R,k);break;
   case Tml:if(find(Tfl)>=0&&find(Trl)>=0){send(Tfl,k);send(Trl,k);}else if(!send(Ls,k))send(L,k);break;
   case Tmr:if(find(Tfr)>=0&&find(Trr)>=0){send(Tfr,k);send(Trr,k);}else if(!send(Rs,k))send(R,k);break;
   case Trl:if(!send(Tml,k)&&!send(Lrs,k)&&!send(Ls,k))send(L,k);break;
   case Trr:if(!send(Tmr,k)&&!send(Rrs,k)&&!send(Rs,k))send(R,k);break;
   default:break;
  }
 }
}
}

#include "ControlRoomCore.h"
#include <iostream>
#include <cmath>
int main(){
 using namespace cr;
 int errors=0;
 auto check=[&](bool b,const char* why){if(!b){std::cerr<<why<<"\n";++errors;}};
 auto near=[](float a,float b){return std::abs(a-b)<1e-5f;};
 for(int i=0;i<7;++i)check(offsets[i]==i*16,"Mix bank offset");
 check(offsets[7]==112&&offsets[8]==120&&offsets[9]==122&&offsets[10]==124,"Utility input allocation");
 check(monitorOffsets[0]==0&&monitorOffsets[1]==12&&monitorOffsets[2]==20&&monitorOffsets[3]==22,"Monitor offsets");
 check(destOffsets[0]==24&&destOffsets[1]==26&&destOffsets[2]==28,"Phones and cue offsets");
 Matrix m{};
 patch(m,96,SevenOneFour,0,SevenOneFour,.5f);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],o<12&&i==96+o?.5f:0.f),"7.1.4 identity");
 m={};patch(m,112,SevenOne,24,Stereo,1.f);
 check(near(m[24][112],1.f)&&near(m[25][113],1.f),"Stereo fronts");
 check(near(m[24][114],.70710678f)&&near(m[25][114],.70710678f),"Center fold");
 check(near(m[24][115],0.f)&&near(m[25][115],0.f),"LFE excluded");
 check(near(m[24][116],.70710678f)&&near(m[25][117],.70710678f),"Surround fold");
 m={};patch(m,122,Stereo,26,Stereo,1.f);patch(m,124,Stereo,28,Stereo,.25f);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],(o==26&&i==122)||(o==27&&i==123)?1.f:(o==28&&i==124)||(o==29&&i==125)?.25f:0.f),"Independent cue paths");
 m={};patch(m,0,NineOneSix,12,SevenOne,1.f);
 check(near(m[12][8],.70710678f)&&near(m[13][9],.70710678f),"Wide fold");
 check(near(m[16][12],.70710678f)&&near(m[17][13],.70710678f),"Middle height fold");
 // Presets must never spill into a different physical monitor set.
 check(presetAllowed(0,FiveOne)&&presetAllowed(0,SevenOne)&&presetAllowed(0,Stereo)&&presetAllowed(0,Mono),"Monitor A preset availability");
 check(!presetAllowed(1,SevenOneFour)&&!presetAllowed(2,FiveOne)&&!presetAllowed(3,SevenOne),"Reject unavailable speakers");
 m={};patchPreset(m,0,SevenOneFour,0,Stereo,1.f);
 check(near(m[0][0],1.f)&&near(m[1][1],1.f)&&near(m[0][2],.70710678f),"Stereo fold on immersive monitor");
 for(int o=2;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],0.f),"Stereo preset only front speakers");
 m={};patchPreset(m,0,Stereo,1,Mono,1.f);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],(o==12||o==13)&&i<2?.5f:0.f),"Mono phantom centre on monitor B");
 m={};patchPreset(m,0,SevenOneFour,0,FiveOne,1.f);
 check(near(m[4][6],.70710678f)&&near(m[5][7],.70710678f),"5.1 rear fold");
 for(int o=6;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],0.f),"5.1 preset speaker restriction");
 m={};patchPreset(m,96,SevenOneFour,0,Auto,.5f);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],o<12&&i==96+o?.5f:0.f),"Auto preserves native routing");
 check(effectiveSource(4,1,false)==4&&effectiveSource(4,0,false)==4,"Dropdown does not change mix audition");
 check(effectiveSource(4,1,true)==8&&effectiveSource(4,0,true)==7&&effectiveSource(4,1,false)==4,"External audition and return to last mix");
 return errors?1:0;
}

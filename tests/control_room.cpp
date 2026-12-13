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
 // Physical speaker audition follows the selected downmix.
 m={};patchSolo(m,0,SevenOneFour,0,Auto,1.f,roleBit(C)|roleBit(LFE),false,NormalListen);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],(o==2||o==3)&&o==i?1.f:0.f),"Physical C and LFE only");
 m={};patchSolo(m,0,SevenOneFour,0,Stereo,1.f,roleBit(L),false,NormalListen);
 check(near(m[0][2],.70710678f)&&near(m[1][2],0.f),"Output solo after downmix");
 m={};patchSolo(m,0,SevenOneFour,2,Auto,1.f,roleBit(Ls),true,NormalListen);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],o==20&&i==4?.70710678f:0.f),"Source solo before downmix on stereo monitors");
 m={};patchSolo(m,0,SevenOneFour,0,Auto,1.f,roleBit(Ls)|roleBit(Rs),true,CenterListen);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],o==2&&(i==4||i==5)?.5f:0.f),"Source solo routed to center");
 m={};patchSolo(m,0,SevenOneFour,3,Auto,1.f,roleBit(Ls),true,CenterListen);
 check(near(m[22][4],1.f)&&near(m[23][4],1.f),"Center audition phantom fallback");
 m={};patchSolo(m,0,SevenOneFour,1,Auto,1.f,groupMask(SurroundGroup),false,FrontListen);
 check(near(m[12][4],.5f)&&near(m[12][6],.5f)&&near(m[13][5],.5f)&&near(m[13][7],.5f),"Surround to front same-side fold");
 for(int o=14;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],0.f),"Front audition output restriction");
 m={};patch(m,122,Stereo,26,Stereo,.25f);patch(m,124,Stereo,28,Stereo,.5f);patch(m,120,Stereo,24,Stereo,.1f);
 patchSolo(m,0,SevenOneFour,0,Auto,1.f,roleBit(Tfl),false,NormalListen);
 check(near(m[26][122],.25f)&&near(m[28][124],.5f)&&near(m[24][120],.1f),"Solo leaves headphones and cue rows untouched");
 m={};patchSolo(m,0,SevenOneFour,0,Auto,.5f,0,false,NormalListen);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],o<12&&o==i?.5f:0.f),"Clear solo restores full monitor");
 check((layoutMask(Stereo)&groupMask(HeightGroup))==0,"Stereo lacks height group");
 check((layoutMask(SevenOneFour)&groupMask(HeightGroup))==(roleBit(Tfl)|roleBit(Tfr)|roleBit(Trl)|roleBit(Trr)),"7.1.4 height group");
 check(offsets[11]==108&&offsets[12]==110&&destOffsets[3]==30&&destOffsets[4]==32,"Extra cue pins");
 check(sourceAvailable(11,SevenOneFour)&&!sourceAvailable(11,NineOneSix)&&sourceAvailable(6,NineOneSix),"Extra cue inputs cannot overlap 9.1.6 Mix 7");
 m={};patchCueMain(m,108,Stereo,0,Auto,1.f,0,false,NormalListen);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],(o==0&&i==108)||(o==1&&i==109)?1.f:0.f),"Cue 3 Main audition");
 m={};patchCueMain(m,110,Stereo,1,Auto,1.f,roleBit(R),true,NormalListen);
 check(near(m[12][110],0.f)&&near(m[13][111],1.f),"Cue 4 Main source solo");
 m={};patchCueMain(m,0,SevenOneFour,0,Auto,1.f,0,false,NormalListen);
 check(near(m[0][2],.70710678f)&&near(m[1][2],.70710678f)&&near(m[2][2],0.f),"Cue audition uses stereo program");
 m={};patch(m,108,Stereo,30,Stereo,1.f);patch(m,110,Stereo,32,Stereo,.25f);
 for(int o=0;o<N;++o)for(int i=0;i<N;++i)check(near(m[o][i],(o==30&&i==108)||(o==31&&i==109)?1.f:(o==32&&i==110)||(o==33&&i==111)?.25f:0.f),"Extra cue outputs independent");
 return errors?1:0;
}

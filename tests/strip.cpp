#include "StripDSP.h"
#include <iostream>
#include <cstdlib>
void check(bool b,const char* what){if(!b){std::cerr<<"FAIL: "<<what<<"\n";std::exit(1);}}
static void testLinkedPeak(){
 using namespace ddstrip;
 constexpr int N=19;std::array<std::array<float,N>,maxChannels> f{};std::array<std::array<double,N>,maxChannels> z{};std::array<float*,maxChannels> fp{};std::array<double*,maxChannels> zp{};float fo[N]{};double zo[N]{};
 for(int ch=0;ch<maxChannels;++ch){fp[ch]=f[ch].data();zp[ch]=z[ch].data();for(int j=0;j<N;++j)z[ch][j]=f[ch][j]=float(std::sin((ch+1)*(j+1)*.13));}
 for(int n=1;n<=maxChannels;++n){linkedPeaks(fp.data(),n,N,fo);linkedPeaks(zp.data(),n,N,zo);for(int j=0;j<N;++j){float p=0;for(int ch=0;ch<n;++ch)p=std::max(p,std::abs(f[ch][j]));check(fo[j]==p&&zo[j]==p,"SIMD linked detector parity");}}
 for(double knee:{.1,1.,6.,12.,24.})for(double ratio:{1.,2.,4.,20.,100.}){CompCurve c;c.configure(-18,ratio,knee);for(int i=0;i<=10000;++i){double x=c.lower+(c.upper-c.lower)*i/10000.;check(std::abs(db(c.gain(x,true))-db(c.gain(x)))<.0001,"soft knee interpolation error");}}
}
static void testLatencySwitch(){
 using namespace ddstrip;
 Engine e;check(e.prepare(48000)==240,"standard latency");Settings p;e.begin(p);
 Frame f{};f[0]=.6;e.delayOnly(f,2);check(f[0]==0.,"standard initial delay");
 e.setZero(true);f[0]=.8;e.delayOnly(f,2);check(f[0]==.8,"live zero latency");
 e.setZero(false);for(int i=0;i<=240;++i){f={};f[0]=i==0?.3:0.;e.delayOnly(f,2);check(f[0]==(i==240?.3:0.),"restored delay and cleared history");}
 e.prepare(48000,true);e.setZero(false);for(int i=0;i<=240;++i){f={};f[1]=i==0?.5:0.;e.delayOnly(f,2);check(f[1]==(i==240?.5:0.),"zero prepared can restore full delay");}
}
static void testPhase2(){
 using namespace ddstrip;
 for(double th:{-60.,-30.,-12.,0.})for(double ratio:{1.,2.,4.,20.})for(double knee:{0.,3.,12.}){
  CompCurve c;c.configure(th,ratio,knee);
  for(int i=0;i<4000;++i){double x=lin(-100.+i*.03);check(std::abs(db(c.gain(x,true))-db(c.gain(x)))<.0001,"LUT gain error");}
 }
 Engine e;check(e.prepare(48000,true)==0,"zero PDC");Settings p;e.begin(p);Frame x{};x[0]=.7;e.delayOnly(x,2);check(x[0]==.7,"zero sample delay");
 float l[3]={.1f,.2f,.3f},r[3]={-.1f,-.2f,-.3f};float* ptr[]={l,r};e.delayBlock(ptr,2,3);check(l[0]==.1f&&r[2]==-.3f,"zero block delay");
 ceq::State a{},b{};auto c=ceq::design({true,30.,12.,.707,ceq::Type::Bell},48000);float f[127];double z[127];for(int i=0;i<127;++i)f[i]=float(z[i]=std::sin(i*.03));for(int i=0;i<127;++i)z[i]=f[i];filterBlock(f,127,a,c,false);filterBlock(z,127,b,c,false);for(int i=0;i<127;++i)check(std::abs(f[i]-z[i])<1e-6,"float buffer double state parity");
}
static void testBlockDSP(){
 using namespace ddstrip;
 constexpr int N=127;std::array<std::array<double,N>,maxChannels> data{};std::array<double*,maxChannels> ptr{};for(int ch=0;ch<maxChannels;++ch)ptr[ch]=data[ch].data();
 Engine a,b;a.prepare(48000);b.prepare(48000);std::array<ceq::State,maxChannels> ref{},opt{};double gains[N]{};
 for(int block=0;block<100;++block){const int count=block%9==0?1:1+(block*37)%N;const int n=maxChannels;Settings p;p.comp=block%7!=0;p.compThreshold=-18-block%20;p.compKnee=block%9;p.compRatio=2+block%6;p.compMakeup=block%3;
  a.begin(p);b.begin(p);const auto c=block%6==0?ceq::Coeff{}:ceq::design({true,100.+block*37,5,.707,ceq::Type::Bell},48000);const bool unity=StereoFilterPlan::equal(c,ceq::Coeff{});
  std::array<Frame,N> expected{};
  for(int j=0;j<count;++j)for(int ch=0;ch<n;++ch){const double x=.8*std::sin((block*N+j)*.013*(ch+1));data[ch][j]=x;expected[j][ch]=x;}
  // Alternate sample and block paths, and reorder compressor/delay around EQ.
  const bool blockPath=block%5!=0;
  auto scalarEQ=[&](Frame& x){for(int ch=0;ch<n;++ch)x[ch]=ref[ch].tick(x[ch],c);};
  for(int j=0;j<count;++j){auto& x=expected[j];if(block%2)a.delayOnly(x,n);scalarEQ(x);if(p.comp)a.process(Comp,x,n);if(!(block%2))a.delayOnly(x,n);}
  if(blockPath){
   if(block%2)b.delayBlock(ptr.data(),n,count);
   for(int ch=0;ch<n;ch+=2){if(ch+1<n)filterStereoBlock(ptr[ch],ptr[ch+1],count,opt[ch],opt[ch+1],c,unity);else filterBlock(ptr[ch],count,opt[ch],c,unity);}
   if(p.comp)b.compressBlock(ptr.data(),n,count,nullptr,gains);if(!(block%2))b.delayBlock(ptr.data(),n,count);
  }else for(int j=0;j<count;++j){Frame x{};for(int ch=0;ch<n;++ch)x[ch]=data[ch][j];if(block%2)b.delayOnly(x,n);for(int ch=0;ch<n;++ch)x[ch]=opt[ch].tick(x[ch],c);if(p.comp)b.process(Comp,x,n);if(!(block%2))b.delayOnly(x,n);for(int ch=0;ch<n;++ch)data[ch][j]=x[ch];}
  for(int j=0;j<count;++j)for(int ch=0;ch<n;++ch)check(std::abs(data[ch][j]-expected[j][ch])<1e-10,"planar SIMD and sample DSP parity");
  check(std::abs(a.reduction(Comp)-b.reduction(Comp))<1e-9,"block compressor meter");
 }
 // Compare float-buffer delay, including wraparound and path switches.
 Limiter l,m;l.prepare(48000);m.prepare(48000);std::array<float,301> left{},right{};float* fp[]={left.data(),right.data()};
 for(int k=0;k<5;++k){for(int j=0;j<301;++j){left[j]=float(std::sin((k*301+j)*.03));right[j]=-left[j];}auto in=left;
  l.delayBlock(fp,2,301);for(int j=0;j<301;++j){Frame f{};f[0]=in[j];f[1]=-in[j];m.delayOnly(f,2);check(left[j]==float(f[0])&&right[j]==float(f[1]),"float block delay wrap");}}
}
static void testCompMath(){
 using namespace ddstrip;
 for(double threshold:{-80.,-48.,-18.,0.,12.})for(double ratio:{1.,1.1,2.,4.,20.,100.})for(double knee:{0.,.1,3.,6.,24.}){
  CompCurve c;c.configure(threshold,ratio,knee);
  for(int i=0;i<=1200;++i){const double detector=i==0?0.:lin(-160.+i*.16);
   const double expected=lin(-compReduction(db(detector),threshold,ratio,knee));
   check(std::abs(c.gain(detector)-expected)<2e-13,"optimized compressor curve matches original");}
  for(double edge:{threshold-knee*.5,threshold+knee*.5})for(double offset:{-1e-8,0.,1e-8}){
   const double detector=lin(edge+offset);check(std::abs(c.gain(detector)-lin(-compReduction(db(detector),threshold,ratio,knee)))<2e-13,"compressor knee boundary");}
 }
 Engine e;e.prepare(48000);double referenceGain=1.;
 for(int block=0;block<100;++block){Settings p;p.comp=block%11!=0;p.compExternal=block%2!=0;p.compThreshold=-12-block%30;p.compRatio=1.+block%12;p.compKnee=block%8;p.compAttack=1.+block%7;p.compRelease=40.+block%15;p.compMakeup=block%5;
  e.begin(p);double expectedMeter=0.;if(!p.comp)referenceGain=1.;
  for(int j=0;j<127;++j){Frame x{};x[0]=.8*std::sin(.023*(block*127+j));x[1]=.6*std::cos(.033*(block*127+j));Frame original=x;double key=.7*std::abs(std::sin(.031*(block*127+j)));
   if(p.comp){double detector=p.compExternal?key:peak(x,2);double target=lin(-compReduction(db(detector),p.compThreshold,p.compRatio,p.compKnee));referenceGain+=(target-referenceGain)*pole(target<referenceGain?p.compAttack:p.compRelease,48000);expectedMeter=std::max(expectedMeter,std::clamp(-db(referenceGain),0.,60.));}
   e.process(Comp,x,2,key);
   for(int ch=0;ch<2;++ch)check(std::abs(x[ch]-original[ch]*(p.comp?referenceGain*lin(p.compMakeup):1.))<2e-12,"compressor envelope parity");
  }check(std::abs(e.reduction(Comp)-expectedMeter)<1e-10,"block meter equals per-sample dB peak");
 }
}
static void testActivePath(){
 using namespace ddstrip;
 Settings p;auto idle=ActivePath::make(defaultOrder,p,false);check(idle.count==2&&idle.steps[0]==EqHistory&&idle.steps[1]==DelayOnly,"idle path only history and delay");
 p.comp=true;auto usual=ActivePath::make(defaultOrder,p,true);check(usual.count==3&&usual.steps[0]==Comp&&usual.steps[1]==Eq&&usual.steps[2]==DelayOnly,"EQ compressor path");
 auto reordered=move(defaultOrder,5,0);auto path=ActivePath::make(reordered,p,true);check(path.steps[0]==DelayOnly&&path.steps[1]==Comp,"delay preserves order");
 for(int i=0;i<32;++i){Settings st;st.gate=(i&1)!=0;st.comp=(i&2)!=0;st.tools=(i&4)!=0;st.sat=(i&8)!=0;st.limit=(i&16)!=0;auto a=ActivePath::make(reordered,st,true);check(a.count==2+int(st.gate)+int(st.comp)+int(st.tools)+int(st.sat),"disabled modules excluded");}
 Engine ref,opt;ref.prepare(48000);opt.prepare(48000);
 for(int block=0;block<80;++block){Settings st;st.comp=block%7<4;st.gate=block%11<3;st.tools=block%9<3;st.sat=block%13<3;st.limit=block%19<8;st.compExternal=block%3==0;st.compThreshold=-18-block%6;st.deFreq=5000+100*(block%5);st.limitCeiling=-1.-block%4;const auto order=block%2?defaultOrder:reordered;const auto a=ActivePath::make(order,st,false);ref.begin(st);opt.begin(st);
  for(int j=0;j<96;++j){Frame x{};for(int ch=0;ch<maxChannels;++ch)x[ch]=.8*std::sin(.01*(block*96+j)*(ch+1));Frame y=x;const double key=.5*std::abs(std::sin(.02*(block*96+j)));
   for(int m:order)ref.process(m,x,2,key,maxChannels);
   for(int k=0;k<a.count;++k){int m=a.steps[k];if(m==DelayOnly)opt.delayOnly(y,maxChannels);else if(m!=EqHistory)opt.process(m,y,2,key,maxChannels);}
   for(int ch=0;ch<maxChannels;++ch)check(std::abs(x[ch]-y[ch])<1e-12,"active path matches full path");
  }for(int m=0;m<Count;++m)check(std::abs(ref.reduction(m)-opt.reduction(m))<1e-12,"active path meters match");
 }
 KeyDelay key;key.prepare(3);key.tick(.8);key.clear();for(int i=0;i<4;++i)check(key.tick(0.)==0.,"sidechain history reset");
}
static void testProcessingWidth(){
 using namespace ddstrip;
 for(int n=1;n<=maxChannels;++n){
  check(supportsBusWidths(n,n,0),"disabled key bus");
  check(supportsBusWidths(n,n,1),"mono key bus");
  check(supportsBusWidths(n,n,2),"stereo key bus");
  check(supportsBusWidths(n,n,n),"host expands key with main bus");
  check(!supportsBusWidths(n,n+1,2),"reject unequal main widths");
 }
 check(!supportsBusWidths(maxChannels+1,maxChannels+1,2),"reject oversized main");
 check(!supportsBusWidths(2,2,maxChannels+1),"reject oversized aux");
 check(detectorChannels(0)==0&&detectorChannels(1)==1&&detectorChannels(2)==2&&detectorChannels(16)==2,"only first two key pins feed detector");
 check(activeChannels(0,maxChannels)==1,"mono processing");
 check(activeChannels(1,maxChannels)==2,"stereo processing");
 check(activeChannels(allChannelsChoice,maxChannels)==maxChannels,"all main pins");
 check(activeChannels(15,1)==1,"clamp to negotiated pins");
 if(maxChannels>2){
  const int total=maxChannels,n=2;Engine e;const int delay=e.prepare(48000);Settings p;p.comp=true;p.compThreshold=-18;p.compRatio=4;p.compKnee=0;p.compAttack=.1;
  e.begin(p);
  // Loud audio beyond the selected width must neither trigger compression
  // nor be processed, but must arrive sample-aligned at output.
  for(int i=0;i<delay+200;++i){Frame f{};f[0]=.01;f[1]=-.01;f[2]=.9;f[total-1]=i==0?.8:0.;e.process(Comp,f,n);e.process(Limit,f,n,0.,total);
   check(std::abs(f[0]-(i>=delay?.01:0.))<1e-10,"inactive key excluded");
   check(std::abs(f[2]-(i>=delay?.9:0.))<1e-10,"inactive pin delay only");
   check(std::abs(f[total-1]-(i==delay?.8:0.))<1e-10,"inactive impulse latency");}
  e.prepare(48000);p.comp=false;p.limit=true;p.limitCeiling=-6;e.begin(p);
  for(int i=0;i<delay+100;++i){Frame f{};f[0]=1.2;f[2]=.9;e.process(Limit,f,n,0.,total);if(i>=delay){check(std::abs(f[2]-.9)<1e-10,"limiter excludes inactive");check(std::abs(f[0])<=lin(-6),"active limiter ceiling");}}
 }
}
static void testFilterPlan(){
 using namespace ddstrip;
 std::array<ceq::Coeff,12> target{},normal{},fast{};std::array<ceq::State,12> a{},b{};StereoFilterPlan plan;
 check(sizeof(Frame)==sizeof(double)*maxChannels,"compiled frame capacity");
 plan.begin(fast,target);check(plan.count==0,"unity coefficients skip smoothing");for(bool flag:plan.unity)check(flag,"unity stage detected");
 for(int block=0;block<1500;++block){
  if(block==5)target[4]=ceq::design({true,2500,10,.707,ceq::Type::Bell},48000);
  if(block==750)target[4]={};
  plan.begin(fast,target);
  for(int j=0;j<64;++j){double x=.3*std::sin(2*ceq::pi*1000*(block*64+j)/48000.);double y=x,z=x;
   plan.advance(fast,target,.004);
   for(int i=0;i<12;++i){ceq::approach(normal[i],target[i],.004);y=a[i].tick(y,normal[i]);z=plan.tick(i,b[i],z,fast[i]);}
   check(std::abs(y-z)<1e-8,"optimized filter matches reference during activation/settling");
  }
 }
 check(plan.count==0&&plan.unity[4],"filter returns to idle fast path");
}
static void testCompressorAuto(){using namespace ddstrip;Settings p;p.comp=true;p.compThreshold=-24;p.compRatio=4;p.compKnee=0;p.compAttack=.1;p.compAutoMakeup=true;Engine e;e.prepare(48000,true);e.begin(p);Frame x{};x[0]=.001;e.process(Comp,x,1);check(std::abs(x[0]-.001*lin(9))<1e-12,"auto makeup");p.compAutoMakeup=false;p.compAutoRelease=true;e.prepare(48000,true);e.begin(p);for(int i=0;i<4800;++i){x[0]=1.;e.process(Comp,x,1);}double previous=0.;for(int i=0;i<4800;++i){x[0]=.001;e.process(Comp,x,1);check(x[0]>=previous-1e-12,"auto release monotonic");previous=x[0];}check(previous>.0001&&previous<.001,"auto release recovers");}
static void testCompressorParityControls(){using namespace ddstrip;Settings p;p.comp=true;p.compThreshold=-20;p.compRatio=2;p.compAttack=.1;p.compRelease=1;p.compSoftKnee=false;p.compHighRatio=true;Engine e;e.prepare(48000,true);e.begin(p);Frame f{};for(int i=0;i<4800;++i){f[0]=1.;e.process(Comp,f,1);}check(std::abs(db(f[0])+19.)<.01,"HI ratio override");p.compDryMix=100.;e.begin(p);f[0]=.123;e.process(Comp,f,1);check(f[0]==.123,"dry mix unity");p.compDryMix=0;p.compHold=20;e.prepare(48000,true);e.begin(p);for(int i=0;i<4800;++i){f[0]=1.;e.process(Comp,f,1);}double held=f[0];for(int i=0;i<900;++i){f[0]=.001;e.process(Comp,f,1);check(std::abs(f[0]-.001*held)<1e-10,"hold delays release");}p.compHold=0;p.compAnalysis=100;e.prepare(48000,true);e.begin(p);f[0]=1.;e.process(Comp,f,1);check(f[0]>.99,"RMS detector smooths transient");}
int main(){testCompressorParityControls();testCompressorAuto();using namespace ddstrip;testFilterPlan();testProcessingWidth();testActivePath();testCompMath();testBlockDSP();testPhase2();testLatencySwitch();testLinkedPeak();
 for(int a=0;a<Count;++a)for(int b=0;b<Count;++b){auto o=move(defaultOrder,a,b);check(o[b]==defaultOrder[a],"move");check(unpack(pack(o))==o,"order round-trip");}
 check(unpack(0)==defaultOrder,"invalid order fallback");
 check(!limiterBeforeComp(defaultOrder),"default key undelayed");check(limiterBeforeComp(move(defaultOrder,5,0)),"limiter before compressor key alignment");
 KeyDelay kd;kd.prepare(3);check(kd.tick(.9)==0&&kd.tick(0)==0&&kd.tick(0)==0&&kd.tick(0)==.9,"key delay");kd.prepare(0);check(kd.tick(.5)==.5,"zero key delay");check(std::abs(compReduction(-6,-18,4,0)-9)<1e-9,"ratio");
 for(double sr:{44100.,48000.,96000.,192000.}){
  Engine e;int d=e.prepare(sr);Settings p;e.begin(p);for(int i=0;i<d+3;++i){Frame x{};x[0]=i==0?.5:0;x[maxChannels-1]=i==0?-.3:0;for(int m:defaultOrder)e.process(m,x,maxChannels);check(x[0]==(i==d?.5:0)&&x[maxChannels-1]==(i==d?-.3:0),"bypass delay and channels");}
  p.gate=true;e.prepare(sr);e.begin(p);Frame x{};for(int i=0;i<int(sr);++i){x[0]=.001;e.process(Gate,x,1);}check(x[0]<.00001,"gate close");
  p.comp=true;p.compKnee=0;p.compThreshold=-18;p.compRatio=4;p.compMakeup=0;e.prepare(sr);e.begin(p);for(int i=0;i<int(sr*.2);++i){x[0]=x[1]=.5;e.process(Comp,x,2);}check(std::abs(db(x[0])-(-18+(db(.5)+18)/4))<.02,"compressor steady state");
  // External key controls gain only, not the program audio; all program
  // channels share gain and silence on an external key does not fall back.
  {Settings sc;sc.comp=true;sc.compExternal=true;sc.compThreshold=-18;sc.compRatio=4;sc.compKnee=0;sc.compAttack=.1;
   Engine ext;ext.prepare(sr);ext.begin(sc);Frame f{};const double expected=lin(-compReduction(db(1.),-18,4,0));
   for(int i=0;i<int(sr*.1);++i){f[0]=.01;f[maxChannels-1]=-.02;ext.process(Comp,f,maxChannels,1.);}
   check(std::abs(f[0]-.01*expected)<1e-8&&std::abs(f[maxChannels-1]+.02*expected)<1e-8,"external gain linked");
   check(ext.reduction(Comp)>10,"external gain reduction");
   ext.prepare(sr);ext.begin(sc);f={};f[0]=.9;ext.process(Comp,f,maxChannels,0.);check(std::abs(f[0]-.9)<1e-10,"silent external key");
   ext.prepare(sr);ext.begin(sc);f={};ext.process(Comp,f,maxChannels,1.);check(peak(f,maxChannels)==0,"key never audible");
   sc.compExternal=false;ext.prepare(sr);ext.begin(sc);f[0]=.01;ext.process(Comp,f,maxChannels,1.);check(std::abs(f[0]-.01)<1e-10,"internal ignores key");
  }
  p.tools=true;e.prepare(sr);e.begin(p);for(int i=0;i<int(sr*.2);++i){x[0]=.5*std::sin(2*ceq::pi*9000*i/sr);e.process(Tools,x,1);check(std::isfinite(x[0]),"deesser finite");}check(e.reduction(Tools)>3,"deesser reduction");
  p.sat=true;e.prepare(sr);e.begin(p);for(int i=0;i<1000;++i){x[0]=std::sin(2*ceq::pi*1000*i/sr);e.process(Sat,x,1);check(std::isfinite(x[0]),"saturation finite");}
  Limiter l;int ld=l.prepare(sr);l.configure(true,6,-1,100,sr);TruePeakModel model;std::vector<Frame> history;history.reserve(6000+ld);
  double maxPeak=0;for(int i=0;i<6000+ld;++i){Frame f{};f[0]=1.4*std::sin(2*ceq::pi*.225*i+.7);f[1]=i%77==0?2.0:.8*std::sin(2*ceq::pi*.39*i+.31);l.process(f,2);history.push_back(f);for(int ch=0;ch<2;++ch)for(int phase=0;phase<4;++phase){double z=0;for(int j=0;j<TruePeakModel::taps&&j<=i;++j)z+=model.h[phase][j]*history[i-j][ch];maxPeak=std::max(maxPeak,std::abs(z));}}
  check(maxPeak<=lin(-1)+1e-9,"4x interpolated ceiling");check(maxPeak>0.05,"limiter nonzero");
  // Independent, longer 8x reconstruction for these test signals (not a
  // substitute for external ITU/EBU conformance testing).
  double peak8=0;for(int p8=0;p8<8;++p8){std::array<double,48> h{};double sum=0;for(int j=0;j<48;++j){double d8=j-(24.-p8/8.);double z=d8/24.;double w=std::abs(z)>=1.?0.:.42+.5*std::cos(ceq::pi*z)+.08*std::cos(2.*ceq::pi*z);h[j]=(std::abs(d8)<1e-9?1.:std::sin(ceq::pi*d8)/(ceq::pi*d8))*w;sum+=h[j];}for(auto& v:h)v/=sum;for(int i=47;i<int(history.size());++i)for(int ch=0;ch<2;++ch){double v=0;for(int j=0;j<48;++j)v+=h[j]*history[i-j][ch];peak8=std::max(peak8,std::abs(v));}}check(peak8<=lin(-1)+.003,"independent 8x reconstruction");
  // Low-level signal should not fade in at playback start.
  Limiter clean;int cd=clean.prepare(sr);clean.configure(true,0,-1,100,sr);for(int i=0;i<cd+10;++i){Frame f{};f[0]=.05;clean.process(f,1);if(i>=cd)check(std::abs(f[0]-.05)<1e-10,"clean low-level delay");}
 }
 std::cout<<"PASS: order, bypass/PDC, capacity-specific routing, gate, comp, deesser, saturation and 4x true peak ceiling\n";
}

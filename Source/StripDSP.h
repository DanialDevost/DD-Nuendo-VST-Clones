#pragma once
// Independently designed channel-strip DSP. No allocations during processing.
#include "EQCore.h"
#include <cstdint>
#include <vector>
#include <type_traits>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define DDSTRIP_SSE2 1
#endif
namespace ddstrip {
enum Module : int { Gate, Comp, Eq, Tools, Sat, Limit, Count };
// Compile the same DSP at two capacities; all algorithm settings are shared.
#ifndef DDSTRIP_STEREO_ONLY
constexpr int maxChannels=ceq::channels;
#else
constexpr int maxChannels=2;
#endif
using Frame=std::array<double,maxChannels>;
// Choice indices 0..15 correspond to 1..16 channels; index 16 follows
// the negotiated main bus. Never infer width from silence.
constexpr int allChannelsChoice=16;
// REAPER may propose the same width for every VST3 input bus. Accept the
// widened auxiliary arrangement but use only its first two detector pins.
inline bool supportsBusWidths(int in,int out,int key){
 return in>=1&&in<=maxChannels&&out==in&&key>=0&&key<=maxChannels;
}
inline int detectorChannels(int available){return std::clamp(available,0,2);}
inline int activeChannels(int choice,int available){
 return std::min(std::clamp(available,0,maxChannels),choice==allChannelsChoice?maxChannels:std::clamp(choice+1,1,maxChannels));
}

// A block-level plan avoids re-smoothing constant coefficients and skips
// the five multiplies of a unity biquad while preserving its input/output
// history for the next automation transition. Shared by both editions.
struct StereoFilterPlan {
 std::array<bool,12> unity{};
 std::array<int,12> moving{};int count=0;
 static bool equal(ceq::Coeff a,ceq::Coeff b){return a.b0==b.b0&&a.b1==b.b1&&a.b2==b.b2&&a.a1==b.a1&&a.a2==b.a2;}
 static bool close(ceq::Coeff a,ceq::Coeff b){constexpr double eps=1e-13;return std::abs(a.b0-b.b0)<eps&&std::abs(a.b1-b.b1)<eps&&std::abs(a.b2-b.b2)<eps&&std::abs(a.a1-b.a1)<eps&&std::abs(a.a2-b.a2)<eps;}
 void begin(std::array<ceq::Coeff,12>& current,const std::array<ceq::Coeff,12>& target){
  count=0;for(int i=0;i<12;++i){if(close(current[i],target[i]))current[i]=target[i];const bool same=equal(current[i],target[i]);unity[i]=same&&equal(current[i],ceq::Coeff{});if(!same)moving[count++]=i;}
 }
 void advance(std::array<ceq::Coeff,12>& current,const std::array<ceq::Coeff,12>& target,double a)const{
  for(int j=0;j<count;++j){int i=moving[j];ceq::approach(current[i],target[i],a);}
 }
 double tick(int i,ceq::State& st,double x,ceq::Coeff c)const{
  if(!unity[i])return st.tick(x,c);
  st.x2=st.x1;st.y2=st.y1;st.x1=st.y1=x;return x;
 }
};
// Stable filters are applied to planar double blocks. Preserve exactly the
// last two input/output samples of unity stages for later automation.
template<class T> inline void filterBlock(T* x,int count,ceq::State& st,ceq::Coeff c,bool unity){
 if(count<=0)return;
 if(unity){if(count>1){st.x2=st.y2=x[count-2];}else{st.x2=st.x1;st.y2=st.y1;}st.x1=st.y1=x[count-1];return;}
 double x1=st.x1,x2=st.x2,y1=st.y1,y2=st.y2;
 for(int j=0;j<count;++j){const double v=x[j],y=c.b0*v+c.b1*x1+c.b2*x2-c.a1*y1-c.a2*y2;x2=x1;x1=v;y2=y1;y1=y;x[j]=T(y);}
 st={x1,x2,y1,y2};
}
template<class T> inline void linkedPeaks(T* const* x,int n,int count,T* out){
 if(n<=0){std::fill(out,out+count,T(0));return;}
 int j=0;
#ifdef DDSTRIP_SSE2
 if constexpr(std::is_same_v<T,float>){
  const auto mask=_mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
  for(;j+3<count;j+=4){auto p=_mm_setzero_ps();for(int ch=0;ch<n;++ch)p=_mm_max_ps(_mm_and_ps(_mm_loadu_ps(x[ch]+j),mask),p);_mm_storeu_ps(out+j,p);}
 }else{
  const auto mask=_mm_castsi128_pd(_mm_set_epi32(0x7fffffff,-1,0x7fffffff,-1));
  for(;j+1<count;j+=2){auto p=_mm_setzero_pd();for(int ch=0;ch<n;++ch)p=_mm_max_pd(_mm_and_pd(_mm_loadu_pd(x[ch]+j),mask),p);_mm_storeu_pd(out+j,p);}
 }
#endif
 for(;j<count;++j){T p=0;for(int ch=0;ch<n;++ch)p=std::max(p,std::abs(x[ch][j]));out[j]=p;}
}
inline void multiplyBlock(double* x,const double* g,int count){
 int j=0;
#ifdef DDSTRIP_SSE2
 for(;j+1<count;j+=2)_mm_storeu_pd(x+j,_mm_mul_pd(_mm_loadu_pd(x+j),_mm_loadu_pd(g+j)));
#endif
 for(;j<count;++j)x[j]*=g[j];
}
inline void multiplyBlock(float* x,const float* g,int count){
 int j=0;
#ifdef DDSTRIP_SSE2
 for(;j+3<count;j+=4)_mm_storeu_ps(x+j,_mm_mul_ps(_mm_loadu_ps(x+j),_mm_loadu_ps(g+j)));
#endif
 for(;j<count;++j)x[j]*=g[j];
}
inline void filterStereoBlock(float* l,float* r,int count,ceq::State& ls,ceq::State& rs,ceq::Coeff c,bool unity){
 filterBlock(l,count,ls,c,unity);filterBlock(r,count,rs,c,unity);
}
inline void filterStereoBlock(double* l,double* r,int count,ceq::State& ls,ceq::State& rs,ceq::Coeff c,bool unity){
 if(unity||count<=0){filterBlock(l,count,ls,c,unity);filterBlock(r,count,rs,c,unity);return;}
#ifdef DDSTRIP_SSE2
 auto x1=_mm_set_pd(rs.x1,ls.x1),x2=_mm_set_pd(rs.x2,ls.x2),y1=_mm_set_pd(rs.y1,ls.y1),y2=_mm_set_pd(rs.y2,ls.y2);
 const auto b0=_mm_set1_pd(c.b0),b1=_mm_set1_pd(c.b1),b2=_mm_set1_pd(c.b2),a1=_mm_set1_pd(c.a1),a2=_mm_set1_pd(c.a2);
 for(int j=0;j<count;++j){const auto v=_mm_set_pd(r[j],l[j]);const auto y=_mm_sub_pd(_mm_sub_pd(_mm_add_pd(_mm_add_pd(_mm_mul_pd(b0,v),_mm_mul_pd(b1,x1)),_mm_mul_pd(b2,x2)),_mm_mul_pd(a1,y1)),_mm_mul_pd(a2,y2));x2=x1;x1=v;y2=y1;y1=y;_mm_store_sd(l+j,y);_mm_storeh_pd(r+j,y);}
 double v[2];_mm_storeu_pd(v,x1);ls.x1=v[0];rs.x1=v[1];_mm_storeu_pd(v,x2);ls.x2=v[0];rs.x2=v[1];_mm_storeu_pd(v,y1);ls.y1=v[0];rs.y1=v[1];_mm_storeu_pd(v,y2);ls.y2=v[0];rs.y2=v[1];
#else
 filterBlock(l,count,ls,c,false);filterBlock(r,count,rs,c,false);
#endif
}
using Order=std::array<int,Count>;
constexpr Order defaultOrder{Gate,Comp,Eq,Tools,Sat,Limit};
inline int pack(Order a){int x=0;for(int i=0;i<Count;++i)x|=(a[i]&7)<<(3*i);return x;}
inline Order unpack(int x){Order a{};int used=0;for(int i=0;i<Count;++i){int m=(x>>(3*i))&7;if(m>=Count||(used&(1<<m)))return defaultOrder;a[i]=m;used|=1<<m;}return a;}
inline Order move(Order a,int from,int to){if(from<0||from>=Count||to<0||to>=Count)return a;int m=a[from];if(from<to)for(int i=from;i<to;++i)a[i]=a[i+1];else for(int i=from;i>to;--i)a[i]=a[i-1];a[to]=m;return a;}
inline double lin(double db){return std::pow(10.,db/20.);}
inline double db(double g){return 20.*std::log10(std::max(1e-12,g));}
inline double pole(double ms,double sr){return 1.-std::exp(-1./(std::max(.01,ms)*.001*sr));}
inline double peak(const Frame& x,int n){double v=0;for(int ch=0;ch<n;++ch)v=std::max(v,std::abs(x[ch]));return v;}
inline double compReduction(double level,double threshold,double ratio,double knee){double over=level-threshold;double slope=1.-1./std::max(1.,ratio);if(knee<=0)return std::max(0.,over)*slope;if(over<=-knee*.5)return 0;if(over>=knee*.5)return over*slope;double v=over+knee*.5;return slope*v*v/(2.*knee);}
// Exact original gain curve, with a linear threshold early-out and cached
// constants. Above the knee the dB formula reduces to one power operation.
struct CompCurve {
 double threshold=-18,slope=.75,knee=6,lower=0,upper=0,scale=1,kneeScale=0;
 static constexpr int tableSize=1024;
 std::array<double,tableSize+1> mantissa{};
 std::array<double,2048> exponent{};
 double cachedSlope=-1;
 static constexpr int kneeSize=2048;
 std::array<double,kneeSize+1> kneeTable{};double kneeInv=0.;double lastKnee=-1,lastKneeSlope=-1;
 void buildTable(){
  if(cachedSlope==slope)return;cachedSlope=slope;
  for(int i=0;i<=tableSize;++i)mantissa[i]=std::pow(1.+double(i)/tableSize,-slope);
  const double step=std::exp2(-slope);exponent[1023]=1.;for(int i=1024;i<2048;++i)exponent[i]=exponent[i-1]*step;for(int i=1022;i>=0;--i)exponent[i]=exponent[i+1]/step;
 }
 double fastPower(double x)const{
  // frexp keeps the approximation uniformly accurate across detector levels.
  if(!std::isfinite(x))return std::pow(x,-slope);
  int e=0;const double m=std::frexp(x,&e)*2.;const int k=e-1+1023;
  if(k<0||k>=2048)return std::pow(x,-slope);
  const double u=(m-1.)*tableSize;const int i=std::min(tableSize-1,int(u));
  return exponent[k]*(mantissa[i]+(mantissa[i+1]-mantissa[i])*(u-i));
 }
 void configure(double th,double ratio,double k){
  threshold=th;slope=1.-1./std::max(1.,ratio);knee=std::max(0.,k);
  lower=lin(threshold-knee*.5);upper=lin(threshold+knee*.5);
  scale=lin(threshold*slope);kneeScale=knee>0?slope/(2.*knee):0.;buildTable();
  kneeInv=upper>lower?kneeSize/(upper-lower):0.;
  if(knee>0&&(lastKnee!=knee||lastKneeSlope!=slope)){lastKnee=knee;lastKneeSlope=slope;const double span=lin(knee)-1.;for(int i=0;i<=kneeSize;++i){const double v=db(1.+span*double(i)/kneeSize);kneeTable[i]=lin(-kneeScale*v*v);}}
 }
 double gain(double detector,bool fast=false)const{
  detector=std::max(1e-12,detector);
  if(slope==0.||detector<=lower)return 1.;
  if(detector>=upper)return scale*(fast?fastPower(detector):std::pow(detector,-slope));
  if(fast&&kneeInv>0.){const double u=std::clamp((detector-lower)*kneeInv,0.,double(kneeSize));const int i=std::min(kneeSize-1,int(u));return kneeTable[i]+(kneeTable[i+1]-kneeTable[i])*(u-i);}
  const double v=db(detector)-threshold+knee*.5;
  return lin(-kneeScale*v*v);
 }
};
struct Settings{
 bool gate=false,comp=false,tools=false,sat=false,limit=false,compExternal=false,compAutoRelease=false,compAutoMakeup=false,compSoftKnee=true,compHighRatio=false;
 double gateThreshold=-45,gateRange=60,gateAttack=2,gateHold=50,gateRelease=150;
 double compThreshold=-18,compRatio=4,compAttack=10,compRelease=100,compKnee=6,compMakeup=0,compHold=0,compAnalysis=0,compDryMix=0;
 double deFreq=6500,deThreshold=-25,deRange=12,deAttack=1,deRelease=60;
 double satDrive=6,satMix=100,satOutput=0;
 double limitInput=0,limitCeiling=-1,limitRelease=100;
};
// Disabled processors never enter the per-sample processing plan.
enum Step : int { DelayOnly=Count, EqHistory };
struct ActivePath {
 std::array<int,Count> steps{};int count=0;
 static ActivePath make(const Order& path,const Settings& p,bool eqActive){
  ActivePath a;
  for(int m:path){int step=-1;switch(m){
   case Gate:if(p.gate)step=Gate;break;
   case Comp:if(p.comp)step=Comp;break;
   case Eq:step=eqActive?int(Eq):int(EqHistory);break;
   case Tools:if(p.tools)step=Tools;break;
   case Sat:if(p.sat)step=Sat;break;
   case Limit:step=p.limit?int(Limit):int(DelayOnly);break;
   default:break;
  }if(step>=0)a.steps[a.count++]=step;}return a;
 }
};
// Four phases of a normalized 16-tap windowed-sinc interpolation model.
// At phase 0 the reconstruction is exactly a delayed original sample.
struct TruePeakModel{
 static constexpr int taps=16,phases=4;
 std::array<std::array<double,taps>,phases> h{};
 TruePeakModel(){h[0][8]=1.;for(int p=1;p<phases;++p){double sum=0;for(int j=0;j<taps;++j){double d=j-(8.-p*.25);double sinc=std::sin(ceq::pi*d)/(ceq::pi*d);double z=d/8.;double w=std::abs(z)>=1.?0.:.42+.5*std::cos(ceq::pi*z)+.08*std::cos(2.*ceq::pi*z);h[p][j]=sinc*w;sum+=h[p][j];}for(auto& v:h[p])v/=sum;}}
};
// Linked lookahead limiter. In addition to the measured interpolated peak,
// use positive/negative lobe bounds, which remain safe for any nonnegative
// time-varying gain no larger than the computed ceiling / bound.
class Limiter{
 struct Entry{std::uint64_t i=0;double v=0;};
 TruePeakModel model;
 std::vector<Frame> ring;
 std::vector<Entry> queue;
 std::uint64_t frame=0,head=0,tail=0;
 int delay=0,warm=0,lastActive=-1;
 double gain=1,release=1,input=1,ceiling=1;
 bool on=false,wasOn=false;
public:
 int prepare(double sr,bool zero=false){const int full=std::max(TruePeakModel::taps,int(std::ceil(sr*.005)));ring.assign(std::size_t(full+1),Frame{});queue.assign(std::size_t(full+2),Entry{});delay=zero?0:full;frame=head=tail=0;warm=0;lastActive=-1;gain=1;on=wasOn=false;return delay;}
 void setZero(bool zero){if(ring.empty())return;const int next=zero?0:int(ring.size())-1;if(delay==next)return;delay=next;std::fill(ring.begin(),ring.end(),Frame{});frame=head=tail=0;warm=0;lastActive=-1;gain=1;wasOn=false;}
 int latency()const{return delay;}
 void configure(bool active,double inDb,double ceilDb,double rel,double sr){on=active;if(active){input=lin(inDb);ceiling=lin(ceilDb-.1);release=pole(rel,sr);}}
 // Same ring and latency as the active limiter, no peak detection or gain.
 void delayOnly(Frame& x,int total){
  if(ring.empty()||delay==0)return;
  if(wasOn){head=tail=0;wasOn=false;gain=1;warm=0;}lastActive=-1;
  const auto cap=ring.size(),write=std::size_t(frame%cap),read=(write+1==cap?0:write+1);
  for(int ch=0;ch<total;++ch){const double in=x[ch];x[ch]=ring[read][ch];ring[write][ch]=in;}++frame;
 }
 // No frame construction or division in the inner loop. Same ring layout
 // as sample processing, so switching paths preserves delay history.
 template<class T> void delayBlock(T* const* x,int n,int count){
  if(ring.empty()||delay==0||count<=0)return;
  if(wasOn){head=tail=0;wasOn=false;gain=1;warm=0;}lastActive=-1;
  const auto cap=ring.size();auto w=std::size_t(frame%cap);
  for(int j=0;j<count;++j){const auto r=w+1==cap?0:w+1;for(int ch=0;ch<n;++ch){const double in=x[ch][j];x[ch][j]=T(ring[r][ch]);ring[w][ch]=in;}w=r;}
  frame+=std::uint64_t(count);
 }
 double processGain(Frame& x,int n,int total=-1){
  if(ring.empty()||delay==0)return 1.;
  n=std::clamp(n,0,maxChannels);total=total<0?n:std::clamp(total,n,maxChannels);
  if(!on){delayOnly(x,total);return 1.;}
  // The ring carries the entire host main bus. Only the active subset
  // participates in detection and gain reduction; remaining pins are delay-only.
  const bool widthChanged=lastActive>=0&&lastActive!=n;lastActive=n;
  const auto cap=ring.size();ring[frame%cap]=x;
  Frame out{};if(frame>=std::uint64_t(delay))out=ring[(frame-delay)%cap];
  if(!wasOn||widthChanged){head=tail=0;gain=input;warm=frame>0?delay:0;wasOn=true;}
  double bound=peak(x,n);
  // Each phase covers the previous sixteen input samples. Use signed sums
  // rather than total absolute energy to reduce unnecessary attenuation.
  std::array<const Frame*,TruePeakModel::taps> past{};for(int j=0;j<TruePeakModel::taps;++j)if(frame>=std::uint64_t(j))past[j]=&ring[(frame-j)%cap];
  for(int ch=0;ch<n;++ch)for(int p=1;p<TruePeakModel::phases;++p){
   double positive=0,negative=0;
   for(int j=0;j<TruePeakModel::taps;++j){if(!past[j])continue;double v=model.h[p][j]*(*past[j])[ch];if(v>=0)positive+=v;else negative-=v;}
   bound=std::max(bound,std::max(positive,negative));
  }
  const auto earliest=frame>=std::uint64_t(delay)?frame-delay:0;
  const auto qc=queue.size();while(head<tail&&queue[head%qc].i<earliest)++head;
  while(head<tail&&queue[(tail-1)%qc].v<=bound)--tail;
  queue[tail%qc]={frame,bound};++tail;
  double target=std::min(input,ceiling/std::max(1e-12,queue[head%qc].v));
  // Immediate downwards action, smooth release. Lookahead allows every
  // sample contributing to a future interpolated peak to be attenuated.
  if(warm>0){--warm;gain=0;}else if(gain==0.||target<gain)gain=target;else gain+=(target-gain)*release;
  for(int ch=0;ch<n;++ch)x[ch]=out[ch]*gain;
  for(int ch=n;ch<total;++ch)x[ch]=out[ch];
  ++frame;return warm?1.:std::min(1.,std::max(1e-12,gain)/input);
 }
 // Preserve the standalone dB-returning API for callers and tests.
 double process(Frame& x,int n,int total=-1){return -db(processGain(x,n,total));}
};
// Match the external key to the program timeline when LIMIT precedes COMP.
// Stores detector magnitude only; never sends key audio into the program.
class KeyDelay {
 std::vector<double> ring;std::size_t pos=0;
public:
 void prepare(int samples){ring.assign(std::size_t(std::max(0,samples)),0.);pos=0;}
 void clear(){std::fill(ring.begin(),ring.end(),0.);pos=0;}
 double tick(double key){if(ring.empty())return key;double delayed=ring[pos];ring[pos]=key;if(++pos==ring.size())pos=0;return delayed;}
};
inline bool limiterBeforeComp(const Order& path){for(int m:path){if(m==Limit)return true;if(m==Comp)return false;}return false;}
class Engine {
 double sr=48000;Settings p{};bool configured=false;
 double gateGain=1,compGain=1,deGain=1,compHistory=0.,autoFast=0.,autoSlow=0.,historyAttack=0.,historyRelease=0.,compRms=0.,rmsPole=0.,analysisMix=0.,dryMix=0.;int compHoldSamples=0,compHoldLeft=0;
 bool gateOpen=true;int hold=0;
 double gateAtk=1,gateRel=1,gateFloor=1,gateThresh=0,gateClose=0;
 double compAtk=1,compRel=1,makeup=1,deAtk=1,deRel=1,deThresh=0;CompCurve curve;
 double satDrive=1,satMix=1,satOut=1,dcPole=0;
 ceq::Coeff deHP{};std::array<ceq::State,maxChannels> deState{};
 std::array<double,maxChannels> dcX{},dcY{};
 Limiter limiter;
 std::array<double,Count> minGain{};
 void meterGain(int m,double v){minGain[m]=std::min(minGain[m],v);}
 double analyzeComp(double peak){if(analysisMix<=0.)return peak;compRms+=(peak*peak-compRms)*rmsPole;return peak*(1.-analysisMix)+std::sqrt(std::max(0.,compRms))*analysisMix;}
 double appliedComp()const{return dryMix+(1.-dryMix)*compGain*makeup;}
 void advanceComp(double target){double rel=compRel;if(p.compAutoRelease){const double demand=1.-target;compHistory+=(demand-compHistory)*(demand>compHistory?historyAttack:historyRelease);const double weight=std::clamp(compHistory/.35,0.,1.);rel=autoFast+(autoSlow-autoFast)*weight;}if(target<compGain){compHoldLeft=compHoldSamples;compGain+=(target-compGain)*compAtk;}else if(compHoldLeft>0){--compHoldLeft;}else compGain+=(target-compGain)*rel;}
public:
 int prepare(double sampleRate,bool zero=false){configured=false;p={};sr=std::max(1000.,sampleRate);gateGain=compGain=deGain=1;compHistory=compRms=0.;compHoldLeft=0;rmsPole=pole(10.,sr);historyAttack=pole(80,sr);historyRelease=pole(300,sr);gateOpen=true;hold=0;deState={};dcX={};dcY={};minGain.fill(1.);return limiter.prepare(sr,zero);}
 void begin(const Settings& input){Settings s=input;if(s.compHighRatio)s.compRatio=20.;if(!s.compSoftKnee)s.compKnee=0.;
  if(!s.gate){gateGain=1;gateOpen=true;hold=0;}if(!s.comp){compGain=1;compHistory=compRms=0.;compHoldLeft=0;}else if(!p.comp||s.compAnalysis!=p.compAnalysis){compRms=0.;}else if(s.compAutoRelease!=p.compAutoRelease)compHistory=0.;
  if(!s.tools){deGain=1;if(p.tools)deState={};}if(!s.sat&&p.sat){dcX={};dcY={};}
  if(s.gate&&(!configured||!p.gate||s.gateAttack!=p.gateAttack||s.gateRelease!=p.gateRelease||s.gateRange!=p.gateRange||s.gateThreshold!=p.gateThreshold)){
   gateAtk=pole(s.gateAttack,sr);gateRel=pole(s.gateRelease,sr);gateFloor=lin(-s.gateRange);gateThresh=lin(s.gateThreshold);gateClose=lin(s.gateThreshold-3);}
  if(s.comp&&(!configured||!p.comp||s.compAttack!=p.compAttack||s.compRelease!=p.compRelease||s.compMakeup!=p.compMakeup||s.compAutoMakeup!=p.compAutoMakeup||s.compThreshold!=p.compThreshold||s.compRatio!=p.compRatio||s.compKnee!=p.compKnee)){
   compAtk=pole(s.compAttack,sr);compRel=pole(s.compRelease,sr);autoFast=pole(5.,sr);autoSlow=pole(350.,sr);makeup=lin(s.compMakeup+(s.compAutoMakeup?.5*compReduction(0.,s.compThreshold,s.compRatio,s.compKnee):0.));}
  if(s.comp&&(!configured||!p.comp||s.compThreshold!=p.compThreshold||s.compRatio!=p.compRatio||s.compKnee!=p.compKnee))curve.configure(s.compThreshold,s.compRatio,s.compKnee);
  if(s.tools&&(!configured||!p.tools||s.deAttack!=p.deAttack||s.deRelease!=p.deRelease||s.deThreshold!=p.deThreshold||s.deFreq!=p.deFreq)){
   deAtk=pole(s.deAttack,sr);deRel=pole(s.deRelease,sr);deThresh=lin(s.deThreshold);deHP=ceq::design({true,s.deFreq,0,.70710678,ceq::Type::HighPass},sr);}
  if(s.sat&&(!configured||!p.sat||s.satDrive!=p.satDrive||s.satMix!=p.satMix||s.satOutput!=p.satOutput)){
   satDrive=lin(s.satDrive);satMix=std::clamp(s.satMix*.01,0.,1.);satOut=lin(s.satOutput);dcPole=std::exp(-2.*ceq::pi*10./sr);}
  if(!configured||s.limit!=p.limit||(s.limit&&(s.limitInput!=p.limitInput||s.limitCeiling!=p.limitCeiling||s.limitRelease!=p.limitRelease)))limiter.configure(s.limit,s.limitInput,s.limitCeiling,s.limitRelease,sr);
  if(s.comp){analysisMix=std::clamp(s.compAnalysis*.01,0.,1.);dryMix=std::clamp(s.compDryMix*.01,0.,1.);compHoldSamples=int(std::clamp(s.compHold,0.,5000.)*.001*sr);compHoldLeft=std::min(compHoldLeft,compHoldSamples);}
  p=s;configured=true;minGain.fill(1.);
 }
 void setZero(bool zero){limiter.setZero(zero);}
 void delayOnly(Frame& x,int total){limiter.delayOnly(x,total);}
 template<class T> void delayBlock(T* const* x,int n,int count){limiter.delayBlock(x,n,count);}
 double reduction(int m)const{return minGain[m]>=1.?0.:std::clamp(-db(minGain[m]),0.,60.);}
 void clearChannels(int from,int to){for(int ch=std::max(0,from);ch<std::min(to,maxChannels);++ch){deState[ch]={};dcX[ch]=dcY[ch]=0.;}}
 // Linked envelope computed sample-accurately, then applied in packed
 // operations to each planar channel. Workspace is allocated by prepareToPlay.
 template<class T> void compressBlock(T* const* x,int n,int count,const double* key,T* gains,bool fast=false){
  if(!p.comp){compGain=1;return;}
  if(!p.compExternal)linkedPeaks(x,n,count,gains);
  for(int j=0;j<count;++j){const double detector=p.compExternal?(key?std::max(0.,key[j]):0.):double(gains[j]);
   const double target=curve.gain(analyzeComp(detector),fast);advanceComp(target);gains[j]=T(appliedComp());meterGain(Comp,compGain);}
  for(int ch=0;ch<n;++ch)multiplyBlock(x[ch],gains,count);
 }
 template<class T> void moduleBlock(int m,T* const* x,int n,int count){
  for(int j=0;j<count;++j){Frame f{};for(int ch=0;ch<n;++ch)f[ch]=x[ch][j];process(m,f,n);for(int ch=0;ch<n;++ch)x[ch][j]=T(f[ch]);}
 }
 void process(int m,Frame& x,int n,double externalPeak=0.,int total=-1){
  switch(m){
   case Gate:{
    if(!p.gate){gateGain=1;gateOpen=true;hold=0;break;}
    double v=peak(x,n);if(v>=gateThresh||(gateOpen&&v>=gateClose)){gateOpen=true;hold=int(p.gateHold*.001*sr);}else if(hold>0)--hold;else gateOpen=false;
    double t=gateOpen?1.:gateFloor;gateGain+=(t-gateGain)*(t>gateGain?gateAtk:gateRel);
    for(int ch=0;ch<n;++ch)x[ch]*=gateGain;meterGain(Gate,gateGain);break;}
   case Comp:{
    if(!p.comp){compGain=1;break;}
    const double detector=p.compExternal?std::max(0.,externalPeak):peak(x,n);
    const double t=curve.gain(analyzeComp(detector));
    advanceComp(t);
    const double applied=appliedComp();for(int ch=0;ch<n;++ch)x[ch]*=applied;meterGain(Comp,compGain);break;}
   case Tools:{
    if(!p.tools){deGain=1;break;}
    Frame hi{};for(int ch=0;ch<n;++ch)hi[ch]=deState[ch].tick(x[ch],deHP);
    const double detector=peak(hi,n);const double t=detector<=deThresh?1.:lin(-std::min(p.deRange,db(detector/deThresh)));
    deGain+=(t-deGain)*(t<deGain?deAtk:deRel);
    for(int ch=0;ch<n;++ch)x[ch]+=hi[ch]*(deGain-1.);meterGain(Tools,deGain);break;}
   case Sat:{
    if(!p.sat)break;
    constexpr double bias=.18;const double origin=std::tanh(bias),normal=1./(1.-origin*origin);
    for(int ch=0;ch<n;++ch){double shaped=(std::tanh(x[ch]*satDrive+bias)-origin)*normal;double wet=shaped-dcX[ch]+dcPole*dcY[ch];dcX[ch]=shaped;dcY[ch]=wet;x[ch]=((1.-satMix)*x[ch]+satMix*wet)*satOut;}break;}
   case Limit:meterGain(Limit,limiter.processGain(x,n,total));break;
   default:break;
  }
 }
};
}

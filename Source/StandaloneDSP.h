#pragma once
#include "StripDSP.h"
namespace ddpre {
 inline std::array<ceq::Coeff,4> cutStages(bool on,bool highPass,double hz,double sr,int choice){
  std::array<ceq::Coeff,4> c{};if(!on)return c;
  sr=std::max(1000.,sr);hz=std::clamp(hz,10.,sr*.49);
  const int orders[]={1,2,4,6,8};const int n=orders[std::clamp(choice,0,4)];
  if(n==1){const double k=std::tan(ceq::pi*hz/sr),a=(k-1)/(k+1),b=highPass?1/(1+k):k/(1+k);c[0]={b,highPass?-b:b,0,a,0};return c;}
  for(int i=0;i<n/2;++i){const double q=1/(2*std::cos(ceq::pi*(2*i+1)/(2*n)));
   c[i]=ceq::design({true,hz,0,q,highPass?ceq::Type::HighPass:ceq::Type::LowPass},sr);}
  return c;
 }

using Key=std::array<float,9>;
// global, LC enable, HC enable, LC Hz, HC Hz, LC slope, HC slope, gain, polarity
inline std::array<ceq::Coeff,12> design(const Key& k,double sr){
 std::array<ceq::Coeff,12> c{};if(k[0]>.5f){auto lc=cutStages(k[1]>.5f,true,k[3],sr,int(k[5]));auto hc=cutStages(k[2]>.5f,false,k[4],sr,int(k[6]));std::copy(lc.begin(),lc.end(),c.begin());std::copy(hc.begin(),hc.end(),c.begin()+4);}return c;
}
inline double gain(const Key& k){return k[0]>.5f?ddstrip::lin(k[7])*(k[8]>.5f?-1.:1.):1.;}
}
// Cached filter design, stable block processing, smooth coefficient transitions.
namespace ddstandalone {
template<int N> struct Engine {
 std::array<ceq::Coeff,12> current{},target{};
 std::array<std::array<ceq::State,16>,N> state{};
 ddstrip::StereoFilterPlan plan;double level=1.,wanted=1.,alpha=1.;int width=0;
 void prepare(double sr,const std::array<ceq::Coeff,12>& c,double g){current=target=c;state={};level=wanted=g;alpha=ddstrip::pole(5.,sr);width=0;plan.begin(current,target);}
 void set(const std::array<ceq::Coeff,12>& c,double g){target=c;wanted=g;plan.begin(current,target);}
 template<class T> void run(T* const* x,int n,int count){
 if(n!=width){for(auto& stage:state)for(int ch=std::min(n,width);ch<std::max(n,width);++ch)stage[ch]={};width=n;}
 if(count<=0)return;
 if(plan.count)plan.begin(current,target);
 if(std::abs(level-wanted)<1e-13)level=wanted;
 if(plan.count==0&&level==wanted){
 if(level!=1.)for(int ch=0;ch<n;++ch)for(int j=0;j<count;++j)x[ch][j]=T(x[ch][j]*level);
 for(int i=0;i<N;++i){if(plan.unity[i]){for(int ch=0;ch<n;++ch)ddstrip::filterBlock(x[ch],count,state[i][ch],current[i],true);continue;}if(n==2)ddstrip::filterStereoBlock(x[0],x[1],count,state[i][0],state[i][1],current[i],false);else for(int ch=0;ch<n;++ch)ddstrip::filterBlock(x[ch],count,state[i][ch],current[i],false);}return;}
 for(int j=0;j<count;++j){level+=(wanted-level)*alpha;plan.advance(current,target,alpha);for(int ch=0;ch<n;++ch){double v=x[ch][j]*level;for(int i=0;i<N;++i)v=plan.tick(i,state[i][ch],v,current[i]);x[ch][j]=T(v);}}
 }
};
}

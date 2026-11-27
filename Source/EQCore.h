#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
namespace ceq {
constexpr int bands=4, channels=16;
constexpr double pi=3.14159265358979323846;
enum class Type { Bell, LowShelf, HighShelf, HighPass, LowPass };
struct Band {bool enabled=false; double hz=1000, db=0, q=.707; Type type=Type::Bell;};
struct Coeff {double b0=1,b1=0,b2=0,a1=0,a2=0;};
inline Coeff design(Band p,double sr) {
 if(!p.enabled) return {};
 sr=std::max(sr,1000.0); const double f=std::clamp(p.hz,10.0,sr*.49), q=std::clamp(p.q,.1,10.0), A=std::pow(10.,std::clamp(p.db,-24.,24.)/40.), w=2*pi*f/sr,c=std::cos(w),s=std::sin(w),alpha=s/(2*q);
 double b0,b1,b2,a0,a1,a2;
 switch(p.type){
 case Type::Bell: b0=1+alpha*A;b1=-2*c;b2=1-alpha*A;a0=1+alpha/A;a1=-2*c;a2=1-alpha/A;break;
 case Type::HighPass: b0=(1+c)/2;b1=-(1+c);b2=b0;a0=1+alpha;a1=-2*c;a2=1-alpha;break;
 case Type::LowPass: b0=(1-c)/2;b1=1-c;b2=b0;a0=1+alpha;a1=-2*c;a2=1-alpha;break;
 case Type::LowShelf:{const double t=2*std::sqrt(A)*alpha;b0=A*((A+1)-(A-1)*c+t);b1=2*A*((A-1)-(A+1)*c);b2=A*((A+1)-(A-1)*c-t);a0=(A+1)+(A-1)*c+t;a1=-2*((A-1)+(A+1)*c);a2=(A+1)+(A-1)*c-t;break;}
 default:{const double t=2*std::sqrt(A)*alpha;b0=A*((A+1)+(A-1)*c+t);b1=-2*A*((A-1)+(A+1)*c);b2=A*((A+1)+(A-1)*c-t);a0=(A+1)-(A-1)*c+t;a1=2*((A-1)-(A+1)*c);a2=(A+1)-(A-1)*c-t;break;}
 }
 return {b0/a0,b1/a0,b2/a0,a1/a0,a2/a0};
}
inline double response(Coeff c,double hz,double sr){auto z=std::polar(1.,-2*pi*std::min(hz,sr*.499)/sr);auto z2=z*z;return 20*std::log10(std::max(1e-12,std::abs((c.b0+c.b1*z+c.b2*z2)/(1.+c.a1*z+c.a2*z2))));}
inline void approach(Coeff& a,const Coeff& b,double t){a.b0+=(b.b0-a.b0)*t;a.b1+=(b.b1-a.b1)*t;a.b2+=(b.b2-a.b2)*t;a.a1+=(b.a1-a.a1)*t;a.a2+=(b.a2-a.a2)*t;}
struct State {double x1=0,x2=0,y1=0,y2=0;double tick(double x,Coeff c){double y=c.b0*x+c.b1*x1+c.b2*x2-c.a1*y1-c.a2*y2;x2=x1;x1=x;y2=y1;y1=y;return y;}};
inline double xToHz(double x){return 20.*std::pow(1000.,std::clamp(x,0.,1.));}
inline double hzToX(double hz){return std::clamp(std::log(std::max(20.,hz)/20.)/std::log(1000.),0.,1.);}
}

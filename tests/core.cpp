#include "EQCore.h"
#include <iostream>
#include <cstdlib>
void check(bool x){if(!x){std::cerr<<"FAIL\n";std::exit(1);}}
int main(){using namespace ceq; for(double sr:{44100.,48000.,96000.,192000.}) {check(response(design({},sr),1000,sr)==0);for(double db:{-18.,18.}){Band p{true,1000,db,.707,Type::Bell};check(std::abs(response(design(p,sr),1000,sr)-db)<1e-6);}for(auto type:{Type::LowShelf,Type::HighShelf,Type::HighPass,Type::LowPass,Type::Bell})for(double f:{20.,100.,1000.,10000.,20000.})for(double q:{.1,.707,10.}){Band p{true,f,24,q,type};auto c=design(p,sr);check(std::abs(c.a2)<1 && 1+c.a1+c.a2>0 && 1-c.a1+c.a2>0);State s;for(int i=0;i<4096;++i)check(std::isfinite(s.tick(i==0?1:0,c)));}check(response(design({true,1000,0,.707,Type::HighPass},sr),100,sr)<-35);check(response(design({true,1000,0,.707,Type::LowPass},sr),10000,sr)<-35);}std::cout<<"PASS: unity, bell gain, cut response, pole stability and finite impulse responses at four sample rates\n";}

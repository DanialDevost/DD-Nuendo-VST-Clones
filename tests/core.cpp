#include "StandaloneDSP.h"
#include "EmbeddedPainter.h"
#include "EmbeddedStripRack.h"
#include <vector>
#include <iostream>
#include <cstdlib>
void check(bool x){if(!x){std::cerr<<"FAIL\n";std::exit(1);}}
static void testEmbed(){
 using namespace ceq_embed;
 constexpr int w=72,h=48,stride=79;constexpr Pixel sentinel=0xdeadbeef;
 Snapshot snap;
 std::vector<Pixel> normal(stride*h,sentinel),flipped(stride*h,sentinel),negative(stride*h,sentinel);
 Bitmap a{normal.data(),w,h,stride,false},b{flipped.data(),w,h,stride,true},c{negative.data()+(h-1)*stride,w,h,-stride,false};
 check(paint(a,snap));check(paint(b,snap));check(paint(c,snap));
 const auto r=plot(w,h);check(a.row(gy(0,r))[r.left+5]==rgba(80,145,65));
 for(int y=0;y<h;++y){for(int x=0;x<w;++x){check(a.row(y)[x]==b.row(y)[x]);check(a.row(y)[x]==c.row(y)[x]);check((a.row(y)[x]>>24)==255);}for(int x=w;x<stride;++x){check(a.row(y)[x]==sentinel);check(b.row(y)[x]==sentinel);check(c.row(y)[x]==sentinel);}}
 snap.bands[1]={true,1000.,-12.,.707,ceq::Type::Bell};snap.coeffs[3]=ceq::design(snap.bands[1],48000.);
 check(paint(a,snap));check(a.row(gy(-5,r))[fx(1000,r)]==rgba(43,79,37));
 check(!paint({nullptr,w,h,stride,false},snap));
 std::cout<<"PASS: native MCP paint, opaque pixels, row stride, flipped/negative stride and EQ fill\n";
}
static void testRack(){
 using namespace strip_embed;constexpr Pixel sentinel=0xdeadbeef;
 Snapshot s;const char* names[]={"GATE","COMP","EQ","TOOLS","SAT","LIMIT"};
 const int counts[]={5,6,0,5,3,3};
 for(int i=0;i<ddstrip::Count;++i){auto& m=s.modules[i];m.name=names[i];m.enabled=true;m.colour=rgba(55+i*20,110,90);m.gr=12;m.count=counts[i];for(int j=0;j<m.count;++j)m.params[j]={"Threshold"," dB",-24,.4f,false};}
 s.eq.bands[1]={true,1000.,-12.,.707,ceq::Type::Bell};s.eq.coeffs[3]=ceq::design(s.eq.bands[1],48000.);
 for(int w:{24,48,72,105,128,160})for(int h:{18,56,130,240}){
  int stride=w+7;std::vector<Pixel> reference;
  for(int page:pages){
   s.page=page;std::vector<Pixel> a(stride*h,sentinel),b(stride*h,sentinel),c(stride*h,sentinel);
   Bitmap x{a.data(),w,h,stride,false},y{b.data(),w,h,stride,true},z{c.data()+(h-1)*stride,w,h,-stride,false};
   check(paint(x,s));check(paint(y,s));check(paint(z,s));Layout l(w,h,page,page==orderPage?ddstrip::Count:counts[page]);
   check(l.graph().h>0);check(l.graph().h<=h);check(l.graph().h==std::max(1,std::min(h*2/5,(w*4+2)/5)));
   for(int i=0;i<6;++i){auto tab=l.tab(i);if(tab.w>0&&tab.h>0)check(l.pageAt(tab.x+tab.w/2,tab.y+tab.h/2)==pages[i]);}
   for(int i=0;i<l.count;++i){auto row=l.row(i);if(row.h>0)check(l.slot(w/2,row.y+row.h/2)==i);}
   check(l.pageAt(w/2,0)==-2);check(l.slot(w/2,0)==-1);
   for(int row=0;row<h;++row){for(int col=0;col<w;++col){check(x.row(row)[col]==y.row(row)[col]);check(x.row(row)[col]==z.row(row)[col]);check((x.row(row)[col]>>24)==255);}
    for(int col=w;col<stride;++col){check(x.row(row)[col]==sentinel);check(y.row(row)[col]==sentinel);check(z.row(row)[col]==sentinel);}}
   // Page changes must leave every pixel of the graph identical.
   std::vector<Pixel> graph;for(int row=0;row<l.graph().h;++row)graph.insert(graph.end(),x.row(row),x.row(row)+w);
   if(reference.empty())reference=graph;else check(reference==graph);
  }
 }
 s.page=orderPage;std::vector<Pixel> pix(72*240);Bitmap b{pix.data(),72,240,72,false};check(paint(b,s));auto before=pix;s.order=ddstrip::move(s.order,0,5);check(paint(b,s));check(before!=pix);Layout l(72,240,orderPage);check(std::equal(before.begin(),before.begin()+72*l.graph().h,pix.begin()));
 check(Layout(74,240).graph().h==59);check(Layout(74,360).graph().h==59);check(Layout(100,300).graph().h==80);
 s.page=ddstrip::Comp;s.compExternal=false;check(paint(b,s));auto internal=pix;s.compExternal=true;check(paint(b,s));check(internal!=pix);Layout compLayout(72,240,ddstrip::Comp,6);auto sc=compLayout.sidechainButton();check(sc.w>0&&sc.h>0&&compLayout.detailTitle().contains(sc.x,sc.y));check(sc.x>=Layout::lampWidth(72));check(std::equal(internal.begin(),internal.begin()+72*compLayout.graph().h,pix.begin()));
 check(validPage(ddstrip::Eq)==ddstrip::Comp);check(validPage(99)==ddstrip::Comp);
 std::cout<<"PASS: always-visible EQ, all six lower pages, hit layout, stride and reorder rendering\n";
}
static void testPre(){for(double sr:{44100.,48000.,96000.})for(int choice=0;choice<5;++choice){for(bool hp:{false,true}){auto c=ddpre::cutStages(true,hp,1000.,sr,choice);double at=0,stop=0;for(auto stage:c){at+=ceq::response(stage,1000.,sr);stop+=ceq::response(stage,hp?100.:10000.,sr);}check(std::abs(at+3.0103)<.001);check(stop< -5.5*(choice==0?1:choice*2)*3.);}}ddpre::Key k{1,0,0,20,20000,1,1,6,1};ddstandalone::Engine<8> e;e.prepare(48000,ddpre::design(k,48000),ddpre::gain(k));float a[]={.25f,.5f},b[]={-.25f,-.5f};float* x[]={a,b};e.run(x,2,2);check(std::abs(a[0]+.25*ddstrip::lin(6))<1e-6);check(std::abs(b[0]-.25*ddstrip::lin(6))<1e-6);}
int main(){testPre();testEmbed();testRack();using namespace ceq; for(double sr:{44100.,48000.,96000.,192000.}) {check(response(design({},sr),1000,sr)==0);for(double db:{-18.,18.}){Band p{true,1000,db,.707,Type::Bell};check(std::abs(response(design(p,sr),1000,sr)-db)<1e-6);}for(auto type:{Type::LowShelf,Type::HighShelf,Type::HighPass,Type::LowPass,Type::Bell})for(double f:{20.,100.,1000.,10000.,20000.})for(double q:{.1,.707,10.}){Band p{true,f,24,q,type};auto c=design(p,sr);check(std::abs(c.a2)<1 && 1+c.a1+c.a2>0 && 1-c.a1+c.a2>0);State s;for(int i=0;i<4096;++i)check(std::isfinite(s.tick(i==0?1:0,c)));}check(response(design({true,1000,0,.707,Type::HighPass},sr),100,sr)<-35);check(response(design({true,1000,0,.707,Type::LowPass},sr),10000,sr)<-35);}std::cout<<"PASS: unity, bell gain, cut response, pole stability and finite impulse responses at four sample rates\n";}

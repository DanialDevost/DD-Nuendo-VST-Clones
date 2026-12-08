#pragma once
// Native LICE strip rack. Rendering and hit testing share the same layout.
#include "EmbeddedPainter.h"
#include "StripDSP.h"
#include <cstdio>
namespace strip_embed {
using ceq_embed::Bitmap;using ceq_embed::Pixel;using ceq_embed::rgba;using ceq_embed::line;
struct Rect{int x=0,y=0,w=0,h=0;bool contains(int px,int py)const{return px>=x&&py>=y&&px<x+w&&py<y+h;}};
// EQ is always present; the sixth lower tab is the processing-order page.
constexpr int orderPage=-1;
constexpr std::array<int,6> pages{{ddstrip::Gate,ddstrip::Comp,ddstrip::Tools,ddstrip::Sat,ddstrip::Limit,orderPage}};
inline bool processorPage(int page){return page>=0&&page<ddstrip::Count&&page!=ddstrip::Eq;}
inline int validPage(int page){return processorPage(page)||page==orderPage?page:ddstrip::Comp;}
struct Layout{
 int w,h,graphH,columns,tabRows,tabH,header,detailHead,top,count;
 Layout(int width,int height,int page=ddstrip::Comp,int n=ddstrip::Count)
 :w(std::max(0,width)),h(std::max(0,height)),graphH(std::min(h*2/5,(w*4+2)/5)),columns(w>=128?6:3),tabRows(6/columns),
 tabH(std::min(15,std::max(0,std::min(std::max(7,h/12),(h-graphH)/(tabRows+2))))),
 header(graphH+tabRows*tabH),detailHead(std::min(h-header,std::min(17,std::max(0,(h-header)/4)))),top(header+detailHead),count(std::max(1,n)){
  if(h>0&&graphH==0)graphH=1;
  // N8 reference: approximately 74 x 60 pixels (5:4 width:height).
  // Scale with channel width; cap at 40% of host height to reserve lower controls.
  // Tiny host rectangles still retain a graph; controls progressively collapse.
  header=std::min(h,graphH+tabRows*tabH);
  detailHead=std::min(h-header,detailHead);top=header+detailHead;
  (void)page;
 }
 Rect tab(int i)const{int col=i%columns,row=i/columns,x=w*col/columns,x2=w*(col+1)/columns;return {x,graphH+row*tabH,x2-x,std::min(tabH,std::max(0,h-graphH-row*tabH))};}
 int pageAt(int x,int y)const{for(int i=0;i<6;++i)if(tab(i).contains(x,y))return pages[i];return -2;}
 Rect graph()const{return {0,0,w,graphH};}
 Rect detailTitle()const{return {0,header,w,detailHead};}
 Rect sidechainButton()const{int sw=std::min(22,std::max(0,w-lampWidth(w)-4));return {w-sw,header,sw,detailHead};}
 Rect row(int i)const{int y=top+(h-top)*i/count,y2=top+(h-top)*(i+1)/count;return {0,y,w,y2-y};}
 Rect autoButton(int i)const{auto r=row(i);int sw=std::min(20,w/3);return {w-sw,r.y,sw,r.h};}
 int slot(int x,int y)const{for(int i=0;i<count;++i)if(row(i).contains(x,y))return i;return -1;}
 static int lampWidth(int w){return std::min(13,std::max(5,w/5));}
 static int gripWidth(int w){return w>=35?9:5;}
};
struct Parameter{const char* label="";const char* unit="";float value=0,normal=0;bool integer=false;};
struct Module{const char* name="";Pixel colour=0xff808080;bool enabled=false;float gr=0;int count=0;std::array<Parameter,9> params{};};
struct Snapshot{ddstrip::Order order=ddstrip::defaultOrder;std::array<Module,ddstrip::Count> modules{};ceq_embed::Snapshot eq{};int page=ddstrip::Comp;int dragging=-1;bool compExternal=false,compAutoRelease=false,compAutoMakeup=false,compSoftKnee=true,compHighRatio=false;};
inline Pixel shade(Pixel c,float t){return rgba(int(((c>>16)&255)*t),int(((c>>8)&255)*t),int((c&255)*t));}
inline void fill(Bitmap b,Rect r,Pixel c){int x0=std::max(0,r.x),x1=std::min(b.width,r.x+r.w),y0=std::max(0,r.y),y1=std::min(b.height,r.y+r.h);if(x1<=x0||y1<=y0)return;for(int y=y0;y<y1;++y)std::fill_n(b.row(y)+x0,x1-x0,c);}
inline void frame(Bitmap b,Rect r,Pixel c){if(r.w<1||r.h<1)return;line(b,r.x,r.y,r.x+r.w-1,r.y,c);line(b,r.x,r.y+r.h-1,r.x+r.w-1,r.y+r.h-1,c);line(b,r.x,r.y,r.x,r.y+r.h-1,c);line(b,r.x+r.w-1,r.y,r.x+r.w-1,r.y+r.h-1,c);}
// Small original 3x5 pixel font: legible in narrow MCP strips without OS fonts.
inline unsigned glyph(char c){if(c>='a'&&c<='z')c=char(c-'a'+'A');switch(c){
 case 'A':return 0b010101111101101;case 'B':return 0b110101110101110;case 'C':return 0b011100100100011;
 case 'D':return 0b110101101101110;case 'E':return 0b111100110100111;case 'F':return 0b111100110100100;
 case 'G':return 0b011100101101011;case 'H':return 0b101101111101101;case 'I':return 0b111010010010111;
 case 'J':return 0b001001001101010;case 'K':return 0b101101110101101;case 'L':return 0b100100100100111;
 case 'M':return 0b101111111101101;case 'N':return 0b101111111111101;case 'O':return 0b010101101101010;
 case 'P':return 0b110101110100100;case 'Q':return 0b010101101111011;case 'R':return 0b110101110101101;
 case 'S':return 0b011100010001110;case 'T':return 0b111010010010010;case 'U':return 0b101101101101111;
 case 'V':return 0b101101101101010;case 'W':return 0b101101111111101;case 'X':return 0b101101010101101;
 case 'Y':return 0b101101010010010;case 'Z':return 0b111001010100111;
 case '0':return 0b111101101101111;case '1':return 0b010110010010111;case '2':return 0b110001010100111;
 case '3':return 0b110001010001110;case '4':return 0b101101111001001;case '5':return 0b111100110001110;
 case '6':return 0b011100111101111;case '7':return 0b111001010010010;case '8':return 0b111101111101111;
 case '9':return 0b111101111001110;case '-':return 0b000000111000000;case '+':return 0b000010111010000;
 case '.':return 0b000000000000010;case ':':return 0b000010000010000;case '%':return 0b101001010100101;
 case '/':return 0b001001010100100;case '<':return 0b001010100010001;case '>':return 0b100010001010100;
 default:return 0;
 }}
inline int length(const char* s){int n=0;while(s&&s[n])++n;return n;}
inline void text(Bitmap b,Rect r,const char* s,Pixel colour,bool centre=false,bool right=false){
 if(r.w<3||r.h<5||!s)return;int n=length(s),scale=(r.h>=13&&n*8-2<=r.w)?2:1;
 int fit=std::min(n,(r.w+scale)/(4*scale));if(fit<1)return;int tw=fit*4*scale-scale,x=r.x+(centre?(r.w-tw)/2:right?r.w-tw:0),y=r.y+(r.h-5*scale)/2;
 for(int i=0;i<fit;++i){unsigned g=glyph(s[i]);for(int yy=0;yy<5;++yy)for(int xx=0;xx<3;++xx)if(g&(1u<<(14-yy*3-xx)))fill(b,{x+i*4*scale+xx*scale,y+yy*scale,scale,scale},colour);}
}
inline void valueText(char* buf,std::size_t n,const Parameter& p,bool units){double v=p.value;const char* u=units?p.unit:"";if(p.integer)std::snprintf(buf,n,"%.0f%s",v,u);else std::snprintf(buf,n,"%.1f%s",v,u);}
inline void power(Bitmap b,Rect r,bool on,Pixel c){if(r.h<5||r.w<5)return;int d=std::min(7,std::min(r.w-2,r.h-2)),x=r.x+(r.w-d)/2,y=r.y+(r.h-d)/2;fill(b,{x,y,d,d},on?c:rgba(55,63,70));frame(b,{x,y,d,d},on?shade(c,.65f):rgba(81,94,103));}
inline Bitmap sub(Bitmap b,Rect r){if(r.w<=0||r.h<=0||r.x<0||r.y<0||r.x+r.w>b.width||r.y+r.h>b.height)return {};return {b.row(b.flipped?r.y+r.h-1:r.y)+r.x,r.w,r.h,b.stride,b.flipped};}
inline const char* shortTab(int page){switch(page){case ddstrip::Gate:return "G";case ddstrip::Comp:return "C";case ddstrip::Tools:return "T";case ddstrip::Sat:return "S";case ddstrip::Limit:return "L";default:return "O";}}
inline bool paint(Bitmap b,const Snapshot& s){
 if(!b.valid())return false;
 const int page=validPage(s.page);const bool order=page==orderPage;
 Layout l(b.width,b.height,page,order?ddstrip::Count:s.modules[page].count);
 const auto bg=rgba(36,42,47),edge=rgba(74,87,95),ink=rgba(203,213,219),muted=rgba(129,145,155);
 fill(b,{0,0,b.width,b.height},bg);
 // Render into a sub-bitmap with the original native painter and stride.
 auto g=sub(b,l.graph());if(g.valid())ceq_embed::paint(g,s.eq);
 for(int i=0;i<6;++i){int id=pages[i];auto r=l.tab(i);bool active=id==page;auto c=id==orderPage?rgba(138,154,164):s.modules[id].colour;bool enabled=id!=orderPage&&s.modules[id].enabled;
  fill(b,r,active?shade(c,.48f):enabled?shade(c,.23f):rgba(42,50,56));frame(b,r,active?c:edge);
  const char* name=id==orderPage?"ORDER":s.modules[id].name;const char* label=r.w>=length(name)*4+2?name:shortTab(id);
  text(b,{r.x+1,r.y,std::max(0,r.w-2),r.h},label,active||enabled?ink:muted,true);
  if(enabled&&r.h>=8&&r.w>=5)fill(b,{r.x+1,r.y+r.h-2,r.w-2,1},c);
 }
 auto title=l.detailTitle();
 if(!order){
  const auto& m=s.modules[page];fill(b,title,shade(m.colour,.29f));frame(b,title,edge);
  int lamp=Layout::lampWidth(b.width);power(b,{0,title.y,lamp,title.h},m.enabled,m.colour);
  char gr[24]{};std::snprintf(gr,sizeof(gr),"GR %.1f",double(m.gr));bool showGR=page!=ddstrip::Sat;
  const bool comp=page==ddstrip::Comp;const auto sc=l.sidechainButton();int right=comp?sc.x:b.width;
  if(showGR&&right>=62){int split=right/2;text(b,{lamp,title.y,std::max(0,split-lamp),title.h},m.name,ink,true);text(b,{split,title.y,right-split-2,title.h},gr,ink,false,true);}
  else text(b,{lamp,title.y,std::max(0,right-lamp),title.h},m.name,ink,true);
  if(showGR&&m.enabled&&title.h>=7){int bw=std::max(0,right-lamp-2);fill(b,{lamp,title.y+title.h-2,int(bw*std::clamp(m.gr/30.f,0.f,1.f)),1},m.colour);}
  if(comp){fill(b,sc,s.compExternal?shade(m.colour,.65f):rgba(37,45,51));frame(b,sc,s.compExternal?m.colour:edge);text(b,sc,"SC",s.compExternal?ink:muted,true);}
  for(int i=0;i<m.count;++i){auto r=l.row(i);if(r.h<=0)continue;if(comp&&(i==1||i==3||i==4||i==5))r.w=l.autoButton(i).x;const auto& p=m.params[i];fill(b,r,rgba(28,34,38));frame(b,r,edge);
   int bw=std::max(0,r.w-2);if(r.h>=3)fill(b,{1,r.y+r.h-2,int(bw*std::clamp(p.normal,0.f,1.f)),1},shade(m.colour,.8f));
   char buf[32]{};valueText(buf,sizeof(buf),p,r.w>=75);
   if(r.w>=90){int mid=r.w/2;text(b,{3,r.y,mid-4,std::max(0,r.h-2)},p.label,muted);text(b,{mid,r.y,r.w-mid-3,std::max(0,r.h-2)},buf,ink,false,true);}
   else if(r.h>=14){int half=(r.h-2)/2;text(b,{2,r.y,r.w-4,half},p.label,muted,true);text(b,{2,r.y+half,r.w-4,r.h-half-2},buf,ink,true);}
   else if(r.w>=48&&r.h>=7){int valueW=std::min(r.w-8,length(buf)*4+3);text(b,{2,r.y,r.w-valueW-3,r.h-1},p.label,muted);text(b,{r.w-valueW,r.y,valueW-2,r.h-1},buf,ink,false,true);}
   else{text(b,{2,r.y,r.w-4,std::max(0,r.h-1)},buf,ink,true);}
  }

 if(page==ddstrip::Comp){for(int i:{1,3,4,5}){auto ar=l.autoButton(i);bool on=i==1?s.compHighRatio:i==3?s.compAutoRelease:i==4?s.compSoftKnee:s.compAutoMakeup;fill(b,ar,on?shade(m.colour,.65f):rgba(37,45,51));frame(b,ar,on?m.colour:edge);text(b,ar,i==1?"HI":i==4?"S":"A",on?ink:muted,true);}}
  return true;
 }
 fill(b,title,rgba(48,57,63));frame(b,title,edge);text(b,title,"PRE > ORDER",ink,true);
 for(int i=0;i<ddstrip::Count;++i){int id=s.order[i];if(id<0||id>=ddstrip::Count)continue;const auto& m=s.modules[id];auto r=l.row(i);if(r.h<=0)continue;
  fill(b,r,m.enabled?shade(m.colour,.31f):rgba(42,49,55));frame(b,r,id==s.dragging?m.colour:edge);
  int lamp=Layout::lampWidth(r.w),grip=Layout::gripWidth(r.w),end=r.w-grip;power(b,{0,r.y,lamp,r.h},m.enabled,m.colour);
  text(b,{lamp+1,r.y,std::max(0,end-lamp-2),std::max(0,r.h-1)},m.name,m.enabled?ink:muted);
  if(r.h>=7&&grip>=5){for(int dy=-2;dy<=2;dy+=2)line(b,end+1,r.y+r.h/2+dy,r.w-2,r.y+r.h/2+dy,muted);}
  if(m.enabled&&m.gr>0&&r.h>=6){int width=std::max(0,r.w-lamp-grip-3);fill(b,{lamp+1,r.y+r.h-2,int(width*std::clamp(m.gr/30.f,0.f,1.f)),1},m.colour);}
 }
 return true;
}
}

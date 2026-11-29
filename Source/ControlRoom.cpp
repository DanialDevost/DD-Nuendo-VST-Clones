#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <cmath>
#include "ControlRoomCore.h"

using namespace juce;
namespace {
constexpr int banks=8, width=16, channels=banks*width;
constexpr float ceiling=0.25118864f; // -12 dBFS sample-peak diagnostic guard
using Routes=std::array<std::array<std::atomic<bool>,channels>,channels>;

// Control-only parameters use the existing atomics directly; no second
// state store and no project-track automation. UI changes are published
// from a message-thread timer for host/remote readback.
class RemoteParam final:public AudioProcessorParameterWithID {
 std::function<float()> read;
 std::function<void(float)> write;
 std::function<String(float)> display;
 int steps;float initial;
public:
 RemoteParam(const String& id,const String& name,int count,float def,std::function<float()> r,std::function<void(float)> w,std::function<String(float)> d={})
 :AudioProcessorParameterWithID(ParameterID{id,1},name),read(std::move(r)),write(std::move(w)),display(std::move(d)),steps(count),initial(def){}
 float getValue()const override{return jlimit(0.f,1.f,read());}
 void setValue(float v)override{if(write&&std::isfinite(v))write(jlimit(0.f,1.f,v));}
 float getDefaultValue()const override{return initial;}
 String getLabel()const override{return {};}
 int getNumSteps()const override{return steps>1?steps:AudioProcessorParameter::getDefaultNumParameterSteps();}
 bool isDiscrete()const override{return steps>1;}
 bool isBoolean()const override{return steps==2;}
 bool isAutomatable()const override{return false;}
 String getText(float v,int len)const override{auto t=display?display(v):String(v,3);return len>0?t.substring(0,len):t;}
 float getValueForText(const String& t)const override{return jlimit(0.f,1.f,t.getFloatValue());}
 float last=-1.f;
};
class ControlRoom final : public AudioProcessor, private Timer {
 static BusesProperties buses() {
  BusesProperties b;
  for(int k=0;k<banks;++k) {
   const auto layout=AudioChannelSet::create9point1point6();
   b.addBus(true,"Input "+String(k+1),layout,true);
   b.addBus(false,"Output "+String(k+1),layout,true);
  }
  return b;
 }
 template<class T> struct Scratch {
  AudioBuffer<T> input;
  void prepare(int n){input.setSize(channels,n);}
 };
 Scratch<float> single;
 Scratch<double> dual;
 std::array<std::array<double,channels>,channels> gains{};
 std::atomic<double> rate{48000};
 std::atomic<int> capacity{0};
 cr::Matrix target{};
 int activeMonitor=0;
 bool lastDiagnostic=false;
 std::vector<RemoteParam*> remote;
public:
 Routes routes{};
 std::atomic<bool> diagnostic{false},dim{false},reference{false},talk{false};
 std::atomic<int> mainSource{0},monitor{0},external{0};
 std::atomic<bool> externalActive{false};
 std::array<std::array<std::atomic<int>,cr::PresetCount>,4> presets{};
 std::array<std::atomic<int>,4> presetSlot{};
 int listeningSource()const{return cr::effectiveSource(mainSource.load(),external.load(),externalActive.load());}
 int selectedPreset(int mon)const{return presets[mon][std::clamp(presetSlot[mon].load(),0,cr::PresetCount-1)].load();}
 void selectPreset(int mon,int slot){if(presets[mon][slot].load()!=cr::Unused){if(presetSlot[mon].load()!=slot&&!soloSource.load())clearSolo();presetSlot[mon].store(slot);}}
 void assignPreset(int mon,int slot,int value){
  if(!cr::presetAllowed(mon,value))return;
  if(value==cr::Unused&&slot==presetSlot[mon].load()){
   for(int i=0;i<cr::PresetCount;++i)if(i!=slot&&presets[mon][i].load()!=cr::Unused){presetSlot[mon].store(i);break;}
   if(presetSlot[mon].load()==slot)return;
  }
  if(presets[mon][slot].load()!=value&&!soloSource.load()&&mon==monitor.load())clearSolo();
  presets[mon][slot].store(value);
 }
 std::array<std::atomic<int>,7> formats{};
 std::array<std::atomic<int>,3> source{};
 std::array<std::atomic<float>,4> levels{};
 std::array<std::atomic<bool>,4> muted{};
 std::array<std::atomic<bool>,3> tbTo{};
 std::atomic<float> refLevel{-30.f},dimLevel{-20.f},tbLevel{-30.f};
 std::atomic<unsigned> speakerSolo{0};
 std::atomic<bool> soloSource{false};
 std::atomic<int> soloListen{cr::NormalListen};
 void clearSolo(){speakerSolo.store(0);soloListen.store(cr::NormalListen);}
 void chooseMix(int i){i=std::clamp(i,0,6);if(mainSource.load()!=i||externalActive.load())clearSolo();mainSource.store(i);externalActive.store(false);}
 void chooseExternal(int i){i=std::clamp(i,0,1);if(externalActive.load()&&external.load()!=i)clearSolo();external.store(i);}
 void chooseExternalMode(bool on){if(externalActive.load()!=on)clearSolo();externalActive.store(on);}
 void chooseMonitor(int i){i=std::clamp(i,0,3);if(monitor.load()!=i)clearSolo();monitor.store(i);}
 void chooseSoloDomain(bool on){if(soloSource.load()!=on)clearSolo();soloSource.store(on);}
 void publishRemote(){
  for(auto* p:remote){const float v=p->getValue();if(v!=p->last){p->last=v;p->sendValueChangedMessageToListeners(v);}}
 }
 void timerCallback()override{publishRemote();}
 void installRemote(){
  using Read=std::function<float()>;using Write=std::function<void(float)>;using Display=std::function<String(float)>;
  auto add=[&](String id,String name,int n,float def,Read read,Write write,Display display={}){
   auto* p=new RemoteParam(id,name,n,def,std::move(read),std::move(write),std::move(display));addParameter(p);remote.push_back(p);
  };
  auto boolParam=[&](String id,String name,std::atomic<bool>& a){
   auto* ptr=&a;add(id,name,2,0,[ptr]{return ptr->load()?1.f:0.f;},[ptr](float v){ptr->store(v>=.5f);},[](float v){return v>=.5f?"On":"Off";});
  };
  auto choice=[&](String id,String name,int n,int def,std::function<int()> read,std::function<void(int)> write,std::function<String(int)> text){
   add(id,name,n,float(def)/float(n-1),[read,n]{return float(read())/float(n-1);},[write,n](float v){if(write)write(roundToInt(v*(n-1)));},[text,n](float v){return text(roundToInt(v*(n-1)));});
  };
  const char* names[]={"Main","Phones","Cue 1","Cue 2"};
  for(int i=0;i<4;++i){
   add("cr_level"+String(i),"CR "+String(names[i])+" Level",0,.625f,[this,i]{return (levels[i].load()+80.f)/80.f;},[this,i](float v){levels[i].store(v*80.f-80.f);},[](float v){return String(v*80.f-80.f,1)+" dB";});
   boolParam("cr_mute"+String(i),"CR "+String(names[i])+" Mute",muted[i]);
  }
  boolParam("cr_dim","CR Dim",dim);boolParam("cr_ref","CR Reference",reference);
  add("cr_arm","CR Output Enable",2,0,[this]{return armed.load()&&!diagnostic.load()?1.f:0.f;},[this](float v){if(!diagnostic.load())armed.store(v>=.5f);},[](float v){return v>=.5f?"Enabled":"Muted";});
  choice("cr_mix","CR Mix Source",7,0,[this]{return mainSource.load();},[this](int v){chooseMix(v);},[this](int v){return sourceName(v);});
  choice("cr_external","CR External Source",2,0,[this]{return external.load();},[this](int v){chooseExternal(v);},[this](int v){return sourceName(7+v);});
  choice("cr_ext_mode","CR External Active",2,0,[this]{return int(externalActive.load());},[this](int v){chooseExternalMode(v!=0);},[](int v){return v?"Ext":"Mix";});
  choice("cr_monitor","CR Monitor",4,0,[this]{return monitor.load();},[this](int v){chooseMonitor(v);},[](int v){return String::charToString('A'+v)+" "+cr::formatNames[cr::monitorFormats[v]];});
  choice("cr_preset","CR Downmix Slot",4,0,[this]{return presetSlot[monitor.load()].load();},[this](int v){selectPreset(monitor.load(),v);},[this](int v){int p=presets[monitor.load()][v].load();return p==cr::Unused?String("Unused"):p==cr::Auto?String("Auto / Native"):String(cr::formatNames[p]);});
  for(int i=0;i<4;++i)choice("cr_preset_format"+String(i),"CR Downmix "+String(i+1)+" Format",cr::FormatCount+2,cr::defaultPreset(0,i)+2,[this,i]{return presets[monitor.load()][i].load()+2;},{},[](int v){return v==0?String("Unused"):v==1?String("Auto / Native"):String(cr::formatNames[v-2]);});
  for(int i=0;i<3;++i){
   choice("cr_src"+String(i),"CR "+String(names[i+1])+" Source",12,i==0?0:9+i,[this,i]{return source[i].load()+1;},[this,i](int v){source[i].store(v-1);},[this](int v){return v?sourceName(v-1):String("Follow Main");});
   boolParam("cr_tb"+String(i),"CR "+String(names[i+1])+" Talkback",tbTo[i]);
  }
  // Talkback remains momentary at the controller; never persisted.
  boolParam("cr_talk","CR Talkback",talk);
  choice("cr_solo_domain","CR Solo Source",2,0,[this]{return int(soloSource.load());},[this](int v){chooseSoloDomain(v!=0);},[](int v){return v?"Source":"Speakers";});
  choice("cr_solo_mask","CR Solo Mask",65536,0,[this]{return int(validSolo());},[this](int v){unsigned mask=unsigned(v)&cr::layoutMask(soloFormat());soloListen.store(cr::NormalListen);speakerSolo.store(mask);},[](int v){return String(v);});
  choice("cr_solo_listen","CR Solo Listen",3,0,[this]{return soloListen.load();},[this](int v){soloListen.store(validSolo()?v:cr::NormalListen);},[](int v){return v==1?"Center":v==2?"Front":"Normal";});
  choice("cr_solo_format","CR Solo Format",cr::FormatCount,cr::SevenOneFour,[this]{return soloFormat();},{},[](int v){return String(cr::formatNames[v]);});
  for(int i=0;i<7;++i)add("cr_mix_name"+String(i),"CR Mix "+String(i+1)+" Name",2,0,[]{return 0.f;},{},[this,i](float){return sourceName(i);});
  add("cr_link","CR Remote Link",2,1,[this]{return diagnostic.load()?0.f:1.f;},{},[](float v){return v>.5f?"Ready":"Diagnostics";});
 }

 int soloFormat()const{return soloSource.load()?format(listeningSource()):cr::monitorFormats[std::clamp(monitor.load(),0,3)];}
 unsigned validSolo()const{return speakerSolo.load()&cr::layoutMask(soloFormat());}
 void toggleSoloRole(int role,bool exclusive){
  const unsigned bit=cr::roleBit(role);
  if(!(cr::layoutMask(soloFormat())&bit))return;
  const unsigned old=validSolo(),next=exclusive?(old==bit?0u:bit):(old^bit);
  if(!next)clearSolo();else{soloListen.store(cr::NormalListen);speakerSolo.store(next);}
 }
 void toggleSoloGroup(int group){
  const unsigned bits=cr::groupMask(group)&cr::layoutMask(soloFormat());
  if(!bits)return;
  if(validSolo()==bits&&soloListen.load()==cr::NormalListen)clearSolo();
  else{soloListen.store(cr::NormalListen);speakerSolo.store(bits);}
 }
 void centerSolo(){
  if(!validSolo())return;
  soloListen.store(soloListen.load()==cr::CenterListen?cr::NormalListen:cr::CenterListen);
 }
 void surroundFront(){
  const unsigned bits=cr::groupMask(cr::SurroundGroup)&cr::layoutMask(soloFormat());
  if(!bits)return;
  if(validSolo()==bits&&soloListen.load()==cr::FrontListen){clearSolo();return;}
  speakerSolo.store(bits);soloListen.store(cr::FrontListen);
 }
 CriticalSection nameLock;
 std::array<String,7> names;
 String sourceName(int i){
  if(i<7){const ScopedLock l(nameLock);return names[std::clamp(i,0,6)];}
  switch(i){case 7:return "External 7.1";case 8:return "External Stereo";case 9:return "Cue 1";case 10:return "Cue 2";default:return "Follow Main";}
 }
 void setName(int i,const String& name){const ScopedLock l(nameLock);names[i]=name.substring(0,40);}
 int format(int i)const{return i<7?formats[std::clamp(i,0,6)].load():i==7?cr::SevenOne:cr::Stereo;}
 void setDiagnostic(bool on){armed.store(false);talk.store(false);clearSolo();diagnostic.store(on);}
 void makeTarget(bool diag,bool enabled){
  for(auto& row:target)row.fill(0);
  if(!enabled)return;
  if(diag){const float g=cr::gain(trim.load());for(int o=0;o<channels;++o)for(int i=0;i<channels;++i)if(routes[o][i].load(std::memory_order_relaxed))target[o][i]=g;return;}
  const int wanted=std::clamp(monitor.load(),0,3);
  bool fading=false;
  if(wanted!=activeMonitor){
   for(int o=0;o<24;++o)for(auto g:gains[o])if(g!=0.){fading=true;break;}
   if(!fading)activeMonitor=wanted;
  }
  const int main=listeningSource();
  if(!fading&&!muted[0].load()){
   const float db=(reference.load()?refLevel.load():levels[0].load())+(dim.load()?dimLevel.load():0.f);
   cr::patchSolo(target,cr::offsets[main],format(main),activeMonitor,selectedPreset(activeMonitor),cr::gain(db),
                  speakerSolo.load(),soloSource.load(),soloListen.load());
  }
  for(int d=0;d<3;++d){
   if(muted[d+1].load())continue;
   int src=source[d].load();src=src<0?main:std::clamp(src,0,10);
   const float g=cr::gain(levels[d+1].load());
   const bool tb=talk.load()&&tbTo[d].load();
   cr::patch(target,cr::offsets[src],format(src),cr::destOffsets[d],cr::Stereo,g*(tb?.1f:1.f));
   if(tb){target[cr::destOffsets[d]][126]+=g*cr::gain(tbLevel.load());target[cr::destOffsets[d]+1][126]+=g*cr::gain(tbLevel.load());}
  }
 }
 std::array<std::atomic<float>,channels> inputPeak{},outputPeak{};
 std::array<std::atomic<bool>,channels> inputLive{},outputLive{};
 std::atomic<bool> armed{false};
 std::atomic<float> trim{-30.f};
 std::atomic<int> inCount{0},outCount{0};
 ControlRoom():AudioProcessor(buses()){
  clearRoutes();for(int m=0;m<4;++m){presetSlot[m].store(0);for(int j=0;j<cr::PresetCount;++j)presets[m][j].store(cr::defaultPreset(m,j));}
  for(int i=0;i<7;++i){formats[i].store(i==0?cr::SevenOneFour:cr::Stereo);names[i]="Mix "+String(i+1);}
  for(int i=0;i<4;++i){levels[i].store(-30.f);muted[i].store(false);}
  for(int i=0;i<3;++i){source[i].store(i==0?-1:8+i);tbTo[i].store(i!=0);}
  installRemote();startTimerHz(20);
 }
 ~ControlRoom()override{stopTimer();}
 const String getName()const override{return "Control Room Diagnostic";}
 bool acceptsMidi()const override{return false;}
 bool producesMidi()const override{return false;}
 bool isMidiEffect()const override{return false;}
 double getTailLengthSeconds()const override{return 0;}
 bool supportsDoublePrecisionProcessing()const override{return true;}
 int getNumPrograms()override{return 1;}
 int getCurrentProgram()override{return 0;}
 void setCurrentProgram(int)override{}
 const String getProgramName(int)override{return "Default";}
 void changeProgramName(int,const String&)override{}
 bool hasEditor()const override{return true;}
 AudioProcessorEditor* createEditor()override;
 bool isBusesLayoutSupported(const BusesLayout& l)const override {
  if(l.inputBuses.size()!=banks || l.outputBuses.size()!=banks)return false;
  for(int k=0;k<banks;++k) {
   if(l.inputBuses[k].size()>width || l.outputBuses[k].size()>width)return false;
  }
  return !l.inputBuses[0].isDisabled() && !l.outputBuses[0].isDisabled();
 }
 void clearRoutes(){
  armed.store(false);
  for(auto& row:routes)for(auto& cell:row)cell.store(false);
 }
 void identity(){
  clearRoutes();
  for(int i=0;i<channels;++i)routes[i][i].store(true);
 }
 void prepareToPlay(double sr,int maxBlock)override{
  armed.store(false);clearSolo();rate.store(std::max(1.,sr));
  const int n=std::max(1,maxBlock);
  single.prepare(n);dual.prepare(n);capacity.store(n);
  gains={};activeMonitor=std::clamp(monitor.load(),0,3);lastDiagnostic=diagnostic.load();talk.store(false);setLatencySamples(0);
  for(int i=0;i<channels;++i){inputPeak[i].store(0);outputPeak[i].store(0);inputLive[i].store(false);outputLive[i].store(false);}
  inCount.store(getTotalNumInputChannels());outCount.store(getTotalNumOutputChannels());
 }
 void releaseResources()override{armed.store(false);capacity.store(0);}
 template<class T> void silenceOutputs(AudioBuffer<T>& b){
  for(int k=0;k<getBusCount(false);++k){auto ob=getBusBuffer(b,false,k);ob.clear();}
  for(auto& m:outputPeak)m.store(0);
 }
 template<class T> void run(AudioBuffer<T>& b,Scratch<T>& s) {
  ScopedNoDenormals nd;
  const int cap=capacity.load();
  if(cap<1){silenceOutputs(b);return;}
  std::array<const T*,channels> ins{};
  std::array<T*,channels> outs{};
  int ni=0,no=0;
  // Fixed slots per bus, even if a host disables or shrinks an earlier bus.
  for(int k=0;k<banks;++k){
   auto ib=getBusBuffer(b,true,k);auto ob=getBusBuffer(b,false,k);
   for(int c=0;c<std::min(width,ib.getNumChannels());++c){ins[k*width+c]=ib.getReadPointer(c);++ni;}
   for(int c=0;c<std::min(width,ob.getNumChannels());++c){outs[k*width+c]=ob.getWritePointer(c);++no;}
  }
  inCount.store(ni);outCount.store(no);
  for(int i=0;i<channels;++i){inputLive[i].store(ins[i]!=nullptr);outputLive[i].store(outs[i]!=nullptr);}
  std::array<float,channels> ip{},op{};
  const double sr=rate.load();
  const int total=b.getNumSamples();
  for(int start=0;start<total;){
   const int n=std::min(cap,total-start);
   // Copy all input signals before touching any possibly aliased output.
   for(int i=0;i<channels;++i)if(ins[i]){
    auto* dst=s.input.getWritePointer(i);
    for(int j=0;j<n;++j){
     const T v=ins[i][start+j];dst[j]=std::isfinite(v)?v:T(0);
     ip[i]=std::max(ip[i],float(std::min(T(1000),std::abs(dst[j]))));
    }
   }
   const bool enabled=armed.load();
   const bool diag=diagnostic.load();
   if(diag!=lastDiagnostic){gains={};lastDiagnostic=diag;}
   makeTarget(diag,enabled);
   const int ramp=std::max(1,int(sr*.005));
   for(int o=0;o<channels;++o){
    if(!outs[o]){gains[o].fill(0);continue;}
    T* dest=outs[o]+start;
    FloatVectorOperations::clear(dest,n);
    if(!enabled){gains[o].fill(0);continue;}
    for(int i=0;i<channels;++i){
     auto& g=gains[o][i];
     if(!ins[i]){g=0;continue;}
     const double targetGain=target[o][i];
     if(g==0. && targetGain==0.)continue;
     const T* src=s.input.getReadPointer(i);
     // A 5 ms full-scale slew, with an exact endpoint.
     const double delta=targetGain-g;
     const double step=std::clamp(delta,-1./ramp,1./ramp);
     int count=0;
     if(step!=0.)count=std::min(n,int(std::ceil(std::abs(delta/step))));
     for(int j=0;j<count;++j){
      g=step>0?std::min(targetGain,g+step):std::max(targetGain,g+step);
      dest[j]+=src[j]*T(g);
     }
     if(count>0 && count>=int(std::ceil(std::abs(delta/step))))g=targetGain;
     if(count<n && g!=0.)FloatVectorOperations::addWithMultiply(dest+count,src+count,T(g),n-count);
    }
    // Guard only: this is not a true peak limiter or SPL protection.
    for(int j=0;j<n;++j){
     const T v=dest[j];
     dest[j]=std::isfinite(v)?std::clamp(v,T(-ceiling),T(ceiling)):T(0);
     op[o]=std::max(op[o],float(std::abs(dest[j])));
    }
   }
   if(!armed.load()){for(auto* out:outs)if(out)FloatVectorOperations::clear(out+start,n);op.fill(0);gains={};}
   start+=n;
  }
  const float decay=float(std::exp(-double(total)/(sr*.30)));
  for(int i=0;i<channels;++i){
   inputPeak[i].store(ins[i]?std::max(ip[i],inputPeak[i].load()*decay):0);
   outputPeak[i].store(outs[i]&&armed.load()?std::max(op[i],outputPeak[i].load()*decay):0);
  }
 }
 void processBlock(AudioBuffer<float>& b,MidiBuffer&)override{run(b,single);}
 void processBlock(AudioBuffer<double>& b,MidiBuffer&)override{run(b,dual);}
 void processBlockBypassed(AudioBuffer<float>& b,MidiBuffer&)override{armed.store(false);gains={};silenceOutputs(b);}
 void processBlockBypassed(AudioBuffer<double>& b,MidiBuffer&)override{armed.store(false);gains={};silenceOutputs(b);}
 void getStateInformation(MemoryBlock& dest)override{
  XmlElement xml("ControlRoomDiagnostic");
  xml.setAttribute("version",3);xml.setAttribute("trim",double(trim.load()));
  xml.setAttribute("main",mainSource.load());xml.setAttribute("monitor",monitor.load());
  xml.setAttribute("external",external.load());xml.setAttribute("externalActive",externalActive.load());
  for(int m=0;m<4;++m){xml.setAttribute("slot"+String(m),presetSlot[m].load());for(int j=0;j<cr::PresetCount;++j)xml.setAttribute("preset"+String(m)+"_"+String(j),presets[m][j].load());}
  xml.setAttribute("refLevel",double(refLevel.load()));xml.setAttribute("dimLevel",double(dimLevel.load()));xml.setAttribute("tbLevel",double(tbLevel.load()));
  for(int i=0;i<7;++i){xml.setAttribute("format"+String(i),formats[i].load());xml.setAttribute("name"+String(i),sourceName(i));}
  for(int i=0;i<4;++i){xml.setAttribute("level"+String(i),double(levels[i].load()));xml.setAttribute("mute"+String(i),muted[i].load());}
  for(int i=0;i<3;++i){xml.setAttribute("source"+String(i),source[i].load());xml.setAttribute("tb"+String(i),tbTo[i].load());}
  String bits;bits.preallocateBytes(channels*channels+1);
  for(auto& row:routes)for(auto& cell:row)bits+=cell.load()?"1":"0";
  xml.addTextElement(bits);copyXmlToBinary(xml,dest);
 }
 void setStateInformation(const void* data,int n)override{
  clearRoutes();trim.store(-30.f);diagnostic.store(false);talk.store(false);dim.store(false);reference.store(false);clearSolo();soloSource.store(false);external.store(0);externalActive.store(false);mainSource.store(0);
  for(int m=0;m<4;++m){presetSlot[m].store(0);for(int j=0;j<cr::PresetCount;++j)presets[m][j].store(cr::defaultPreset(m,j));}
  auto x=getXmlFromBinary(data,n);
  if(!x||!x->hasTagName("ControlRoomDiagnostic")||(x->getIntAttribute("version")<1||x->getIntAttribute("version")>3))return;
  const auto bits=x->getAllSubText();
  if(bits.length()!=channels*channels)return;
  for(int i=0;i<bits.length();++i)if(bits[i]!='0'&&bits[i]!='1')return;
  const auto db=x->getDoubleAttribute("trim",-30.);
  if(std::isfinite(db))trim.store(float(std::clamp(db,-60.,0.)));
  for(int o=0;o<channels;++o)for(int i=0;i<channels;++i)routes[o][i].store(bits[o*channels+i]=='1');
  if(x->getIntAttribute("version")>=2){
   auto dbValue=[&](const String& key,float def){const double v=x->getDoubleAttribute(key,def);return std::isfinite(v)?float(std::clamp(v,-80.,0.)):def;};
   const int oldMain=std::clamp(x->getIntAttribute("main"),0,8);
   mainSource.store(oldMain<7?oldMain:0);monitor.store(std::clamp(x->getIntAttribute("monitor"),0,3));
   if(x->getIntAttribute("version")==3){
    external.store(std::clamp(x->getIntAttribute("external"),0,1));externalActive.store(x->getBoolAttribute("externalActive"));
    for(int m=0;m<4;++m){
     int first=-1;
     for(int j=0;j<cr::PresetCount;++j){
      int value=x->getIntAttribute("preset"+String(m)+"_"+String(j),cr::defaultPreset(m,j));
      if(!cr::presetAllowed(m,value))value=cr::defaultPreset(m,j);
      presets[m][j].store(value);if(value!=cr::Unused&&first<0)first=j;
     }
     if(first<0){first=0;presets[m][0].store(cr::Auto);}
     int slot=std::clamp(x->getIntAttribute("slot"+String(m)),0,cr::PresetCount-1);
     presetSlot[m].store(presets[m][slot].load()!=cr::Unused?slot:first);
    }
   }else if(oldMain>=7){external.store(oldMain-7);externalActive.store(true);}
   refLevel.store(dbValue("refLevel",-30));dimLevel.store(dbValue("dimLevel",-20));tbLevel.store(dbValue("tbLevel",-30));
   for(int i=0;i<7;++i){formats[i].store(std::clamp(x->getIntAttribute("format"+String(i),i==0?cr::SevenOneFour:cr::Stereo),0,int(cr::FormatCount)-1));setName(i,x->getStringAttribute("name"+String(i),"Mix "+String(i+1)));}
   for(int i=0;i<4;++i){levels[i].store(dbValue("level"+String(i),-30));muted[i].store(x->getBoolAttribute("mute"+String(i)));}
   for(int i=0;i<3;++i){source[i].store(std::clamp(x->getIntAttribute("source"+String(i),i==0?-1:8+i),-1,10));tbTo[i].store(x->getBoolAttribute("tb"+String(i),i!=0));}
  }
  // Never restore an armed monitor.
 }
};

class Panel final:public Component,private Timer {
 ControlRoom& p;
 ComboBox inBank,outBank;
 TextButton arm{"ENABLE OUTPUTS"},clear{"Clear routes"},identity{"Patch 1:1"};
 Slider level;
 int ib=0,ob=0;
 static constexpr int x0=72,y0=185,cell=29;
 const Colour bg{52,57,63},text{205,214,222},dark{27,32,36};
 void timerCallback()override{
  if(!isShowing())return;
  const bool live=p.armed.load();
  arm.setButtonText(live?"MUTE OUTPUTS":"ENABLE OUTPUTS");
  arm.setColour(TextButton::buttonColourId,live?Colour(137,54,48):Colour(54,94,72));
  level.setValue(p.trim.load(),dontSendNotification);repaint();
 }
 void meter(Graphics& g,Rectangle<int> r,float peak,bool live){
  g.setColour(dark);g.fillRect(r);
  if(!live){g.setColour(Colour(65,69,73));g.fillRect(r.reduced(1));return;}
  const auto db=Decibels::gainToDecibels(peak,-72.f);
  const auto fraction=std::clamp((db+72.f)/72.f,0.f,1.f);
  const int h=roundToInt(float(r.getHeight())*fraction);
  g.setColour(db>-3.f?Colour(212,86,63):db>-12.f?Colour(202,176,75):Colour(101,164,105));
  g.fillRect(r.removeFromBottom(h));
 }
public:
 explicit Panel(ControlRoom& owner):p(owner){
  for(int k=0;k<banks;++k){
   const auto label=String(k*width+1)+"-"+String((k+1)*width);
   inBank.addItem("Inputs "+label,k+1);outBank.addItem("Outputs "+label,k+1);
  }
  inBank.setSelectedId(1);outBank.setSelectedId(1);
  inBank.onChange=[this]{ib=inBank.getSelectedId()-1;repaint();};
  outBank.onChange=[this]{ob=outBank.getSelectedId()-1;repaint();};
  arm.onClick=[this]{p.armed.store(!p.armed.load());timerCallback();};
  clear.onClick=[this]{p.clearRoutes();timerCallback();};
  identity.onClick=[this]{p.identity();timerCallback();};
  level.setRange(-60,0,.1);level.setSliderStyle(Slider::LinearHorizontal);
  level.setTextBoxStyle(Slider::TextBoxRight,false,65,22);level.setTextValueSuffix(" dB");
  level.setValue(p.trim.load(),dontSendNotification);
  level.onValueChange=[this]{p.trim.store(float(level.getValue()));};
  addAndMakeVisible(inBank);addAndMakeVisible(outBank);addAndMakeVisible(arm);
  addAndMakeVisible(clear);addAndMakeVisible(identity);addAndMakeVisible(level);
  setSize(700,690);startTimerHz(20);
 }
 void resized()override{
  arm.setBounds(12,34,150,28);level.setBounds(175,34,220,28);
  clear.setBounds(410,34,116,28);identity.setBounds(537,34,150,28);
  inBank.setBounds(72,143,210,27);outBank.setBounds(300,143,210,27);
 }
 void paint(Graphics& g)override{
  g.fillAll(bg);g.setColour(text);g.setFont(17.f);
  g.drawText("CONTROL ROOM  /  128 x 128 DIAGNOSTIC",12,5,676,24,Justification::centredLeft);
  g.setFont(12.f);
  g.drawText("Host active: "+String(p.inCount.load())+" inputs / "+String(p.outCount.load())+" outputs   |   -12 dBFS sample guard",12,68,676,20,Justification::centredLeft);
  g.drawText("IN",12,92,26,20,Justification::centredLeft);
  g.drawText("OUT",12,116,28,20,Justification::centredLeft);
  for(int i=0;i<channels;++i){
   const int x=43+i*5;
   meter(g,{x,93,4,17},p.inputPeak[i].load(),p.inputLive[i].load());
   meter(g,{x,117,4,17},p.outputPeak[i].load(),p.outputLive[i].load());
  }
  g.setColour(text);g.setFont(11.f);
  for(int c=0;c<width;++c){
   const int i=ib*width+c;
   g.drawText(String(i+1),x0+c*cell,y0-14,cell,14,Justification::centred);
   meter(g,{x0+c*cell+5,y0-1,cell-10,11},p.inputPeak[i].load(),p.inputLive[i].load());
  }
  for(int row=0;row<width;++row){
   const int o=ob*width+row;
   g.setColour(text);g.drawText(String(o+1),8,y0+row*cell+10,31,cell-10,Justification::centredRight);
   meter(g,{42,y0+row*cell+4,22,cell-8},p.outputPeak[o].load(),p.outputLive[o].load());
   for(int col=0;col<width;++col){
    const int i=ib*width+col;
    const bool active=p.inputLive[i].load()&&p.outputLive[o].load();
    const bool selected=p.routes[o][i].load();
    Rectangle<int> r{x0+col*cell,y0+row*cell+2,cell-2,cell-2};
    g.setColour(selected?(active?Colour(83,151,107):Colour(91,111,92)):(active?dark:Colour(43,47,51)));g.fillRect(r);
    g.setColour(Colour(75,82,88));g.drawRect(r);
    if(selected){g.setColour(text);g.fillEllipse(r.toFloat().getCentreX()-3,r.toFloat().getCentreY()-3,6,6);}
   }
  }
  g.setColour(text);g.setFont(11.f);
  g.drawFittedText("Columns = inputs, rows = outputs. Click to patch. Gray = host bus inactive. Patch 1:1 and Clear both mute outputs.",550,185,140,170,Justification::topLeft,8);
  g.setColour(Colour(231,174,110));
  g.drawFittedText("TEST ONLY: mute physical monitors before changing pins or bypassing Monitoring FX. Host bypass may pass raw signals.",550,375,140,210,Justification::topLeft,9);
  g.setColour(text);g.drawText("Native REAPER routing | zero added latency | output enable is never saved",12,658,676,24,Justification::centredLeft);
 }
 void mouseDown(const MouseEvent& e)override{
  const int x=e.x-x0,y=e.y-y0;
  if(x<0||y<0||x>=width*cell||y>=width*cell)return;
  auto& route=p.routes[ob*width+y/cell][ib*width+x/cell];route.store(!route.load());repaint();
 }
};

class Mixer final:public Component,private Timer {
 ControlRoom& p;
 std::array<TextButton,9> headers;
 std::array<bool,9> expanded{{false,true,false,false,false,false,true,true,true}};
 ComboBox ext,phoneSrc,cueSrc1,cueSrc2;
 std::array<TextButton,7> mix;
 std::array<TextButton,4> mons;
 std::array<TextButton,16> speakers;
 std::array<TextButton,cr::GroupCount> soloGroups;
 TextButton sourceSolo{"Source"},outputSolo{"Speakers"},center{"To Center"},front{"Surround to Front"};
 Label soloInfo;
 std::array<Slider,4> level;
 std::array<TextButton,4> mute;
 std::array<TextButton,3> tb;
 TextButton arm{"ENABLE OUTPUTS"},dim{"DIM"},ref{"REF"},talk{"TALKBACK"},all{"All speakers"};
 Label downmix;
 TextButton extListen{"Ext"},mixListen{"Mix"},prevPreset{"<"},nextPreset{">"};
 std::array<TextButton,cr::PresetCount> presetButtons;
 std::array<ComboBox,cr::PresetCount> presetMenus;
 int menuMonitor=-1;
 void refreshPresets(int mon){
  if(menuMonitor!=mon){
   menuMonitor=mon;
   for(auto& cb:presetMenus){
    cb.clear(dontSendNotification);cb.addItem("Unused",1);cb.addItem("Auto / Native",2);
    for(int i=0;i<cr::FormatCount;++i)if(cr::presetAllowed(mon,i))cb.addItem(cr::formatNames[i],i+3);
   }
  }
  for(int j=0;j<cr::PresetCount;++j){
   int value=p.presets[mon][j].load();
   presetMenus[j].setSelectedId(value+3,dontSendNotification);
   presetButtons[j].setEnabled(value!=cr::Unused);
   state(presetButtons[j],p.presetSlot[mon].load()==j,blue);
  }
 }
 void stepPreset(int direction){
  const int mon=p.monitor.load(),slot=p.presetSlot[mon].load();
  for(int n=1;n<=cr::PresetCount;++n){int j=(slot+direction*n+cr::PresetCount)%cr::PresetCount;if(p.presets[mon][j].load()!=cr::Unused){p.selectPreset(mon,j);break;}}
 }
 std::array<Rectangle<int>,4> meterAreas{};
 const Colour bg{52,57,63},panel{40,46,51},blue{66,107,138};
 void button(TextButton& b,const String& title,std::function<void()> fn){b.setButtonText(title);b.onClick=std::move(fn);addAndMakeVisible(b);}
 void state(TextButton& b,bool on,Colour c){b.setToggleState(on,dontSendNotification);b.setColour(TextButton::buttonOnColourId,c);}
 void fillSources(ComboBox& cb,int value){
  cb.clear(dontSendNotification);cb.addItem("Follow Main",1);
  for(int i=0;i<11;++i)cb.addItem(p.sourceName(i),i+2);
  cb.setSelectedId(value+2,dontSendNotification);
 }
 void timerCallback()override{
  if(!isShowing())return;
  const auto m=p.listeningSource(),mon=p.monitor.load();
  arm.setButtonText(p.armed.load()?"MUTE ALL OUTPUTS":"ENABLE OUTPUTS");
  state(arm,p.armed.load(),Colour(150,66,57));
  for(int i=0;i<7;++i){mix[i].setButtonText(p.sourceName(i));state(mix[i],m==i,blue);}
  ext.setSelectedId(p.external.load()+1,dontSendNotification);
  state(extListen,p.externalActive.load(),blue);state(mixListen,!p.externalActive.load(),blue);
  refreshPresets(mon);
  for(int i=0;i<4;++i){state(mons[i],mon==i,blue);state(mute[i],p.muted[i].load(),Colour(149,64,58));if(!level[i].isMouseButtonDown())level[i].setValue(p.levels[i].load(),dontSendNotification);}
  for(int i=0;i<3;++i)state(tb[i],p.tbTo[i].load(),Colour(87,128,66));
  phoneSrc.setSelectedId(p.source[0].load()+2,dontSendNotification);cueSrc1.setSelectedId(p.source[1].load()+2,dontSendNotification);cueSrc2.setSelectedId(p.source[2].load()+2,dontSendNotification);
  state(dim,p.dim.load(),blue);state(ref,p.reference.load(),blue);state(talk,p.talk.load(),Colour(87,128,66));
  const int soloFmt=p.soloFormat();
  const auto& layout=cr::layouts[soloFmt];const unsigned mask=p.validSolo(),available=cr::layoutMask(soloFmt);
  const Colour amber(162,125,48);
  state(sourceSolo,p.soloSource.load(),blue);state(outputSolo,!p.soloSource.load(),blue);
  for(int i=0;i<16;++i){
   speakers[i].setEnabled(i<layout.n);speakers[i].setVisible(expanded[4]&&i<layout.n);
   speakers[i].setButtonText(i<layout.n?cr::roleNames[layout.role[i]]:"");
   state(speakers[i],i<layout.n&&(mask&cr::roleBit(layout.role[i])),amber);
  }
  for(int j=0;j<cr::GroupCount;++j){
   const unsigned group=cr::groupMask(j)&available;
   soloGroups[j].setEnabled(group!=0);state(soloGroups[j],group&&mask==group&&p.soloListen.load()==cr::NormalListen,amber);
  }
  center.setEnabled(mask!=0);state(center,mask&&p.soloListen.load()==cr::CenterListen,amber);
  front.setEnabled((available&cr::groupMask(cr::SurroundGroup))!=0);state(front,mask&&p.soloListen.load()==cr::FrontListen,amber);
  state(all,!mask,blue);
  soloInfo.setText(String(cr::formatNames[soloFmt])+(mask?"  |  SOLO ACTIVE":"  |  All channels"),dontSendNotification);
  soloInfo.setColour(Label::textColourId,mask?Colour(232,183,85):Colour(205,214,222));
  headers[4].setButtonText(String::charToString(expanded[4]?0x25BC:0x25B6)+(mask?"  Channels  [SOLO]":"  Channels"));
  state(headers[4],mask!=0,amber);
  const int preset=p.selectedPreset(mon);
  downmix.setText(String(cr::formatNames[p.format(m)])+" -> "+cr::formatNames[preset<0?cr::monitorFormats[mon]:preset],dontSendNotification);
  repaint();
 }
 void place(Component& c,Rectangle<int> b,bool visible){c.setVisible(visible);if(visible)c.setBounds(b);}
public:
 explicit Mixer(ControlRoom& owner):p(owner){
  const char* titles[]={"External","Monitor Sources","Cue 1","Cue 2","Channels","Downmix","Monitors","Phones","Main"};
  for(int i=0;i<9;++i)button(headers[i],titles[i],[this,i]{expanded[i]=!expanded[i];resized();});
  button(arm,"ENABLE OUTPUTS",[this]{p.armed.store(!p.armed.load());});
  ext.addItem("External 7.1",1);ext.addItem("External Stereo",2);ext.setSelectedId(p.external.load()+1,dontSendNotification);
  ext.onChange=[this]{if(ext.getSelectedId()>0){if(p.externalActive.load()&&p.external.load()!=ext.getSelectedId()-1)p.clearSolo();p.external.store(ext.getSelectedId()-1);}};addAndMakeVisible(ext);
  button(extListen,"Ext",[this]{if(!p.externalActive.load())p.clearSolo();p.externalActive.store(true);});
  button(mixListen,"Mix",[this]{if(p.externalActive.load())p.clearSolo();p.externalActive.store(false);});
  for(int i=0;i<7;++i)button(mix[i],p.sourceName(i),[this,i]{if(p.mainSource.load()!=i||p.externalActive.load())p.clearSolo();p.mainSource.store(i);p.externalActive.store(false);});
  const char* monitorNames[]={"A  7.1.4","B  7.1","C  Stereo","D  Stereo"};
  for(int i=0;i<4;++i)button(mons[i],monitorNames[i],[this,i]{if(p.monitor.load()!=i)p.clearSolo();p.monitor.store(i);});
  button(sourceSolo,"Source",[this]{if(!p.soloSource.load())p.clearSolo();p.soloSource.store(true);});
  button(outputSolo,"Speakers",[this]{if(p.soloSource.load())p.clearSolo();p.soloSource.store(false);});
  sourceSolo.setTooltip("Solo source channels before downmixing");outputSolo.setTooltip("Solo physical speakers after downmixing");
  for(int i=0;i<16;++i)button(speakers[i],"",[this,i]{
   const auto& l=cr::layouts[p.soloFormat()];
   if(i<l.n)p.toggleSoloRole(l.role[i],ModifierKeys::getCurrentModifiersRealtime().isCtrlDown());
  });
  const char* groupNames[]={"L/R","Front","Surround","LFE","Height"};
  for(int j=0;j<cr::GroupCount;++j)button(soloGroups[j],groupNames[j],[this,j]{p.toggleSoloGroup(j);});
  button(center,"To Center",[this]{p.centerSolo();});
  button(front,"Surround to Front",[this]{p.surroundFront();});
  button(all,"All speakers / Clear solo",[this]{p.clearSolo();});
  addAndMakeVisible(soloInfo);soloInfo.setJustificationType(Justification::centred);
  addAndMakeVisible(downmix);downmix.setJustificationType(Justification::centred);
  for(int j=0;j<cr::PresetCount;++j){
   button(presetButtons[j],String(j+1),[this,j]{p.selectPreset(p.monitor.load(),j);});
   auto& cb=presetMenus[j];addAndMakeVisible(cb);
   cb.onChange=[this,j]{if(menuMonitor==p.monitor.load()&&presetMenus[j].getSelectedId()>0)p.assignPreset(menuMonitor,j,presetMenus[j].getSelectedId()-3);};
  }
  button(prevPreset,"<",[this]{stepPreset(-1);});button(nextPreset,">",[this]{stepPreset(1);});refreshPresets(p.monitor.load());
  std::array<ComboBox*,3> cs{{&phoneSrc,&cueSrc1,&cueSrc2}};
  for(int i=0;i<3;++i){
   auto* cb=cs[i];fillSources(*cb,p.source[i].load());cb->onChange=[this,i,cb]{if(cb->getSelectedId()>0)p.source[i].store(cb->getSelectedId()-2);};addAndMakeVisible(*cb);
   button(tb[i],"TB",[this,i]{p.tbTo[i].store(!p.tbTo[i].load());});
  }
  for(int i=0;i<4;++i){
   auto& sl=level[i];sl.setRange(-80,0,.1);sl.setValue(p.levels[i].load(),dontSendNotification);sl.setTextValueSuffix(" dB");
   sl.setSliderStyle(i<2?Slider::RotaryHorizontalVerticalDrag:Slider::LinearHorizontal);
   sl.setTextBoxStyle(i<2?Slider::TextBoxBelow:Slider::TextBoxRight,false,65,20);
   sl.setColour(Slider::rotarySliderFillColourId,i==0?Colour(173,76,69):Colour(105,150,76));
   sl.setColour(Slider::thumbColourId,i==0?Colour(165,78,70):Colour(98,143,73));
   sl.onValueChange=[this,i]{p.levels[i].store(float(level[i].getValue()));};addAndMakeVisible(sl);
   button(mute[i],"MUTE",[this,i]{p.muted[i].store(!p.muted[i].load());});
  }
  button(dim,"DIM",[this]{p.dim.store(!p.dim.load());});button(ref,"REF",[this]{p.reference.store(!p.reference.load());});
  button(talk,"TALKBACK (hold)",[]{});
  talk.onStateChange=[this]{p.talk.store(talk.isDown());};
  setSize(350,850);startTimerHz(20);
 }
 ~Mixer()override{p.talk.store(false);}
 void refreshSources(){fillSources(phoneSrc,p.source[0].load());fillSources(cueSrc1,p.source[1].load());fillSources(cueSrc2,p.source[2].load());}
 void resized()override{
  const int w=getWidth()-12;int y=5;
  arm.setBounds(6,y,w,24);y+=29;
  meterAreas={};
  auto header=[&](int i,const String& label){headers[i].setButtonText(String::charToString(expanded[i]?0x25BC:0x25B6)+"  "+label);headers[i].setBounds(6,y,w,23);y+=25;};
  header(0,"External");place(ext,{8,y,w-4,24},expanded[0]);if(expanded[0])y+=28;
  header(1,"Monitor Sources");
  for(int i=0;i<7;++i)place(mix[i],{8+(i%4)*(w/4),y+(i/4)*25,w/4-3,23},expanded[1]);if(expanded[1])y+=52;
  for(int d=0;d<2;++d){
   int k=d+2;header(k,"Cue "+String(d+1));bool v=expanded[k];auto& cb=d==0?cueSrc1:cueSrc2;
   place(cb,{8,y,w-4,24},v);place(level[k],{8,y+27,w-101,27},v);place(mute[k],{w-86,y+27,53,25},v);place(tb[d+1],{w-30,y+27,36,25},v);
   if(v){meterAreas[k]={9,y+57,w-6,11};y+=73;}
  }
  header(4,"Channels");
  const bool sv=expanded[4];
  place(sourceSolo,{8,y,w/2-3,23},sv);place(outputSolo,{8+w/2,y,w/2-3,23},sv);
  place(soloInfo,{8,y+24,w-4,20},sv);
  for(int i=0;i<16;++i)place(speakers[i],{8+(i%8)*(w/8),y+46+(i/8)*24,w/8-3,22},sv);
  for(int i=0;i<16;++i)speakers[i].setVisible(sv&&i<cr::layouts[p.soloFormat()].n);
  for(int j=0;j<cr::GroupCount;++j)place(soloGroups[j],{8+j*(w/5),y+96,w/5-3,23},sv);
  place(center,{8,y+121,w/2-3,23},sv);place(front,{8+w/2,y+121,w/2-3,23},sv);
  place(all,{8,y+146,w-4,23},sv);if(sv)y+=173;
  header(5,"Downmix Presets");
  for(int j=0;j<cr::PresetCount;++j){
   place(presetButtons[j],{8,y+j*25,40,23},expanded[5]);place(presetMenus[j],{52,y+j*25,w-48,23},expanded[5]);
  }
  if(expanded[5])y+=104;
  header(6,"Monitors");for(int i=0;i<4;++i)place(mons[i],{8+i*w/4,y,w/4-3,23},expanded[6]);if(expanded[6])y+=28;
  header(7,"Phones");bool v=expanded[7];
  place(phoneSrc,{8,y,w-4,24},v);place(level[1],{w/2-40,y+28,105,84},v);place(mute[1],{8,y+47,64,24},v);place(tb[0],{8,y+76,64,24},v);
  if(v)meterAreas[1]={w-43,y+32,48,75};
  y+=v?118:0;
  header(8,"Main");v=expanded[8];
  place(mixListen,{8,y,w/2-3,23},v);place(extListen,{8+w/2,y,w/2-3,23},v);if(v)y+=28;
  place(level[0],{w/2-44,y+21,115,96},v);place(dim,{8,y+25,62,24},v);place(ref,{8,y+52,62,24},v);place(mute[0],{8,y+79,62,24},v);place(prevPreset,{8,y+121,30,23},v);place(downmix,{40,y+121,w-68,23},v);place(nextPreset,{w-26,y+121,30,23},v);place(talk,{8,y+148,w-4,24},v);
  if(v){meterAreas[0]={w-92,y+22,96,90};y+=177;}
  if(getHeight()!=y+4)setSize(getWidth(),y+4);
 }
 void paint(Graphics& g)override{
  g.fillAll(bg);
  for(int k=0;k<4;++k){
   auto r=meterAreas[k];if(r.isEmpty())continue;
   g.setColour(panel);g.fillRect(r);
   const int mon=p.monitor.load(),first=k==0?cr::monitorOffsets[mon]:k==1?24:k==2?26:28,n=k==0?cr::layouts[cr::monitorFormats[mon]].n:2;
   for(int c=0;c<n;++c){
    const float db=Decibels::gainToDecibels(p.outputPeak[first+c].load(),-72.f);const float f=std::clamp((db+72.f)/72.f,0.f,1.f);
    Rectangle<int> b;
    if(k<2)b={r.getX()+c*r.getWidth()/n,r.getY(),std::max(1,r.getWidth()/n-1),r.getHeight()};
    else b={r.getX()+c*r.getWidth()/n,r.getY(),r.getWidth()/n-2,r.getHeight()};
    g.setColour(Colour(18,24,28));g.fillRect(b);g.setColour(Colour(76,181,193));
    if(k<2)g.fillRect(b.removeFromBottom(roundToInt(b.getHeight()*f)));else g.fillRect(b.removeFromLeft(roundToInt(b.getWidth()*f)));
   }
  }
  
 }
};

class Setup final:public Component {
 ControlRoom& p;
 std::array<TextEditor,7> names;
 std::array<ComboBox,7> formats;
 std::array<Slider,3> settings;
public:
 explicit Setup(ControlRoom& owner):p(owner){
  for(int i=0;i<7;++i){
   names[i].setText(p.sourceName(i),false);names[i].onTextChange=[this,i]{p.setName(i,names[i].getText());};addAndMakeVisible(names[i]);
   for(int j=0;j<cr::FormatCount;++j)formats[i].addItem(cr::formatNames[j],j+1);
   formats[i].setSelectedId(p.formats[i].load()+1,dontSendNotification);formats[i].onChange=[this,i]{p.armed.store(false);p.clearSolo();p.formats[i].store(formats[i].getSelectedId()-1);};addAndMakeVisible(formats[i]);
  }
  std::array<std::atomic<float>*,3> vals{{&p.refLevel,&p.dimLevel,&p.tbLevel}};
  for(int i=0;i<3;++i){auto& sl=settings[i];auto* val=vals[i];sl.setRange(-80,0,.1);sl.setValue(val->load(),dontSendNotification);sl.setSliderStyle(Slider::LinearHorizontal);sl.setTextBoxStyle(Slider::TextBoxRight,false,65,22);sl.setTextValueSuffix(" dB");sl.onValueChange=[this,i,val]{val->store(float(settings[i].getValue()));};addAndMakeVisible(sl);}
 }
 void resized()override{
  for(int i=0;i<7;++i){names[i].setBounds(8,30+i*32,155,26);formats[i].setBounds(171,30+i*32,getWidth()-179,26);}
  for(int i=0;i<3;++i)settings[i].setBounds(92,290+i*37,getWidth()-100,28);
 }
 void paint(Graphics& g)override{
  g.fillAll(Colour(52,57,63));g.setColour(Colour(205,214,222));g.setFont(12.f);
  g.drawText("Source name / speaker format",8,4,getWidth()-16,22,Justification::centredLeft);
  const char* labels[]={"Reference","Dim amount","Talkback"};
  for(int i=0;i<3;++i)g.drawText(labels[i],8,290+i*37,82,28,Justification::centredLeft);
  g.drawFittedText("Fixed pins: Mix 1-7 = 1-112; external 7.1 = 113-120; stereo = 121-122; cues = 123-126; talkback = 127. Outputs: A 1-12, B 13-20, C 21-22, D 23-24, phones 25-26, cues 27-30. Speaker order is L R C LFE Ls Rs Lrs Rrs, then height channels (9.1.6 adds wides before heights). Verify with Diagnostics. Format changes mute all outputs. Test guard: -12 dBFS sample peak.",8,410,getWidth()-16,210,Justification::topLeft,15);
 }
};

class RoomEditor final:public AudioProcessorEditor {
 ControlRoom& p;
 Mixer mixer;
 Setup setup;
 Panel diagnostics;
 Viewport scroll;
 TextButton main{"Main"},config{"Setup"},diag{"Diagnostics"};
 int page=0;
 void show(int v){
  p.talk.store(false);
  if((page==2)!=(v==2))p.setDiagnostic(v==2);
  page=v;
  main.setToggleState(v==0,dontSendNotification);config.setToggleState(v==1,dontSendNotification);diag.setToggleState(v==2,dontSendNotification);
  scroll.setVisible(v==0);setup.setVisible(v==1);diagnostics.setVisible(v==2);
  if(v==0)mixer.refreshSources();
  setSize(v==2?700:370,v==2?722:730);resized();
 }
public:
 explicit RoomEditor(ControlRoom& owner):AudioProcessorEditor(owner),p(owner),mixer(owner),setup(owner),diagnostics(owner){
  addAndMakeVisible(main);addAndMakeVisible(config);addAndMakeVisible(diag);addAndMakeVisible(scroll);addChildComponent(setup);addChildComponent(diagnostics);
  scroll.setViewedComponent(&mixer,false);scroll.setScrollBarsShown(true,false);
  main.onClick=[this]{show(0);};config.onClick=[this]{show(1);};diag.onClick=[this]{show(2);};
  show(p.diagnostic.load()?2:0);
 }
 ~RoomEditor()override{p.talk.store(false);if(page==2)p.setDiagnostic(false);scroll.setViewedComponent(nullptr,false);}
 void resized()override{
  const int w=getWidth();
  main.setBounds(4,4,w/3-5,24);config.setBounds(w/3+2,4,w/3-5,24);diag.setBounds(w*2/3+2,4,w/3-5,24);
  scroll.setBounds(0,32,w,getHeight()-32);setup.setBounds(0,32,w,getHeight()-32);diagnostics.setBounds(0,32,700,690);
  if(page==0)mixer.setSize(w-17,mixer.getHeight());
 }
 void paint(Graphics& g)override{g.fillAll(Colour(52,57,63));}
};

AudioProcessorEditor* ControlRoom::createEditor(){return new RoomEditor(*this);}
}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new ControlRoom();}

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
 std::atomic<int> mainSource{0},monitor{0},external{0},mainCue{-1};
 std::atomic<bool> externalActive{false};
 std::array<std::array<std::atomic<int>,cr::PresetCount>,4> presets{};
 std::array<std::atomic<int>,4> presetSlot{};
 int baseSource()const{return cr::effectiveSource(mainSource.load(),external.load(),externalActive.load());}
 int cueProgram(int cue)const{int src=source[std::clamp(cue,0,3)+1].load();return src<0?baseSource():std::clamp(src,0,cr::SourceCount-1);}
 int listeningSource()const{int c=mainCue.load();return c<0?baseSource():cueProgram(c);}
 int listeningFormat()const{return mainCue.load()<0?format(baseSource()):cr::Stereo;}
 bool available(int src)const{return cr::sourceAvailable(src,formats[6].load());}
 void muteAll(){for(auto& m:muted)m.store(true);talk.store(false);}
 void chooseCue(int c){c=std::clamp(c,-1,3);if(mainCue.load()!=c)clearSolo();mainCue.store(c);}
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
 std::array<std::atomic<int>,5> source{};
 std::array<std::atomic<float>,6> levels{};
 std::array<std::atomic<bool>,6> muted{};
 std::array<std::atomic<bool>,5> tbTo{};
 std::atomic<float> refLevel{-30.f},dimLevel{-20.f},tbLevel{-30.f};
 std::atomic<unsigned> speakerSolo{0};
 std::atomic<bool> soloSource{false};
 std::atomic<int> soloListen{cr::NormalListen};
 void clearSolo(){speakerSolo.store(0);soloListen.store(cr::NormalListen);}
 void chooseMix(int i){i=std::clamp(i,0,6);if(mainSource.load()!=i||externalActive.load()||mainCue.load()>=0)clearSolo();mainSource.store(i);externalActive.store(false);mainCue.store(-1);}
 void chooseExternal(int i){i=std::clamp(i,0,1);if(externalActive.load()&&external.load()!=i)clearSolo();external.store(i);}
 void chooseExternalMode(bool on){if(externalActive.load()!=on||mainCue.load()>=0)clearSolo();externalActive.store(on);mainCue.store(-1);}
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
   auto* ptr=&a;add(id,name,2,a.load()?1.f:0.f,[ptr]{return ptr->load()?1.f:0.f;},[ptr](float v){ptr->store(v>=.5f);},[](float v){return v>=.5f?"On":"Off";});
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
  add("cr_arm","CR Output Enable",2,1,[this]{return !diagnostic.load()?1.f:0.f;},[this](float v){if(!diagnostic.load()){if(v<.5f)muteAll();armed.store(true);}},[](float v){return v>=.5f?"Enabled":"Muted";});
  choice("cr_mix","CR Mix Source",7,0,[this]{return mainSource.load();},[this](int v){chooseMix(v);},[this](int v){return sourceName(v);});
  choice("cr_external","CR External Source",2,0,[this]{return external.load();},[this](int v){chooseExternal(v);},[this](int v){return sourceName(7+v);});
  choice("cr_ext_mode","CR External Active",2,0,[this]{return int(externalActive.load());},[this](int v){chooseExternalMode(v!=0);},[](int v){return v?"Ext":"Mix";});
  choice("cr_monitor","CR Monitor",4,0,[this]{return monitor.load();},[this](int v){chooseMonitor(v);},[](int v){return String::charToString('A'+v)+" "+cr::formatNames[cr::monitorFormats[v]];});
  choice("cr_preset","CR Downmix Slot",4,0,[this]{return presetSlot[monitor.load()].load();},[this](int v){selectPreset(monitor.load(),v);},[this](int v){int p=presets[monitor.load()][v].load();return p==cr::Unused?String("Unused"):p==cr::Auto?String("Auto / Native"):String(cr::formatNames[p]);});
  for(int i=0;i<4;++i)choice("cr_preset_format"+String(i),"CR Downmix "+String(i+1)+" Format",cr::FormatCount+2,cr::defaultPreset(0,i)+2,[this,i]{return presets[monitor.load()][i].load()+2;},{},[](int v){return v==0?String("Unused"):v==1?String("Auto / Native"):String(cr::formatNames[v-2]);});
  for(int i=0;i<3;++i){
   choice("cr_src"+String(i),"CR "+String(names[i+1])+" Source",12,i==0?0:9+i,[this,i]{return std::clamp(source[i].load()+1,0,11);},[this,i](int v){source[i].store(v-1);clearSolo();},[this](int v){return v?sourceName(v-1):String("Follow Main");});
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
   choice("cr_main_cue","CR Main Cue",5,0,[this]{return mainCue.load()+1;},[this](int v){chooseCue(v-1);},[](int v){return v?String("Cue ")+String(v):String("Mix / Ext");});
   for(int i=4;i<6;++i){
    String name="Cue "+String(i-1);
    add("cr_level"+String(i),"CR "+name+" Level",0,.625f,[this,i]{return (levels[i].load()+80.f)/80.f;},[this,i](float v){levels[i].store(v*80.f-80.f);},[](float v){return String(v*80.f-80.f,1)+" dB";});
    boolParam("cr_mute"+String(i),"CR "+name+" Mute",muted[i]);
    boolParam("cr_tb"+String(i-1),"CR "+name+" Talkback",tbTo[i-1]);
   }
   for(int i=0;i<5;++i){
    const String name=i==0?String("Phones"):"Cue "+String(i);
    choice("cr_src_extended"+String(i),"CR "+name+" Source Extended",14,i==0?0:i+9,[this,i]{return source[i].load()+1;},[this,i](int v){source[i].store(v-1);clearSolo();},[this](int v){return v?sourceName(v-1):String("Follow Main");});
   }
   add("cr_aux_cue_available","CR Extra Cue Inputs",2,1,[this]{return available(11)?1.f:0.f;},{},[](float v){return v>.5f?"Available":"Mix 7 uses pins";});
 }

 int soloFormat()const{return soloSource.load()?listeningFormat():cr::monitorFormats[std::clamp(monitor.load(),0,3)];}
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
  switch(i){case 7:return "External 7.1";case 8:return "External Stereo";case 9:return "Cue 1";case 10:return "Cue 2";case 11:return "Cue 3";case 12:return "Cue 4";default:return "Follow Main";}
 }
 void setName(int i,const String& name){const ScopedLock l(nameLock);names[i]=name.substring(0,40);}
 int format(int i)const{return i<7?formats[std::clamp(i,0,6)].load():i==7?cr::SevenOne:cr::Stereo;}
 void setDiagnostic(bool on){armed.store(false);muteAll();clearSolo();diagnostic.store(on);if(!on)armed.store(true);}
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
  if(!fading&&!muted[0].load()&&available(main)){
   const float db=(reference.load()?refLevel.load():levels[0].load())+(dim.load()?dimLevel.load():0.f);
   if(mainCue.load()>=0)cr::patchCueMain(target,cr::offsets[main],format(main),activeMonitor,selectedPreset(activeMonitor),cr::gain(db),speakerSolo.load(),soloSource.load(),soloListen.load());
    else cr::patchSolo(target,cr::offsets[main],format(main),activeMonitor,selectedPreset(activeMonitor),cr::gain(db),speakerSolo.load(),soloSource.load(),soloListen.load());
  }
  for(int d=0;d<5;++d){
    if(muted[d+1].load())continue;
    int src=source[d].load();src=src<0?(d==0?main:baseSource()):std::clamp(src,0,cr::SourceCount-1);
    if(!available(src))continue;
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
  for(int i=0;i<6;++i){levels[i].store(-30.f);muted[i].store(true);}
  for(int i=0;i<5;++i){source[i].store(i==0?-1:8+i);tbTo[i].store(i!=0);}
   armed.store(true);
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
  armed.store(false);muteAll();clearSolo();rate.store(std::max(1.,sr));
  const int n=std::max(1,maxBlock);
  single.prepare(n);dual.prepare(n);capacity.store(n);
  gains={};activeMonitor=std::clamp(monitor.load(),0,3);lastDiagnostic=diagnostic.load();talk.store(false);setLatencySamples(0);
  for(int i=0;i<channels;++i){inputPeak[i].store(0);outputPeak[i].store(0);inputLive[i].store(false);outputLive[i].store(false);}
  inCount.store(getTotalNumInputChannels());outCount.store(getTotalNumOutputChannels());armed.store(!diagnostic.load());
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
 void processBlockBypassed(AudioBuffer<float>& b,MidiBuffer&)override{muteAll();armed.store(!diagnostic.load());gains={};silenceOutputs(b);}
 void processBlockBypassed(AudioBuffer<double>& b,MidiBuffer&)override{muteAll();armed.store(!diagnostic.load());gains={};silenceOutputs(b);}
 void getStateInformation(MemoryBlock& dest)override{
  XmlElement xml("ControlRoomDiagnostic");
  xml.setAttribute("version",4);xml.setAttribute("mainCue",mainCue.load());xml.setAttribute("trim",double(trim.load()));
  xml.setAttribute("main",mainSource.load());xml.setAttribute("monitor",monitor.load());
  xml.setAttribute("external",external.load());xml.setAttribute("externalActive",externalActive.load());
  for(int m=0;m<4;++m){xml.setAttribute("slot"+String(m),presetSlot[m].load());for(int j=0;j<cr::PresetCount;++j)xml.setAttribute("preset"+String(m)+"_"+String(j),presets[m][j].load());}
  xml.setAttribute("refLevel",double(refLevel.load()));xml.setAttribute("dimLevel",double(dimLevel.load()));xml.setAttribute("tbLevel",double(tbLevel.load()));
  for(int i=0;i<7;++i){xml.setAttribute("format"+String(i),formats[i].load());xml.setAttribute("name"+String(i),sourceName(i));}
  for(int i=0;i<6;++i){xml.setAttribute("level"+String(i),double(levels[i].load()));xml.setAttribute("mute"+String(i),muted[i].load());}
  for(int i=0;i<5;++i){xml.setAttribute("source"+String(i),source[i].load());xml.setAttribute("tb"+String(i),tbTo[i].load());}
  String bits;bits.preallocateBytes(channels*channels+1);
  for(auto& row:routes)for(auto& cell:row)bits+=cell.load()?"1":"0";
  xml.addTextElement(bits);copyXmlToBinary(xml,dest);
 }
 void setStateInformation(const void* data,int n)override{
  clearRoutes();muteAll();mainCue.store(-1);diagnostic.store(false);armed.store(true);trim.store(-30.f);talk.store(false);dim.store(false);reference.store(false);clearSolo();soloSource.store(false);external.store(0);externalActive.store(false);mainSource.store(0);
  for(int m=0;m<4;++m){presetSlot[m].store(0);for(int j=0;j<cr::PresetCount;++j)presets[m][j].store(cr::defaultPreset(m,j));}
  auto x=getXmlFromBinary(data,n);
  if(!x||!x->hasTagName("ControlRoomDiagnostic")||(x->getIntAttribute("version")<1||x->getIntAttribute("version")>4))return;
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
   if(x->getIntAttribute("version")>=3){
     mainCue.store(std::clamp(x->getIntAttribute("mainCue",-1),-1,3));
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
   for(int i=0;i<6;++i){levels[i].store(dbValue("level"+String(i),-30));muted[i].store(true);}
   for(int i=0;i<5;++i){source[i].store(std::clamp(x->getIntAttribute("source"+String(i),i==0?-1:8+i),-1,cr::SourceCount-1));tbTo[i].store(x->getBoolAttribute("tb"+String(i),i!=0));}
  }
  // Always restore muted destinations; normal operation needs no global arm.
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

#include "ControlRoomMixer.h"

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
   formats[i].setSelectedId(p.formats[i].load()+1,dontSendNotification);formats[i].onChange=[this,i]{p.muteAll();p.clearSolo();p.formats[i].store(formats[i].getSelectedId()-1);};addAndMakeVisible(formats[i]);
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
  g.drawFittedText("Fixed pins: Mix 1-7 = 1-112; external 7.1 = 113-120; stereo = 121-122; cues 1/2 = 123-126; cues 3/4 = 109-112 (only if Mix 7 uses <=12 channels); talkback = 127. Outputs: A 1-12, B 13-20, C 21-22, D 23-24, phones 25-26, cues 27-34. Speaker order is L R C LFE Ls Rs Lrs Rrs, then height channels (9.1.6 adds wides before heights). Verify with Diagnostics. Format changes mute all outputs. Test guard: -12 dBFS sample peak.",8,410,getWidth()-16,210,Justification::topLeft,15);
 }
};

class RoomMeter final:public Component,private Timer {
 ControlRoom& p;
public:
 explicit RoomMeter(ControlRoom& owner):p(owner){startTimerHz(25);}
 void timerCallback()override{if(isShowing())repaint();}
 void paint(Graphics& g)override{
  g.fillAll(Colour(37,42,47));const int w=getWidth(),row=(getHeight()-12)/6;
  const char* names[]={"Main","Phones","Cue 1","Cue 2","Cue 3","Cue 4"};
  for(int d=0;d<6;++d){
   const int y=6+d*row,mon=p.monitor.load(),first=d==0?cr::monitorOffsets[mon]:cr::destOffsets[d-1],n=d==0?cr::layouts[cr::monitorFormats[mon]].n:2;
   g.setColour(Colour(88,95,101));g.fillRoundedRectangle(Rectangle<float>(6.f,float(y),float(w-12),21.f),3);g.setColour(Colours::white);g.setFont(12.f);
   g.drawText(names[d],12,y,w-24,21,Justification::centredLeft);g.drawText(p.muted[d].load()?"MUTE":d==0?cr::formatNames[cr::monitorFormats[mon]]:"Stereo",12,y,w-24,21,Justification::centredRight);
   const int bw=(w-43)/n,h=std::max(10,row-33);
   g.setColour(Colour(7,10,13));g.fillRoundedRectangle(Rectangle<float>(6.f,float(y+24),float(w-12),float(h)),3);
   for(int i=0;i<n;++i){auto r=Rectangle<int>(9+i*bw,y+26,std::max(1,bw-2),h-4);float db=Decibels::gainToDecibels(p.outputPeak[first+i].load(),-60.f);
    g.setColour(Colour(19,25,29));g.fillRect(r);g.setGradientFill(ColourGradient(Colour(232,165,54),0,float(r.getY()),Colour(67,154,192),0,float(r.getBottom()),false));g.fillRect(r.removeFromBottom(roundToInt(r.getHeight()*jlimit(0.f,1.f,(db+60)/60))));
   }
   g.setColour(Colour(147,156,161));g.setFont(9.f);for(int db:{0,-12,-24,-40})g.drawText(String(-db),w-31,y+24+(-db)*h/60-4,22,9,Justification::centredRight);
  }
 }
};
class RoomEditor final:public AudioProcessorEditor {
 ControlRoom& p;
 RoomLook look;
 Mixer mixer;
 RoomMeter meter;
 Setup setup;
 Panel diagnostics;
 TextButton main{"CR"},meterTab{"Meter"},mainTab{"Main"},config{"Setup"},diag{"Diagnostics"};
 int page=0;
 void show(int v){
  p.talk.store(false);
  if((page==2)!=(v==2))p.setDiagnostic(v==2);
  page=v;
  main.setToggleState(v==0,dontSendNotification);meterTab.setToggleState(v==3,dontSendNotification);mainTab.setToggleState(v==0||v==3,dontSendNotification);config.setToggleState(v==1,dontSendNotification);diag.setToggleState(v==2,dontSendNotification);
  mixer.setVisible(v==0);meter.setVisible(v==3);setup.setVisible(v==1);diagnostics.setVisible(v==2);
  if(v==0)mixer.refreshSources();
  setSize(v==2?700:v==1?370:296,v==2?748:730);resized();
 }
public:
 explicit RoomEditor(ControlRoom& owner):AudioProcessorEditor(owner),p(owner),mixer(owner),meter(owner),setup(owner),diagnostics(owner){
  setLookAndFeel(&look);
  for(auto* b:{&main,&meterTab,&mainTab,&config,&diag}){b->setColour(TextButton::buttonColourId,Colour(79,88,95));b->setColour(TextButton::buttonOnColourId,Colour(139,153,163));b->setComponentID("rack");addAndMakeVisible(*b);}
  addAndMakeVisible(mixer);addChildComponent(meter);addChildComponent(setup);addChildComponent(diagnostics);
  
  main.onClick=[this]{show(0);};mainTab.onClick=[this]{show(0);};meterTab.onClick=[this]{show(3);};config.onClick=[this]{show(1);};diag.onClick=[this]{show(2);};
  show(p.diagnostic.load()?2:0);
 }
 ~RoomEditor()override{p.talk.store(false);if(page==2)p.setDiagnostic(false);setLookAndFeel(nullptr);}
 void resized()override{
  const int w=getWidth();
  main.setBounds(4,3,w/2-5,24);meterTab.setBounds(w/2+1,3,w/2-5,24);mainTab.setBounds(4,getHeight()-26,w/3-5,23);config.setBounds(w/3+2,getHeight()-26,w/3-5,23);diag.setBounds(w*2/3+2,getHeight()-26,w/3-5,23);
  mixer.setBounds(0,30,w,getHeight()-58);meter.setBounds(0,30,w,getHeight()-58);setup.setBounds(0,30,w,getHeight()-58);diagnostics.setBounds(0,30,700,690);
  
 }
 void paint(Graphics& g)override{g.fillAll(Colour(52,57,63));}
};

AudioProcessorEditor* ControlRoom::createEditor(){return new RoomEditor(*this);}
}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new ControlRoom();}

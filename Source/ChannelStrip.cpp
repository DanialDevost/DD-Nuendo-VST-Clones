#include <JuceHeader.h>
#include "EQCore.h"
#include "EmbeddedPainter.h"
#include "StripDSP.h"
#include "EmbeddedStripRack.h"
#include <functional>
#include <iterator>
#include <pluginterfaces/base/funknown.h>
#include <pluginterfaces/base/ftypes.h>
#include <cstring>
namespace reaper {
using namespace Steinberg; using INT_PTR=Steinberg::TPtrInt; using uint32=Steinberg::uint32;
#include "extern/reaper_plugin_fx_embed.h"
#include "extern/reaper_vst3_interfaces.h"
DEF_CLASS_IID(IReaperHostApplication)
DEF_CLASS_IID(IReaperUIEmbedInterface)
}
using namespace juce;
namespace stripui {
using namespace ddstrip;
struct Spec {const char* id;const char* label;const char* unit;float min,max,def,step,skew;};
constexpr Spec gate[]={{"gateThreshold","Threshold"," dB",-80,0,-45,.1f,1},{"gateRange","Range"," dB",0,80,60,.1f,1},{"gateAttack","Attack"," ms",.1f,100,2,.1f,.4f},{"gateHold","Hold"," ms",0,1000,50,1,.4f},{"gateRelease","Release"," ms",5,2000,150,1,.4f}};
constexpr Spec comp[]={{"compThreshold","Threshold"," dB",-60,0,-18,.1f,1},{"compRatio","Ratio",":1",1,20,4,.1f,.5f},{"compAttack","Attack"," ms",.1f,100,10,.1f,.5f},{"compRelease","Release"," ms",1,2000,100,.1f,.4f},{"compKnee","Knee"," dB",0,24,6,.1f,1},{"compMakeup","Makeup"," dB",-12,24,0,.1f,1},{"compHold","Hold"," ms",0,5000,0,.1f,.4f},{"compAnalysis","Analysis"," %",0,100,0,1,1},{"compDryMix","DryMix"," %",0,100,0,1,1}};
constexpr Spec de[]={{"deFreq","Frequency"," Hz",2000,16000,6500,1,.65f},{"deThreshold","Threshold"," dB",-60,0,-25,.1f,1},{"deRange","Range"," dB",0,24,12,.1f,1},{"deAttack","Attack"," ms",.1f,20,1,.1f,.45f},{"deRelease","Release"," ms",5,500,60,1,.45f}};
constexpr Spec sat[]={{"satDrive","Drive"," dB",0,30,6,.1f,1},{"satMix","Mix"," %",0,100,100,.1f,1},{"satOutput","Output"," dB",-24,12,0,.1f,1}};
constexpr Spec limit[]={{"limitInput","Input"," dB",-12,24,0,.1f,1},{"limitCeiling","Ceiling"," dBTP",-12,0,-1,.1f,1},{"limitRelease","Release"," ms",10,1000,100,1,.4f}};
struct ModuleInfo {const char* name;const char* title;const char* enabled;uint32_t colour;const Spec* specs;int count;};
constexpr ModuleInfo info[]={
 {"GATE","Noise Gate","gateOn",0xff55c05e,gate,int(std::size(gate))},
 {"COMP","Standard Comp","compOn",0xff4c87c0,comp,int(std::size(comp))},
 {"EQ","Equalizer","eqOn",0xff3e7e31,nullptr,0},
 {"TOOLS","De-Esser","deOn",0xff4c87c0,de,int(std::size(de))},
 {"SAT","Tube Saturation","satOn",0xffc03939,sat,int(std::size(sat))},
 {"LIMIT","TP Brickwall","limitOn",0xffc03939,limit,int(std::size(limit))}
};
}
class EQ;
class Embedded final : public VST3ClientExtensions {
public:
 explicit Embedded(EQ& p): owner(p),ui(*this){}
 int32_t queryIEditController(const Steinberg::TUID id,void** obj) override {return ui.queryInterface(id,obj);}
 Steinberg::TPtrInt dispatch(int,Steinberg::TPtrInt,Steinberg::TPtrInt);
private:
 EQ& owner;
 struct UI final : reaper::IReaperUIEmbedInterface {
  explicit UI(Embedded& e):parent(e){} Embedded& parent; std::atomic<Steinberg::uint32> refs{1};
  Steinberg::uint32 PLUGIN_API addRef() override{return ++refs;}
  Steinberg::uint32 PLUGIN_API release() override{return --refs;}
  Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID id,void** obj) override {if(!obj)return Steinberg::kInvalidArgument; if(std::memcmp(id,iid,sizeof(Steinberg::TUID))==0){*obj=this;addRef();return Steinberg::kResultOk;}*obj=nullptr;return Steinberg::kNoInterface;}
  Steinberg::TPtrInt embed_message(int m,Steinberg::TPtrInt a,Steinberg::TPtrInt b) override{return parent.dispatch(m,a,b);}
 }ui;
 int selected=-1,dragModule=-1,pressX=0,pressY=0;
 float startValue=0.f;
 juce::RangedAudioParameter* adjusting=nullptr;
 void endInteraction();
};
class MeterParam final : public AudioParameterFloat {
public: MeterParam(const char* id,const char* name,float range):AudioParameterFloat(ParameterID{id,1},name,NormalisableRange<float>(0,range),0){} bool isAutomatable() const override{return false;} };
class WidthParam final : public AudioParameterChoice {
public: WidthParam(const StringArray& choices):AudioParameterChoice(ParameterID{"processingChannels",1},"Processing Channels",choices,ddstrip::allChannelsChoice){}
 bool isAutomatable()const override{return false;}
};
class EQ final : public AudioProcessor, private Timer {
 enum RawIndex {raw_preOn,raw_preLCOn,raw_preHCOn,raw_preLC,raw_preHC,raw_preLCSlope,raw_preHCSlope,raw_preGain,raw_prePhase,raw_gateOn,raw_compOn,raw_compExternal,raw_deOn,raw_satOn,raw_limitOn,raw_gateThreshold,raw_gateRange,raw_gateAttack,raw_gateHold,raw_gateRelease,raw_compThreshold,raw_compRatio,raw_compAttack,raw_compRelease,raw_compKnee,raw_compMakeup,raw_deFreq,raw_deThreshold,raw_deRange,raw_deAttack,raw_deRelease,raw_satDrive,raw_satMix,raw_satOutput,raw_limitInput,raw_limitCeiling,raw_limitRelease,raw_compAutoRelease,raw_compAutoMakeup,raw_compHold,raw_compAnalysis,raw_compDryMix,raw_compSoftKnee,raw_compHighRatio,raw_count};
 std::array<std::atomic<float>*,raw_count> raw{};
 float value(RawIndex i)const{return raw[i]->load(std::memory_order_relaxed);}
 void bindRaw(){const char* names[]={"preOn","preLCOn","preHCOn","preLC","preHC","preLCSlope","preHCSlope","preGain","prePhase","gateOn","compOn","compExternal","deOn","satOn","limitOn","gateThreshold","gateRange","gateAttack","gateHold","gateRelease","compThreshold","compRatio","compAttack","compRelease","compKnee","compMakeup","deFreq","deThreshold","deRange","deAttack","deRelease","satDrive","satMix","satOutput","limitInput","limitCeiling","limitRelease","compAutoRelease","compAutoMakeup","compHold","compAnalysis","compDryMix","compSoftKnee","compHighRatio"};for(int i=0;i<raw_count;++i)raw[i]=params.getRawParameterValue(names[i]);}
public:
 static String id(int i,const char* suffix){return "b"+String(i+1)+suffix;}
 static StringArray widthChoices(){StringArray a{"Mono","Stereo"};for(int n=3;n<=16;++n)a.add(String(n)+" ch");a.add("All main pins");return a;}
 static AudioProcessorValueTreeState::ParameterLayout layout(){AudioProcessorValueTreeState::ParameterLayout l;
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"eqOn",1},"EQ Enabled",true));
 const double defaults[]={100,500,2000,10000}; const char* names[]={"Low","Low Mid","High Mid","High"};
 for(int i=0;i<4;++i){String n=names[i];l.add(std::make_unique<AudioParameterBool>(ParameterID{id(i,"on"),1},n+" Enabled",false));
 NormalisableRange<float> f(20.f,20000.f,0.1f);f.setSkewForCentre(632.4555f);
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{id(i,"hz"),1},n+" Frequency",f,float(defaults[i])));
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{id(i,"db"),1},n+" Gain",NormalisableRange<float>(-24,24,.1f),0.f));
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{id(i,"q"),1},n+" Q",NormalisableRange<float>(.1f,10.f,.01f,.45f),.707f));
 if(i==0||i==3)l.add(std::make_unique<AudioParameterChoice>(ParameterID{id(i,"type"),1},n+" Type",i==0?StringArray{"Bell","Low Shelf","Low Cut"}:StringArray{"Bell","High Shelf","High Cut"},0));}
 // PRE parameters are appended to preserve the existing EQ automation IDs.
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"preOn",1},"Pre Enabled",true));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"preHCOn",1},"Pre High Cut Enabled",false));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"preLCOn",1},"Pre Low Cut Enabled",false));
 NormalisableRange<float> pf(20.f,20000.f,.1f);pf.setSkewForCentre(632.4555f);
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{"preHC",1},"Pre High Cut",pf,20000.f));
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{"preLC",1},"Pre Low Cut",pf,20.f));
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{"preGain",1},"Pre Gain",NormalisableRange<float>(-24.f,24.f,.1f),0.f));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"prePhase",1},"Pre Polarity Invert",false));
 // Append strip parameters after the original EQ/Pre parameter IDs.
 for(int m=0;m<ddstrip::Count;++m){const auto& mi=stripui::info[m];if(m!=ddstrip::Eq)l.add(std::make_unique<AudioParameterBool>(ParameterID{mi.enabled,1},String(mi.title)+" Enabled",false));for(int j=0;j<(m==ddstrip::Comp?6:mi.count);++j){const auto& v=mi.specs[j];l.add(std::make_unique<AudioParameterFloat>(ParameterID{v.id,1},String(mi.name)+" "+v.label,NormalisableRange<float>(v.min,v.max,v.step,v.skew),v.def));}}
 l.add(std::make_unique<MeterParam>("gateGR","Gate Gain Reduction",80));
 l.add(std::make_unique<MeterParam>("compGR","Comp Gain Reduction",24));
 l.add(std::make_unique<MeterParam>("deGR","De-Esser Gain Reduction",24));
 l.add(std::make_unique<MeterParam>("limitGR","Limiter Gain Reduction",24));
 // Append after all existing parameters to preserve automation identity.
 l.add(std::make_unique<AudioParameterChoice>(ParameterID{"preLCSlope",1},"Pre Low Cut Slope",StringArray{"6 dB/Oct","12 dB/Oct","24 dB/Oct","36 dB/Oct","48 dB/Oct"},1));
 l.add(std::make_unique<AudioParameterChoice>(ParameterID{"preHCSlope",1},"Pre High Cut Slope",StringArray{"6 dB/Oct","12 dB/Oct","24 dB/Oct","36 dB/Oct","48 dB/Oct"},1));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"compExternal",1},"Comp External Sidechain",false));
 l.add(std::make_unique<WidthParam>(widthChoices()));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"compAutoRelease",1},"Comp Auto Release",false));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"compAutoMakeup",1},"Comp Auto Makeup",false));
 for(int i=6;i<9;++i){const auto& v=stripui::comp[i];l.add(std::make_unique<AudioParameterFloat>(ParameterID{v.id,1},String("COMP ")+v.label,NormalisableRange<float>(v.min,v.max,v.step,v.skew),v.def));}
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"compSoftKnee",1},"Comp Soft Knee",true));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"compHighRatio",1},"Comp High Ratio",false));
 return l;}
 AudioProcessorValueTreeState params{*this,nullptr,"ChannelStripState",layout()};
 EQ():AudioProcessor(BusesProperties().withInput("Input",AudioChannelSet::stereo(),true).withInput("Sidechain",AudioChannelSet::stereo(),true).withOutput("Output",AudioChannelSet::stereo(),true)),embed(*this){bindRaw();global=params.getRawParameterValue("eqOn");for(int i=0;i<4;++i){on[i]=params.getRawParameterValue(id(i,"on"));hz[i]=params.getRawParameterValue(id(i,"hz"));db[i]=params.getRawParameterValue(id(i,"db"));q[i]=params.getRawParameterValue(id(i,"q"));type[i]=(i==0||i==3)?params.getRawParameterValue(id(i,"type")):nullptr;}const char* mids[]={"gateGR","compGR","deGR","limitGR"};for(int i=0;i<4;++i)meterParams[i]=params.getParameter(mids[i]);startTimerHz(30);}
 ~EQ() override {stopTimer();}
 void timerCallback() override {publishLatency();const int mods[]={ddstrip::Gate,ddstrip::Comp,ddstrip::Tools,ddstrip::Limit};const RawIndex enables[]={raw_gateOn,raw_compOn,raw_deOn,raw_limitOn};for(int i=0;i<4;++i){auto* p=meterParams[i];const float old=p->getValue();if(value(enables[i])<=.5f||(i==3&&zeroActive.load())){if(old!=0.f)p->setValueNotifyingHost(0.f);continue;}float v=p->convertTo0to1(jlimit(0.f,i==0?80.f:24.f,std::abs(gr(mods[i]))));if(std::abs(old-v)>.0001f)p->setValueNotifyingHost(v);}}
 ceq::Band band(int i) const {int t=type[i]?int(type[i]->load()):0;return {on[i]->load()>.5f,hz[i]->load(),db[i]->load(),q[i]->load(),t==0?ceq::Type::Bell:t==1?(i==0?ceq::Type::LowShelf:ceq::Type::HighShelf):(i==0?ceq::Type::HighPass:ceq::Type::LowPass)};}
 bool enabled()const{return global->load()>.5f;}
 double sampleRate() const{return sr.load();}
 float pre(const char* key)const{return params.getRawParameterValue(key)->load();}
 static std::array<ceq::Coeff,4> cutStages(bool on,bool highPass,double hz,double sr,int choice){
  std::array<ceq::Coeff,4> c{};if(!on)return c;
  sr=std::max(1000.,sr);hz=std::clamp(hz,10.,sr*.49);
  const int orders[]={1,2,4,6,8};const int n=orders[std::clamp(choice,0,4)];
  if(n==1){const double k=std::tan(ceq::pi*hz/sr),a=(k-1)/(k+1),b=highPass?1/(1+k):k/(1+k);c[0]={b,highPass?-b:b,0,a,0};return c;}
  for(int i=0;i<n/2;++i){const double q=1/(2*std::cos(ceq::pi*(2*i+1)/(2*n)));
   c[i]=ceq::design({true,hz,0,q,highPass?ceq::Type::HighPass:ceq::Type::LowPass},sr);}
  return c;
 }
 using FilterKey=std::array<float,28>;
 FilterKey filterKey()const{
  FilterKey k{};k[0]=value(raw_preOn);k[1]=value(raw_preLCOn);k[2]=value(raw_preHCOn);k[3]=value(raw_preLC);k[4]=value(raw_preHC);k[5]=value(raw_preLCSlope);k[6]=value(raw_preHCSlope);k[7]=enabled()?1.f:0.f;
  for(int i=0;i<4;++i){int j=8+i*5;k[j]=on[i]->load();k[j+1]=hz[i]->load();k[j+2]=db[i]->load();k[j+3]=q[i]->load();k[j+4]=type[i]?type[i]->load():0.f;}return k;
 }
 std::array<ceq::Coeff,12> coeffs()const{return designFilters(filterKey());}
 std::array<ceq::Coeff,12> designFilters(const FilterKey& k)const{
  std::array<ceq::Coeff,12> c{};
  if(k[0]>.5f){
   auto lc=cutStages(k[1]>.5f,true,k[3],sampleRate(),int(k[5]));
   auto hc=cutStages(k[2]>.5f,false,k[4],sampleRate(),int(k[6]));
   c[0]=lc[0];c[1]=hc[0];for(int i=1;i<4;++i){c[5+i]=lc[i];c[8+i]=hc[i];}
  }
  if(k[7]>.5f)for(int i=0;i<4;++i){const int j=8+i*5,t=int(k[j+4]);ceq::Band b{k[j]>.5f,k[j+1],k[j+2],k[j+3],t==0?ceq::Type::Bell:t==1?(i==0?ceq::Type::LowShelf:ceq::Type::HighShelf):(i==0?ceq::Type::HighPass:ceq::Type::LowPass)};c[i+2]=ceq::design(b,sampleRate());}
  return c;
 }
 bool zeroMode()const{return value(raw_limitOn)<=.5f;}
 bool zeroApplied()const{return zeroActive.load();}
 int fullLatency()const{return std::max(ddstrip::TruePeakModel::taps,int(std::ceil(sampleRate()*.005)));}
 // Publish on the message thread, including while transport is stopped.
 // DSP consumes only the mode whose PDC has already been announced.
 void publishLatency(){const bool zero=zeroMode();const int wanted=zero?0:fullLatency();if(getLatencySamples()!=wanted)setLatencySamples(wanted);zeroPublished.store(zero,std::memory_order_release);}
 void applyLatencyMode(){const bool wanted=zeroPublished.load(std::memory_order_acquire);if(wanted==zeroActive.load())return;strip.setZero(wanted);keyDelay.clear();keyRunning=false;zeroActive.store(wanted);}
 int mainPinCount()const{return negotiatedMain.load();}
 int keyPinCount()const{return negotiatedKey.load();}
 int rackPage()const{return strip_embed::validPage(embeddedPage.load());}
 void setRackPage(int page){page=strip_embed::validPage(page);if(embeddedPage.exchange(page)!=page)updateHostDisplay();}
 ddstrip::Order order()const{return ddstrip::unpack(orderCode.load());}
 void moveModule(int from,int to){if(from==to)return;orderCode.store(ddstrip::pack(ddstrip::move(order(),from,to)));updateHostDisplay();}
 float gr(int m)const{return meters[m].load();}
 ddstrip::Settings stripSettings(bool activeOnly=false)const{ddstrip::Settings x;
 x.gate=value(raw_gateOn)>.5f;x.comp=value(raw_compOn)>.5f;x.compExternal=value(raw_compExternal)>.5f;x.tools=value(raw_deOn)>.5f;x.sat=value(raw_satOn)>.5f;x.limit=value(raw_limitOn)>.5f;
 #define READ_STRIP(v) x.v=value(raw_##v)
 if(!activeOnly||x.gate){READ_STRIP(gateThreshold);READ_STRIP(gateRange);READ_STRIP(gateAttack);READ_STRIP(gateHold);READ_STRIP(gateRelease);}
 if(!activeOnly||x.comp){READ_STRIP(compThreshold);READ_STRIP(compRatio);READ_STRIP(compAttack);READ_STRIP(compRelease);READ_STRIP(compKnee);READ_STRIP(compMakeup);x.compAutoRelease=value(raw_compAutoRelease)>.5f;x.compAutoMakeup=value(raw_compAutoMakeup)>.5f;READ_STRIP(compHold);READ_STRIP(compAnalysis);READ_STRIP(compDryMix);x.compSoftKnee=value(raw_compSoftKnee)>.5f;x.compHighRatio=value(raw_compHighRatio)>.5f;}
 if(!activeOnly||x.tools){READ_STRIP(deFreq);READ_STRIP(deThreshold);READ_STRIP(deRange);READ_STRIP(deAttack);READ_STRIP(deRelease);}
 if(!activeOnly||x.sat){READ_STRIP(satDrive);READ_STRIP(satMix);READ_STRIP(satOutput);}
 if(!activeOnly||x.limit){READ_STRIP(limitInput);READ_STRIP(limitCeiling);READ_STRIP(limitRelease);}
 #undef READ_STRIP
 return x;}
 std::array<float,3> preGainKey()const{return {value(raw_preOn),value(raw_preGain),value(raw_prePhase)};}
 static double preTarget(const std::array<float,3>& k){return k[0]>.5f?ddstrip::lin(k[1])*(k[2]>.5f?-1.:1.):1.;}
 RangedAudioParameter* param(int i,const char* s){return params.getParameter(id(i,s));}
 void set(int i,const char* s,float v){auto* p=param(i,s);if(p)p->setValueNotifyingHost(p->convertTo0to1(v));}
 void gesture(int i,bool start){if(i<0)return;for(auto s:{"hz","db"}){auto* p=param(i,s);if(start)p->beginChangeGesture();else p->endChangeGesture();}}
 void toggle(int i){auto* p=param(i,"on");p->beginChangeGesture();p->setValueNotifyingHost(p->getValue()>.5f?0.f:1.f);p->endChangeGesture();}
 void move(int i,float x,float y){set(i,"hz",float(ceq::xToHz(x)));auto t=band(i).type;if(t!=ceq::Type::HighPass&&t!=ceq::Type::LowPass)set(i,"db",jlimit(-24.f,24.f,(.5f-y)*48.f));}
 void prepareToPlay(double s,int blockSize)override{workSize=std::max(1,blockSize);work.assign(workSize,0.);floatGains.assign(workSize,0.f);negotiatedMain.store(getMainBusNumInputChannels());negotiatedKey.store(getChannelCountOfBus(true,1));sr.store(s);cachedFilterKey=filterKey();cachedTarget=designFilters(cachedFilterKey);current=cachedTarget;planValid=false;state={};lastWidth=-1;cachedGainKey=preGainKey();cachedGain=preLevel=preTarget(cachedGainKey);smoothing=1.-std::exp(-1./(.005*sampleRate()));keyRunning=false;zeroActive.store(zeroMode());zeroPublished.store(zeroActive.load());const int latency=strip.prepare(s,zeroActive.load());keyDelay.prepare(std::max(ddstrip::TruePeakModel::taps,int(std::ceil(s*.005))));setLatencySamples(latency);for(auto& m:meters)m.store(0); }
 void releaseResources()override{}
 bool isBusesLayoutSupported(const BusesLayout& l)const override{
  if(l.inputBuses.size()!=2||l.outputBuses.size()!=1)return false;
  const auto main=l.getMainInputChannelSet();const auto key=l.getChannelSet(true,1);
  const auto out=l.getMainOutputChannelSet();
#ifdef DDSTRIP_STEREO_ONLY
  return main.size()==2&&ddstrip::supportsBusWidths(main.size(),out.size(),key.size());
#else
  // Channel Strip is a numbered-pin insert, not a spatial decoder.
  // REAPER can propose discrete/speaker sets of the same width, and can
  // expand the aux bus along with the main bus. Rejecting either used to
  // reject the whole arrangement even though the DSP can handle it.
  return ddstrip::supportsBusWidths(main.size(),out.size(),key.size());
#endif
 }
 bool supportsDoublePrecisionProcessing()const override{return true;}
 template<class T> void run(AudioBuffer<T>& b){
  ScopedNoDenormals no;applyLatencyMode();const auto fk=filterKey();const bool filterChanged=fk!=cachedFilterKey;if(filterChanged){cachedFilterKey=fk;cachedTarget=designFilters(fk);}const auto& target=cachedTarget;const auto gk=preGainKey();if(gk!=cachedGainKey){cachedGainKey=gk;cachedGain=preTarget(gk);}const double gain=cachedGain,a=smoothing;auto program=getBusBuffer(b,false,0);auto key=getBusBuffer(b,true,1);
  auto ptr=program.getArrayOfWritePointers();auto keyPtr=key.getArrayOfReadPointers();const int total=std::min(ddstrip::maxChannels,program.getNumChannels()),kn=ddstrip::detectorChannels(key.getNumChannels());
  const int n=total; // Always process the entire negotiated main bus.
  if(lastWidth!=n){const int lo=lastWidth<0?0:std::min(lastWidth,n),hi=lastWidth<0?ddstrip::maxChannels:std::max(lastWidth,n);for(auto& stage:state)for(int ch=lo;ch<hi;++ch)stage[ch]={};strip.clearChannels(lo,hi);lastWidth=n;}const auto path=order();auto settings=stripSettings(true);if(zeroActive.load())settings.limit=false;strip.begin(settings);const bool useKey=settings.comp&&settings.compExternal&&kn>0;const bool delayedKey=useKey&&!zeroActive.load()&&ddstrip::limiterBeforeComp(path);
  if(useKey&&!keyRunning)keyDelay.clear();keyRunning=useKey;
  if(!planValid||filterChanged||cachedPlan.count){cachedPlan.begin(current,target);planValid=true;}const auto& plan=cachedPlan;
  auto tick=[&](int i,int ch,double v){return plan.tick(i,state[i][ch],v,current[i]);};
  const bool preFlat=plan.unity[0]&&plan.unity[1]&&plan.unity[6]&&plan.unity[7]&&plan.unity[8]&&plan.unity[9]&&plan.unity[10]&&plan.unity[11];
  const bool eqFlat=plan.unity[2]&&plan.unity[3]&&plan.unity[4]&&plan.unity[5];
  const auto active=ddstrip::ActivePath::make(path,settings,!eqFlat);
  if(std::abs(preLevel-gain)<1e-13)preLevel=gain;const bool smoothGain=preLevel!=gain,applyGain=smoothGain||gain!=1.;
  const int samples=b.getNumSamples();
  // Stable PRE/EQ and internal compression are the common mixing case.
  // External key processing and moving coefficients retain the sample path.
  if(samples>0&&n>0&&plan.count==0&&!smoothGain&&!useKey&&workSize>0){
   // No audio scratch needed for a completely flat strip. Preserve PRE and
   // EQ history at the correct location relative to the fixed delay.
   if(preFlat&&eqFlat&&!applyGain&&!settings.comp&&!settings.gate&&!settings.tools&&!settings.sat&&!settings.limit){
    auto history=[&](int first,int last){for(int ch=0;ch<n;++ch)for(int i=first;i<last;++i){auto& st=state[i][ch];if(samples>1)st.x2=st.y2=ptr[ch][samples-2];else{st.x2=st.x1;st.y2=st.y1;}st.x1=st.y1=ptr[ch][samples-1];}};
    history(0,2);history(6,12);bool before=true;for(int m:path){if(m==ddstrip::Limit)before=false;if(m==ddstrip::Eq)break;}
    if(before)history(2,6);strip.delayBlock(ptr,n,samples);if(!before)history(2,6);
   }else{
    // Float host buffers are processed in-place, retaining double filter
    // state and detector precision. Double buffers use the same path.
    std::array<T*,ddstrip::maxChannels> w{};
    T* gains=nullptr;
    if constexpr(std::is_same_v<T,float>)gains=floatGains.data();else gains=work.data();
    // Chunk unexpectedly large host blocks without allocating or truncating.
    for(int offset=0;offset<samples;){const int count=std::min(workSize,samples-offset);
     for(int ch=0;ch<n;++ch){w[ch]=ptr[ch]+offset;if(applyGain)for(int j=0;j<count;++j)w[ch][j]=T(double(w[ch][j])*gain);}
     auto stage=[&](int i){int ch=0;for(;ch+1<n;ch+=2)ddstrip::filterStereoBlock(w[ch],w[ch+1],count,state[i][ch],state[i][ch+1],current[i],plan.unity[i]);for(;ch<n;++ch)ddstrip::filterBlock(w[ch],count,state[i][ch],current[i],plan.unity[i]);};
     for(int i=0;i<2;++i)stage(i);for(int i=6;i<12;++i)stage(i);
     for(int m:path){
      if(m==ddstrip::Comp&&settings.comp)strip.compressBlock(w.data(),n,count,nullptr,gains,true);
      else if(m==ddstrip::Eq)for(int i=2;i<6;++i)stage(i);
      else if(m==ddstrip::Limit){if(settings.limit)strip.moduleBlock(m,w.data(),n,count);else strip.delayBlock(w.data(),n,count);}
      else if((m==ddstrip::Gate&&settings.gate)||(m==ddstrip::Tools&&settings.tools)||(m==ddstrip::Sat&&settings.sat))strip.moduleBlock(m,w.data(),n,count);
     }offset+=count;
    }
   }
   for(int m=0;m<ddstrip::Count;++m)meters[m].store(float(strip.reduction(m)));return;
  }
  for(int j=0;j<samples;++j){
   double detector=0.;
   if(useKey){double keyPeak=0.;for(int k=0;k<kn;++k)keyPeak=std::max(keyPeak,std::abs(double(keyPtr[k][j])));const double aligned=keyDelay.tick(keyPeak);detector=delayedKey?aligned:keyPeak;}
   if(smoothGain)preLevel+=(gain-preLevel)*a;
   if(plan.count)plan.advance(current,target,a);
   const bool history=j>=samples-2;
   ddstrip::Frame x{};for(int ch=0;ch<n;++ch){double v=ptr[ch][j];if(applyGain)v*=preLevel;
    if(!preFlat||history){for(int i=0;i<2;++i)v=tick(i,ch,v);for(int i=6;i<12;++i)v=tick(i,ch,v);}x[ch]=v;}
   for(int ch=n;ch<total;++ch)x[ch]=ptr[ch][j];
   for(int step=0;step<active.count;++step){const int m=active.steps[step];
    if(m==ddstrip::Eq||(m==ddstrip::EqHistory&&history)){for(int ch=0;ch<n;++ch)for(int i=2;i<6;++i)x[ch]=tick(i,ch,x[ch]);}
    else if(m==ddstrip::DelayOnly)strip.delayOnly(x,total);
    else if(m!=ddstrip::EqHistory)strip.process(m,x,n,detector,total);
   }
   for(int ch=0;ch<total;++ch)ptr[ch][j]=T(x[ch]);
  }
  for(int m=0;m<ddstrip::Count;++m)meters[m].store(float(strip.reduction(m)));
 }
 void processBlock(AudioBuffer<float>& b,MidiBuffer&)override{run(b);}void processBlock(AudioBuffer<double>& b,MidiBuffer&)override{run(b);}
 template<class T> void bypass(AudioBuffer<T>& b){ScopedNoDenormals no;applyLatencyMode();strip.begin(ddstrip::Settings{});keyRunning=false;auto program=getBusBuffer(b,false,0);auto ptr=program.getArrayOfWritePointers();int n=std::min(ddstrip::maxChannels,program.getNumChannels());strip.delayBlock(ptr,n,b.getNumSamples());for(auto& m:meters)m.store(0);}
 void processBlockBypassed(AudioBuffer<float>& b,MidiBuffer&)override{bypass(b);}void processBlockBypassed(AudioBuffer<double>& b,MidiBuffer&)override{bypass(b);}
 const String getName()const override{return JucePlugin_Name;}bool acceptsMidi()const override{return false;}bool producesMidi()const override{return false;}bool isMidiEffect()const override{return false;}double getTailLengthSeconds()const override{return 2.0;}
 int getNumPrograms()override{return 1;}int getCurrentProgram()override{return 0;}void setCurrentProgram(int)override{}const String getProgramName(int)override{return "Default";}void changeProgramName(int,const String&)override{}
 bool hasEditor()const override{return true;}AudioProcessorEditor* createEditor()override;
 VST3ClientExtensions* getVST3ClientExtensions()override{return &embed;}
 void getStateInformation(MemoryBlock& b)override{auto stateCopy=params.copyState();stateCopy.removeProperty("zeroLatency",nullptr);stateCopy.setProperty("stripOrder",orderCode.load(),nullptr);stateCopy.setProperty("embeddedPage",rackPage(),nullptr);if(auto x=stateCopy.createXml())copyXmlToBinary(*x,b);}
 void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n);x&&x->hasTagName(params.state.getType())){auto v=ValueTree::fromXml(*x);v.removeProperty("zeroLatency",nullptr);orderCode.store(ddstrip::pack(ddstrip::unpack(int(v.getProperty("stripOrder",ddstrip::pack(ddstrip::defaultOrder))))));embeddedPage.store(strip_embed::validPage(int(v.getProperty("embeddedPage",ddstrip::Comp))));// Keep the obsolete width parameter ID for compatibility; it no longer controls DSP.
 auto width=v.getChildWithProperty("id","processingChannels");if(!width.isValid()){width=ValueTree("PARAM");width.setProperty("id","processingChannels",nullptr);v.appendChild(width,nullptr);}width.setProperty("value",ddstrip::allChannelsChoice,nullptr);
 params.replaceState(v);}}
private:
 std::array<RangedAudioParameter*,4> meterParams{};std::atomic<float>* global=nullptr;std::array<std::atomic<float>*,4>on{},hz{},db{},q{},type{};std::atomic<double> sr{48000};std::atomic<int> negotiatedMain{2},negotiatedKey{2};std::array<float,3> cachedGainKey{};double cachedGain=1.,smoothing=0.,preLevel=1.;int lastWidth=-1,workSize=0;std::vector<double> work;std::vector<float> floatGains;std::atomic<bool> zeroPublished{true},zeroActive{true};bool keyRunning=false;bool planValid=false;ddstrip::StereoFilterPlan cachedPlan;FilterKey cachedFilterKey{};std::array<ceq::Coeff,12> cachedTarget{},current{};std::array<std::array<ceq::State,ddstrip::maxChannels>,12> state{};ddstrip::Engine strip;ddstrip::KeyDelay keyDelay;std::atomic<int> embeddedPage{ddstrip::Comp};std::atomic<int> orderCode{ddstrip::pack(ddstrip::defaultOrder)};std::array<std::atomic<float>,ddstrip::Count> meters{};Embedded embed;
};
// Original vector artwork inspired by the N8 Channel Settings reference.
static const Colour panel(52,57,63), graphBG(17,21,24), ink(187,197,205), accent(62,126,49), muted(103,118,128), yellow(224,212,95);
static Rectangle<float> graphArea(Rectangle<float> r,bool large=false){return large?r.withTrimmedLeft(33).withTrimmedRight(8).withTrimmedTop(14).withTrimmedBottom(22):r.reduced(std::min(3.f,std::min(r.getWidth(),r.getHeight())*.10f));}
static Point<float> node(EQ& p,int i,Rectangle<float> r){auto b=p.band(i);float db=float(b.db);if(b.type==ceq::Type::HighPass||b.type==ceq::Type::LowPass)db=0;return {r.getX()+r.getWidth()*float(ceq::hzToX(b.hz)),r.getY()+r.getHeight()*(.5f-db/48.f)};}
static int nearest(EQ& p,Point<float> pos,Rectangle<float> r){int hit=-1;float d=18;for(int i=0;i<4;++i){auto dist=node(p,i,r).getDistanceFrom(pos);if(dist<d){hit=i;d=dist;}}return hit;}
static void paintGraph(Graphics& g,EQ& p,Rectangle<float> outer,bool large){
 g.setColour(Colour(24,29,32));g.fillRect(outer);auto r=graphArea(outer,large);if(r.getWidth()<1||r.getHeight()<1)return;
 g.setColour(graphBG);g.fillRect(r);
 const double stripes[]={20,100,1000,10000,20000};for(int i=0;i<4;++i){float x=r.getX()+r.getWidth()*float(ceq::hzToX(stripes[i])),x2=r.getX()+r.getWidth()*float(ceq::hzToX(stripes[i+1]));g.setColour(i%2?Colour(25,30,33):Colour(18,22,25));g.fillRect(x,r.getY(),x2-x,r.getHeight());}
 const double ticks[]={20.,50.,100.,200.,500.,1000.,2000.,5000.,10000.,20000.};const char* labels[]={"20","50","100","200","500","1k","2k","5k","10k","20k"};
 for(int i=0;i<10;++i){float x=r.getX()+r.getWidth()*float(ceq::hzToX(ticks[i]));g.setColour(Colour(43,51,56));g.drawVerticalLine(roundToInt(x),r.getY(),r.getBottom());if(large){g.setColour(muted);g.setFont(11.f);g.drawText(labels[i],Rectangle<float>(x-19,r.getBottom()+2,38,16).toNearestInt(),Justification::centred);}}
 for(int d=-24;d<=24;d+=6){float y=r.getY()+r.getHeight()*(.5f-d/48.f);g.setColour(d==0?Colour(65,78,70):Colour(43,51,56));g.drawHorizontalLine(roundToInt(y),r.getX(),r.getRight());if(large){g.setColour(muted);g.setFont(10.f);g.drawText((d>0?String("+"):String())+String(d),Rectangle<float>(outer.getX(),y-7,30,14).toNearestInt(),Justification::centredRight);}}
 auto c=p.coeffs();Path curve,fill;int w=std::max(2,int(r.getWidth()));float zero=r.getCentreY();fill.startNewSubPath(r.getX(),zero);
 for(int x=0;x<=w;++x){double f=ceq::xToHz(double(x)/w),db=0;for(auto b:c)db+=ceq::response(b,f,p.sampleRate());float xx=r.getX()+r.getWidth()*x/w,y=r.getY()+r.getHeight()*float(.5-std::clamp(db,-24.,24.)/48.);if(!x)curve.startNewSubPath(xx,y);else curve.lineTo(xx,y);fill.lineTo(xx,y);}fill.lineTo(r.getRight(),zero);fill.closeSubPath();
 g.setColour(p.enabled()?Colour(54,111,43).withAlpha(.82f):Colour(88,100,92).withAlpha(.55f));g.fillPath(fill);g.setColour(p.enabled()?accent:muted);g.strokePath(curve,PathStrokeType(large?1.3f:1.f));
 for(int i=0;i<4;++i){auto pos=node(p,i,r);bool on=p.band(i).enabled&&p.enabled();float radius=large?2.8f:2.f;g.setColour(on?Colour(155,193,137):muted.withAlpha(.65f));g.fillEllipse(pos.x-radius,pos.y-radius,2*radius,2*radius);if(large){g.setFont(11.f);g.drawText(String(i+1),Rectangle<float>(pos.x-8,pos.y-19,16,15).toNearestInt(),Justification::centred);}}
 g.setColour(Colour(69,79,86));g.drawRect(r,1.f);
}
class Graph final:public Component,private Timer{EQ& p;int selected=-1;public:explicit Graph(EQ& x):p(x){startTimerHz(25);}~Graph()override{p.gesture(selected,false);}void timerCallback()override{repaint();}void paint(Graphics& g)override{paintGraph(g,p,getLocalBounds().toFloat(),true);}void mouseDown(const MouseEvent& e)override{selected=nearest(p,e.position,graphArea(getLocalBounds().toFloat(),true));p.gesture(selected,true);}void mouseDrag(const MouseEvent& e)override{if(selected<0)return;auto r=graphArea(getLocalBounds().toFloat(),true);p.move(selected,(e.position.x-r.getX())/r.getWidth(),(e.position.y-r.getY())/r.getHeight());}void mouseUp(const MouseEvent&)override{p.gesture(selected,false);selected=-1;}void mouseDoubleClick(const MouseEvent& e)override{int i=nearest(p,e.position,graphArea(getLocalBounds().toFloat(),true));if(i>=0)p.toggle(i);}};
class ChannelLook final:public LookAndFeel_V4 {
public:
 void drawLinearSlider(Graphics& g,int x,int y,int w,int h,float pos,float,float,Slider::SliderStyle,Slider& s)override{
  auto r=Rectangle<float>(float(x),float(y),float(w),float(h)).reduced(1.f);bool active=s.isEnabled();bool grey=s.getName()=="Q";auto colour=s.isColourSpecified(Slider::trackColourId)?s.findColour(Slider::trackColourId):Colour(69,116,53);
  g.setColour(grey?Colour(92,105,114):colour.interpolatedWith(Colour(25,31,35),.68f));g.fillRoundedRectangle(r,1.5f);
  if(!grey&&active){float fraction=float(s.valueToProportionOfLength(s.getValue()));float barX=r.getX()+r.getWidth()*fraction;g.setColour(colour);g.fillRect(jlimit(r.getX()+1,r.getRight()-3,barX),r.getY()+2,3.f,r.getHeight()-4);}
  g.setColour(Colour(93,108,117));g.drawRoundedRectangle(r,1.5f,.8f);g.setColour(active?ink:muted);g.setFont(13.f);
  g.drawText(s.getTextFromValue(s.getValue()),r.reduced(5,0).toNearestInt(),Justification::centredRight);
  if(s.isMouseOverOrDragging()){g.setColour(Colour(137,154,160));g.drawRoundedRectangle(r,1.5f,1.f);}
 }
 void drawToggleButton(Graphics& g,ToggleButton& b,bool hover,bool)override{
  auto r=b.getLocalBounds().toFloat();bool on=b.getToggleState();bool lamp=b.getName()=="lamp";float d=lamp?8.f:6.f;g.setColour(on?(lamp?yellow:Colour(123,168,104)):Colour(73,86,93));g.fillEllipse(r.getX()+4,r.getCentreY()-d/2,d,d);g.setColour(on?ink:muted);g.setFont(12.f);g.drawText(b.getButtonText(),r.withTrimmedLeft(16).toNearestInt(),Justification::centredLeft);if(hover){g.setColour(ink.withAlpha(.15f));g.fillRect(r);}
 }
 void drawComboBox(Graphics& g,int w,int h,bool,int,int,int,int,ComboBox&)override{g.setColour(Colour(49,59,65));g.fillRoundedRectangle(0,0,float(w),float(h),2);g.setColour(muted);g.drawRoundedRectangle(.5f,.5f,w-1.f,h-1.f,2,.6f);Path p;p.startNewSubPath(float(w-10),float(h/2-2));p.lineTo(float(w-6),float(h/2+2));p.lineTo(float(w-2),float(h/2-2));g.strokePath(p,PathStrokeType(1.f));}
};
// Strip view: each card owns its controls; order changes only reposition cards
// and change the atomically packed processing order, not parameter identity.
class StripPanel final:public Component,private Timer{
 using SA=AudioProcessorValueTreeState::SliderAttachment;using BA=AudioProcessorValueTreeState::ButtonAttachment;
 struct Header:Component{
  int module;std::function<void(Point<int>)> drop;
  Header(int m,std::function<void(Point<int>)> f):module(m),drop(std::move(f)){setMouseCursor(MouseCursor::DraggingHandCursor);}
  void paint(Graphics& g)override{auto c=Colour(stripui::info[module].colour);g.fillAll(c.withAlpha(.23f));g.setColour(c);g.fillRect(0,0,getWidth(),2);g.setColour(ink);g.setFont(13.f);g.drawText(stripui::info[module].name,getLocalBounds().reduced(2),Justification::centred);}
  void mouseUp(const MouseEvent& e)override{if(std::abs(e.getDistanceFromDragStartX())>5)drop(e.getScreenPosition());}
 };
 struct Preview:Component{EQ& p;explicit Preview(EQ& x):p(x){}void paint(Graphics& g)override{paintGraph(g,p,getLocalBounds().toFloat(),false);}};
 struct Card:Component{
  EQ& p;int module;Header header;ToggleButton enable{"In"},sidechain{"SC"},autoRel{"A"},autoMake{"A"},softKnee{"S"},highRatio{"HI"};TextButton left{"<"},right{">"},openEQ{"EQ controls"};Preview preview;
  std::unique_ptr<BA> enabled,sidechainA,autoRelA,autoMakeA,softKneeA,highRatioA;
  std::vector<std::unique_ptr<Slider>> controls;std::vector<std::unique_ptr<SA>> attachments;
  Card(EQ& x,int m,std::function<void(int)> shift,std::function<void(Point<int>)> drop,std::function<void()> eq):p(x),module(m),header(m,std::move(drop)),preview(x){
   const auto& mi=stripui::info[m];addAndMakeVisible(header);addAndMakeVisible(enable);addAndMakeVisible(left);addAndMakeVisible(right);
   enabled=std::make_unique<BA>(p.params,mi.enabled,enable);
   if(m==ddstrip::Comp){addAndMakeVisible(sidechain);sidechain.setTooltip("External sidechain: use the dedicated Sidechain input as detector");sidechainA=std::make_unique<BA>(p.params,"compExternal",sidechain);addAndMakeVisible(autoRel);addAndMakeVisible(autoMake);autoRel.setTooltip("Program-dependent auto release");autoMake.setTooltip("Automatic makeup plus manual offset");autoRelA=std::make_unique<BA>(p.params,"compAutoRelease",autoRel);autoMakeA=std::make_unique<BA>(p.params,"compAutoMakeup",autoMake);addAndMakeVisible(softKnee);addAndMakeVisible(highRatio);softKnee.setTooltip("Soft Knee enable");highRatio.setTooltip("High Ratio: 20:1 override");softKneeA=std::make_unique<BA>(p.params,"compSoftKnee",softKnee);highRatioA=std::make_unique<BA>(p.params,"compHighRatio",highRatio);}
   left.onClick=[shift]{shift(-1);};right.onClick=[shift]{shift(1);};left.setTooltip("Move module left");right.setTooltip("Move module right");
   if(m==ddstrip::Eq){addAndMakeVisible(preview);addAndMakeVisible(openEQ);openEQ.onClick=std::move(eq);}
   for(int i=0;i<mi.count;++i){const auto& v=mi.specs[i];auto sl=std::make_unique<Slider>();sl->setName(v.label);sl->setSliderStyle(Slider::LinearHorizontal);sl->setTextBoxStyle(Slider::NoTextBox,false,0,0);sl->setSliderSnapsToMousePosition(false);sl->setMouseDragSensitivity(200);sl->setTextValueSuffix(v.unit);sl->setNumDecimalPlacesToDisplay(v.step>=1?0:1);sl->setDoubleClickReturnValue(true,v.def);sl->setColour(Slider::trackColourId,Colour(mi.colour));sl->setTooltip(String(v.label)+" — drag or scroll; double-click to reset");addAndMakeVisible(*sl);attachments.push_back(std::make_unique<SA>(p.params,v.id,*sl));controls.push_back(std::move(sl));}
  }
  void resized()override{int w=getWidth();header.setBounds(2,2,w-4,25);enable.setBounds(4,29,w-50,21);if(module==ddstrip::Comp)sidechain.setBounds(w-42,50,39,18);left.setBounds(w-44,29,19,20);right.setBounds(w-23,29,19,20);preview.setBounds(7,70,w-14,66);openEQ.setBounds(7,148,w-14,25);for(int i=0;i<int(controls.size());++i)controls[i]->setBounds(6,176+i*32,w-12-((module==ddstrip::Comp&&(i==1||i==3||i==4||i==5))?25:0),18);if(module==ddstrip::Comp){autoRel.setBounds(w-30,176+3*32,27,18);autoMake.setBounds(w-30,176+5*32,27,18);softKnee.setBounds(w-30,176+4*32,27,18);highRatio.setBounds(w-30,176+1*32,27,18);}}
  void paint(Graphics& g)override{
   auto bounds=getLocalBounds().toFloat();const auto c=Colour(stripui::info[module].colour);
   g.setColour(Colour(45,54,60));g.fillRoundedRectangle(bounds.reduced(1),2);
   g.setColour(Colour(75,87,94));g.drawRoundedRectangle(bounds.reduced(1),2,.8f);
   g.setColour(ink);g.setFont(10.5f);g.drawFittedText(stripui::info[module].title,5,51,getWidth()-(module==ddstrip::Comp?48:10),16,Justification::centred,1);
   auto r=Rectangle<float>(7,70,float(getWidth()-14),66);if(module!=ddstrip::Eq){g.setColour(graphBG);g.fillRect(r);g.setColour(Colour(64,74,80));g.drawRect(r);g.drawHorizontalLine(roundToInt(r.getCentreY()),r.getX(),r.getRight());g.drawVerticalLine(roundToInt(r.getCentreX()),r.getY(),r.getBottom());
    auto st=p.stripSettings();Path path;for(int i=0;i<=64;++i){double t=i/64.,input=-60.+60.*t,out=input;double yy=0;
     switch(module){
      case ddstrip::Gate:out=input-(input<st.gateThreshold?st.gateRange:0.);break;
      case ddstrip::Comp:{const double ratio=st.compHighRatio?20.:st.compRatio,knee=st.compSoftKnee?st.compKnee:0.;const double wet=ddstrip::lin(-ddstrip::compReduction(input,st.compThreshold,ratio,knee)+st.compMakeup+(st.compAutoMakeup?.5*ddstrip::compReduction(0.,st.compThreshold,ratio,knee):0.));const double dry=st.compDryMix*.01;out=input+ddstrip::db(dry+(1.-dry)*wet);break;}
      case ddstrip::Tools:out=input-std::min(st.deRange,std::max(0.,input-st.deThreshold));break;
      case ddstrip::Sat:{double in=t*2.-1.;double origin=std::tanh(.18);double wet=(std::tanh(in*ddstrip::lin(st.satDrive)+.18)-origin)/(1-origin*origin);yy=.5-.5*std::clamp((in*(1-st.satMix*.01)+wet*st.satMix*.01)*ddstrip::lin(st.satOutput),-1.,1.);break;}
      case ddstrip::Limit:out=std::min(st.limitCeiling,input+st.limitInput);break;
      default:break;
     }
     if(module!=ddstrip::Sat)yy=1.-std::clamp((out+60.)/60.,0.,1.);float px=r.getX()+r.getWidth()*float(t),py=r.getY()+r.getHeight()*float(yy);if(i==0)path.startNewSubPath(px,py);else path.lineTo(px,py);}
    g.setColour(enable.getToggleState()?c:muted);g.strokePath(path,PathStrokeType(1.3f));
    if(module!=ddstrip::Sat){float gr=p.gr(module);auto bar=Rectangle<float>(7,140,float(getWidth()-14),5);g.setColour(graphBG);g.fillRect(bar);g.setColour(c);g.fillRect(bar.withWidth(bar.getWidth()*jlimit(0.f,1.f,gr/30.f)));g.setFont(10.f);g.setColour(ink);g.drawText("GR "+String(gr,1)+" dB",7,146,getWidth()-14,14,Justification::centred);}
   }
   const auto& mi=stripui::info[module];for(int i=0;i<mi.count;++i){g.setColour(ink);g.setFont(10.5f);g.drawText(mi.specs[i].label,7,163+i*32,getWidth()-14,13,Justification::centredLeft);}
  }
 };
 EQ& p;std::array<std::unique_ptr<Card>,ddstrip::Count> cards;ddstrip::Order last=ddstrip::defaultOrder;
 int slotOf(int m)const{auto o=p.order();for(int i=0;i<ddstrip::Count;++i)if(o[i]==m)return i;return 0;}
 void shift(int m,int delta){int from=slotOf(m);p.moveModule(from,jlimit(0,int(ddstrip::Count)-1,from+delta));resized();}
 void drop(int m,Point<int> screen){auto pt=getLocalPoint(nullptr,screen);int to=jlimit(0,int(ddstrip::Count)-1,pt.x*int(ddstrip::Count)/std::max(1,getWidth()));p.moveModule(slotOf(m),to);resized();}
public:
 StripPanel(EQ& x,std::function<void()> showEQ):p(x){for(int m=0;m<ddstrip::Count;++m){cards[m]=std::make_unique<Card>(p,m,[this,m](int d){shift(m,d);},[this,m](Point<int> pt){drop(m,pt);},showEQ);addAndMakeVisible(*cards[m]);}startTimerHz(15);}
 ~StripPanel()override{stopTimer();}
 void resized()override{last=p.order();for(int i=0;i<ddstrip::Count;++i){auto& c=*cards[last[i]];int x=i*getWidth()/ddstrip::Count,x2=(i+1)*getWidth()/ddstrip::Count;c.setBounds(x+1,1,x2-x-2,getHeight()-2);c.left.setEnabled(i>0);c.right.setEnabled(i<ddstrip::Count-1);}}
 void timerCallback()override{if(!isShowing())return;if(last!=p.order())resized();for(auto& c:cards){c->repaint();if(c->module==ddstrip::Eq)c->preview.repaint();}}
};

class Editor final:public AudioProcessorEditor,private Timer {
 using SA=AudioProcessorValueTreeState::SliderAttachment;using BA=AudioProcessorValueTreeState::ButtonAttachment;using CA=AudioProcessorValueTreeState::ComboBoxAttachment;
 EQ& p;ChannelLook lf;Graph graph;ToggleButton master{""},preOn{"PRE"},hcOn{"HC"},lcOn{"LC"},phase{"Phase 0°"};std::array<Slider,3> preSlider;std::array<std::unique_ptr<SA>,3> preA;std::array<ComboBox,2> slopeBox;std::array<std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment>,2> slopeA;std::array<std::unique_ptr<BA>,5> buttons;
 struct Controls{ToggleButton on;ComboBox type;std::array<Slider,3> slider;std::array<std::unique_ptr<SA>,3> a;std::unique_ptr<BA> b;std::unique_ptr<CA> c;};std::array<Controls,4> controls;TextButton eqTab{"Equalizer"},stripTab{"Channel Strip"};StripPanel stripPanel;bool stripShown=false;
 void slider(Slider& s,const String& name,const String& suffix,double reset){s.setName(name);s.setSliderStyle(Slider::LinearHorizontal);s.setTextBoxStyle(Slider::NoTextBox,false,0,0);s.setSliderSnapsToMousePosition(false);s.setVelocityBasedMode(false);s.setMouseDragSensitivity(220);s.setTextValueSuffix(suffix);s.setNumDecimalPlacesToDisplay(name=="Frequency"?0:name=="Q"?2:1);s.setDoubleClickReturnValue(true,reset);s.setTooltip(name+" — drag or scroll; double-click to reset");addAndMakeVisible(s);}
public:explicit Editor(EQ& x):AudioProcessorEditor(x),p(x),graph(x),stripPanel(x,[this]{showStrip(false);}){
 lf.setColour(ComboBox::textColourId,ink);lf.setColour(PopupMenu::backgroundColourId,panel);lf.setColour(PopupMenu::textColourId,ink);lf.setColour(PopupMenu::highlightedBackgroundColourId,Colour(59,83,56));setLookAndFeel(&lf);addAndMakeVisible(graph);
 std::array<ToggleButton*,5> b{{&master,&preOn,&hcOn,&lcOn,&phase}};const char* bid[]={"eqOn","preOn","preHCOn","preLCOn","prePhase"};for(int i=0;i<5;++i){addAndMakeVisible(*b[i]);buttons[i]=std::make_unique<BA>(p.params,bid[i],*b[i]);}preOn.setName("lamp");master.setTooltip("Global EQ bypass");master.setName("lamp");phase.setTooltip("Invert input polarity");
 const char* pid[]={"preHC","preLC","preGain"};for(int i=0;i<3;++i){slider(preSlider[i],i<2?"Frequency":"Gain",i<2?" Hz":" dB",i==0?20000:i==1?20:0);preA[i]=std::make_unique<SA>(p.params,pid[i],preSlider[i]);}
 for(int i=0;i<2;++i){auto& cb=slopeBox[i];cb.addItemList(StringArray{"6","12","24","36","48"},1);cb.setTooltip("Filter slope (dB/octave)");addAndMakeVisible(cb);slopeA[i]=std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(p.params,i==0?"preHCSlope":"preLCSlope",cb);}
 const char* names[]={"1  LO","2  LMF","3  HMF","4  HI"};const char* ids[]={"db","hz","q"};for(int i=0;i<4;++i){auto& c=controls[i];c.on.setButtonText(names[i]);addAndMakeVisible(c.on);c.b=std::make_unique<BA>(p.params,EQ::id(i,"on"),c.on);
 if(i==0||i==3){c.type.addItemList(i==0?StringArray{"Bell","Shelf","Cut"}:StringArray{"Bell","Shelf","Cut"},1);c.c=std::make_unique<CA>(p.params,EQ::id(i,"type"),c.type);}else{c.type.addItem("Bell",1);c.type.setSelectedId(1);c.type.setEnabled(false);}addAndMakeVisible(c.type);for(int j=0;j<3;++j){auto& s=c.slider[j];slider(s,j==0?"Gain":j==1?"Frequency":"Q",j==0?" dB":j==1?" Hz":"",j==0?0:j==1?std::array<double,4>{100,500,2000,10000}[i]:.707);c.a[j]=std::make_unique<SA>(p.params,EQ::id(i,ids[j]),s);}}
 addAndMakeVisible(eqTab);addAndMakeVisible(stripTab);addChildComponent(stripPanel);
 eqTab.onClick=[this]{showStrip(false);};stripTab.onClick=[this]{showStrip(true);};
 setSize(690,415);showStrip(false);startTimerHz(15);}
 void showStrip(bool show){stripShown=show;setSize(690,show?505:415);eqTab.setToggleState(!show,dontSendNotification);stripTab.setToggleState(show,dontSendNotification);stripPanel.setVisible(show);graph.setVisible(!show);
 for(auto* b:std::array<ToggleButton*,5>{{&master,&preOn,&hcOn,&lcOn,&phase}})b->setVisible(!show);
 for(auto& sl:preSlider)sl.setVisible(!show);for(auto& cb:slopeBox)cb.setVisible(!show);for(auto& c:controls){c.on.setVisible(!show);c.type.setVisible(!show);for(auto& sl:c.slider)sl.setVisible(!show);}repaint();}
 ~Editor()override{stopTimer();setLookAndFeel(nullptr);}
 void timerCallback()override{phase.setButtonText(phase.getToggleState()?"Phase 180°":"Phase 0°");bool pre=preOn.getToggleState();hcOn.setEnabled(pre);lcOn.setEnabled(pre);phase.setEnabled(pre);for(int j=0;j<3;++j)preSlider[j].setEnabled(pre);for(auto& cb:slopeBox)cb.setEnabled(pre);for(int i=0;i<4;++i){auto type=p.band(i).type;controls[i].slider[0].setEnabled(type!=ceq::Type::HighPass&&type!=ceq::Type::LowPass);}}
 void resized()override{
 eqTab.setBounds(7,4,100,24);stripTab.setBounds(110,4,116,24);stripPanel.setBounds(5,32,getWidth()-10,getHeight()-37);
 graph.setBounds(7,36,getWidth()-14,258);master.setBounds(getWidth()-26,35,21,19);int x=10;preOn.setBounds(x,300,116,22);hcOn.setBounds(x+3,324,35,22);lcOn.setBounds(x+3,348,35,22);preSlider[0].setBounds(x+39,324,45,22);preSlider[1].setBounds(x+39,348,45,22);slopeBox[0].setBounds(x+85,324,40,22);slopeBox[1].setBounds(x+85,348,40,22);preSlider[2].setBounds(x+39,372,84,20);phase.setBounds(x+3,393,120,17);
 for(int i=0;i<4;++i){x=145+i*134;auto& c=controls[i];c.on.setBounds(x,300,73,22);c.type.setBounds(x+74,302,53,18);for(int j=0;j<3;++j)c.slider[j].setBounds(x+4,324+j*26,120,24);}}
 void paint(Graphics& g)override{g.fillAll(panel);g.setColour(Colour(83,93,100));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.f),4,1.2f);g.setColour(muted);g.setFont(11.f);g.drawText(String(p.mainPinCount())+" CH  /  SC "+String(p.keyPinCount()),getWidth()-160,5,150,22,Justification::centredRight);if(stripShown){g.setFont(10.5f);g.drawText("Drag headers to reorder",232,4,220,24,Justification::centredLeft);return;}for(int i=0;i<5;++i){int x=i==0?7:142+(i-1)*134;g.setColour(Colour(45,54,60));g.fillRoundedRectangle(float(x),297,131,114,2);g.setColour(Colour(75,87,94));g.drawRoundedRectangle(float(x),297,131,114,2,.8f);}g.setColour(ink);g.setFont(11.f);g.drawText("Gain",13,372,33,20,Justification::centredLeft);}

};
AudioProcessorEditor* EQ::createEditor(){return new Editor(*this);}
void Embedded::endInteraction(){
 if(selected>=0)owner.gesture(selected,false);
 if(adjusting)adjusting->endChangeGesture();
 selected=-1;adjusting=nullptr;dragModule=-1;
}
static void toggleModule(EQ& p,int module){
 if(module<0||module>=ddstrip::Count)return;
 if(auto* param=p.params.getParameter(stripui::info[module].enabled)){param->beginChangeGesture();param->setValueNotifyingHost(param->getValue()>.5f?0.f:1.f);param->endChangeGesture();}
}
static strip_embed::Snapshot embeddedSnapshot(EQ& p,int dragging){
 strip_embed::Snapshot s;s.compExternal=p.pre("compExternal")>.5f;s.compAutoRelease=p.pre("compAutoRelease")>.5f;s.compAutoMakeup=p.pre("compAutoMakeup")>.5f;s.compSoftKnee=p.pre("compSoftKnee")>.5f;s.compHighRatio=p.pre("compHighRatio")>.5f;s.page=p.rackPage();s.dragging=dragging;s.order=p.order();
 auto coeff=p.coeffs();std::copy_n(coeff.begin(),6,s.eq.coeffs.begin());std::copy_n(coeff.begin()+6,6,s.eq.extraPre.begin());s.eq.enabled=p.enabled();s.eq.sr=p.sampleRate();s.eq.preFiltersActive=p.pre("preOn")>.5f&&(p.pre("preLCOn")>.5f||p.pre("preHCOn")>.5f);
 for(int i=0;i<4;++i)s.eq.bands[i]=p.band(i);
 for(int m=0;m<ddstrip::Count;++m){auto& dest=s.modules[m];const auto& info=stripui::info[m];dest.name=info.name;dest.colour=info.colour;dest.enabled=p.pre(info.enabled)>.5f;dest.gr=p.gr(m);dest.count=info.count;
 for(int j=0;j<info.count;++j){auto& v=dest.params[j];const auto& spec=info.specs[j];v.label=spec.label;v.unit=spec.unit;v.value=p.pre(spec.id);v.integer=spec.step>=1.f;if(auto* prm=p.params.getParameter(spec.id))v.normal=prm->getValue();}}
 return s;
}
Steinberg::TPtrInt Embedded::dispatch(int m,Steinberg::TPtrInt a,Steinberg::TPtrInt b){
 switch(m){
 case REAPER_FXEMBED_WM_IS_SUPPORTED:return 1;
 case REAPER_FXEMBED_WM_GETMINMAXINFO:{
  auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_SizeHints*>(b);if(!h)return 0;
  h->preferred_aspect=(1<<16)/3;h->minimum_aspect=1<<14;h->min_width=24;h->min_height=18;h->max_width=2048;h->max_height=900;return 1;}
 case REAPER_FXEMBED_WM_CREATE:return 1;
 case REAPER_FXEMBED_WM_DESTROY:endInteraction();return 0;
 case REAPER_FXEMBED_WM_PAINT:{
  auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_IBitmap*>(a);if(!h)return 0;
  const ceq_embed::Bitmap bmp{h->getBits(),h->getWidth(),h->getHeight(),h->getRowSpan(),h->isFlipped()};
  return strip_embed::paint(bmp,embeddedSnapshot(owner,dragModule))?1:0;}
 case REAPER_FXEMBED_WM_LBUTTONDOWN:case REAPER_FXEMBED_WM_LBUTTONUP:case REAPER_FXEMBED_WM_LBUTTONDBLCLK:case REAPER_FXEMBED_WM_MOUSEMOVE:{
  auto* d=reinterpret_cast<reaper::REAPER_FXEMBED_DrawInfo*>(b);if(!d)return 0;
  const int x=d->mouse_x,y=d->mouse_y,page=owner.rackPage();const bool order=page==strip_embed::orderPage;
  strip_embed::Layout l(d->width,d->height,page,order?ddstrip::Count:stripui::info[page].count);
  const auto g=l.graph();const auto plot=ceq_embed::plot(g.w,g.h);
  const auto r=Rectangle<float>(float(g.x+plot.left),float(g.y+plot.top),float(plot.right-plot.left),float(plot.bottom-plot.top));
  if(m==REAPER_FXEMBED_WM_LBUTTONUP){
   if(order&&dragModule>=0&&std::abs(y-pressY)>3&&l.h>l.top){int from=-1;auto path=owner.order();for(int i=0;i<ddstrip::Count;++i)if(path[i]==dragModule)from=i;
    int to=l.slot(jlimit(0,std::max(0,l.w-1),x),jlimit(l.top,l.h-1,y));if(from>=0&&to>=0)owner.moveModule(from,to);}
   endInteraction();return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;
  }
  if(m==REAPER_FXEMBED_WM_MOUSEMOVE){
   if(adjusting){adjusting->setValueNotifyingHost(jlimit(0.f,1.f,startValue+float((x-pressX)-(y-pressY))/150.f));return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
   if(selected>=0&&!r.isEmpty()){owner.move(selected,(x-r.getX())/r.getWidth(),(y-r.getY())/r.getHeight());return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
   return dragModule>=0?REAPER_FXEMBED_RETNOTIFY_INVALIDATE:0;
  }
  const bool dbl=m==REAPER_FXEMBED_WM_LBUTTONDBLCLK;
  if(!dbl){endInteraction();pressX=x;pressY=y;}
  // Graph hit testing is independent of which lower page is selected.
  if(g.contains(x,y)){if(r.isEmpty())return 0;int i=nearest(owner,Point<float>(float(x),float(y)),r);if(dbl){endInteraction();if(i>=0)owner.toggle(i);}else{selected=i;owner.gesture(selected,true);}return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
  int tab=l.pageAt(x,y);if(tab!=-2){if(!dbl)owner.setRackPage(tab);return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
  if(l.detailTitle().contains(x,y)){
   if(!order&&!dbl){if(x<strip_embed::Layout::lampWidth(l.w))toggleModule(owner,page);
    else if(page==ddstrip::Comp&&l.sidechainButton().contains(x,y)){if(auto* p=owner.params.getParameter("compExternal")){p->beginChangeGesture();p->setValueNotifyingHost(p->getValue()>.5f?0.f:1.f);p->endChangeGesture();}}}
   return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
  const int slot=l.slot(x,y);if(slot<0)return 0;
  if(order){const int module=owner.order()[slot];
   if(x<strip_embed::Layout::lampWidth(l.w)){if(!dbl)toggleModule(owner,module);}
   else if(!dbl){dragModule=module;}
   return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;
  }
  const auto& info=stripui::info[page];
  if(page==ddstrip::Comp&&(slot==1||slot==3||slot==4||slot==5)&&l.autoButton(slot).contains(x,y)){if(!dbl){auto* p=owner.params.getParameter(slot==1?"compHighRatio":slot==3?"compAutoRelease":slot==4?"compSoftKnee":"compAutoMakeup");p->beginChangeGesture();p->setValueNotifyingHost(p->getValue()>.5f?0.f:1.f);p->endChangeGesture();}return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
  if(slot<info.count){auto* p=owner.params.getParameter(info.specs[slot].id);if(p){if(dbl){endInteraction();p->beginChangeGesture();p->setValueNotifyingHost(p->getDefaultValue());p->endChangeGesture();}else{adjusting=p;startValue=p->getValue();p->beginChangeGesture();}}return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
  return 0;
 }
 default:return 0;
 }
}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new EQ();}

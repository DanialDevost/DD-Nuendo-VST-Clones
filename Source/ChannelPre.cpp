#include <JuceHeader.h>
#include "StandaloneDSP.h"
#include "EmbeddedPainter.h"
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
 int selected=-1;
};
class EQ final:public AudioProcessor{
public:
 static constexpr const char* ids[]={"preOn","preLCOn","preHCOn","preLC","preHC","preLCSlope","preHCSlope","preGain","prePhase"};
 static AudioProcessorValueTreeState::ParameterLayout layout(){AudioProcessorValueTreeState::ParameterLayout l;
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"preOn",1},"Pre Enabled",true));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"preHCOn",1},"Pre High Cut Enabled",false));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"preLCOn",1},"Pre Low Cut Enabled",false));
 NormalisableRange<float> f(20.f,20000.f,.1f);f.setSkewForCentre(632.4555f);
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{"preHC",1},"Pre High Cut",f,20000.f));
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{"preLC",1},"Pre Low Cut",f,20.f));
 for(int i=0;i<2;++i)l.add(std::make_unique<AudioParameterChoice>(ParameterID{ids[5+i],1},i==0?"Pre Low Cut Slope":"Pre High Cut Slope",StringArray{"6 dB/Oct","12 dB/Oct","24 dB/Oct","36 dB/Oct","48 dB/Oct"},1));
 l.add(std::make_unique<AudioParameterFloat>(ParameterID{"preGain",1},"Pre Gain",NormalisableRange<float>(-24,24,.1f),0.f));
 l.add(std::make_unique<AudioParameterBool>(ParameterID{"prePhase",1},"Pre Polarity Invert",false));return l;}
 AudioProcessorValueTreeState params{*this,nullptr,"ChannelPreState",layout()};
 EQ():AudioProcessor(BusesProperties().withInput("Input",AudioChannelSet::stereo(),true).withOutput("Output",AudioChannelSet::stereo(),true)),embed(*this){for(int i=0;i<9;++i)raw[i]=params.getRawParameterValue(ids[i]);}
 ddpre::Key key()const{ddpre::Key k{};for(int i=0;i<9;++i)k[i]=raw[i]->load();return k;}
 ceq_embed::Snapshot snapshot()const{auto k=key();auto c=ddpre::design(k,sr.load());ceq_embed::Snapshot s;std::copy_n(c.begin(),6,s.coeffs.begin());std::copy_n(c.begin()+6,6,s.extraPre.begin());s.sr=sr.load();s.enabled=k[0]>.5f;s.preFiltersActive=s.enabled&&(k[1]>.5f||k[2]>.5f);s.showBandNodes=false;return s;}
 void prepareToPlay(double rate,int)override{sr.store(rate);cached=key();engine.prepare(rate,ddpre::design(cached,rate),ddpre::gain(cached));}
 void releaseResources()override{}bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainInputChannelSet()==l.getMainOutputChannelSet()&&l.getMainInputChannelSet().size()>=1&&l.getMainInputChannelSet().size()<=16;}
 bool supportsDoublePrecisionProcessing()const override{return true;}
 template<class T> void run(AudioBuffer<T>& b){ScopedNoDenormals no;auto k=key();if(k!=cached){cached=k;engine.set(ddpre::design(k,sr.load()),ddpre::gain(k));}engine.run(b.getArrayOfWritePointers(),std::min(16,b.getNumChannels()),b.getNumSamples());}
 void processBlock(AudioBuffer<float>& b,MidiBuffer&)override{run(b);}void processBlock(AudioBuffer<double>& b,MidiBuffer&)override{run(b);}
 const String getName()const override{return "Channel Pre";}bool acceptsMidi()const override{return false;}bool producesMidi()const override{return false;}bool isMidiEffect()const override{return false;}double getTailLengthSeconds()const override{return .5;}
 int getNumPrograms()override{return 1;}int getCurrentProgram()override{return 0;}void setCurrentProgram(int)override{}const String getProgramName(int)override{return "Default";}void changeProgramName(int,const String&)override{}
 bool hasEditor()const override{return true;}AudioProcessorEditor* createEditor()override;VST3ClientExtensions* getVST3ClientExtensions()override{return &embed;}
 void getStateInformation(MemoryBlock& b)override{if(auto x=params.copyState().createXml())copyXmlToBinary(*x,b);}void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n);x&&x->hasTagName(params.state.getType()))params.replaceState(ValueTree::fromXml(*x));}
 void gesture(int i,bool start){if(i<0)return;auto* p=params.getParameter(ids[3+i]);if(start)p->beginChangeGesture();else p->endChangeGesture();}
 void move(int i,double x){if(i<0)return;auto* p=params.getParameter(ids[3+i]);p->setValueNotifyingHost(p->convertTo0to1(float(ceq::xToHz(x))));}
 void toggle(int i){if(i<0)return;auto* p=params.getParameter(ids[1+i]);p->beginChangeGesture();p->setValueNotifyingHost(p->getValue()>.5f?0.f:1.f);p->endChangeGesture();}
 int nearest(double x)const{auto k=key();return std::abs(x-ceq::hzToX(k[3]))<=std::abs(x-ceq::hzToX(k[4]))?0:1;}
private:std::array<std::atomic<float>*,9> raw{};std::atomic<double> sr{48000};ddpre::Key cached{};ddstandalone::Engine<8> engine;Embedded embed;
};
class Editor final:public AudioProcessorEditor,private Timer{
 using SA=AudioProcessorValueTreeState::SliderAttachment;using BA=AudioProcessorValueTreeState::ButtonAttachment;using CA=AudioProcessorValueTreeState::ComboBoxAttachment;
 EQ& p;ToggleButton master{"PRE"},lc{"Low Cut"},hc{"High Cut"},phase{"Polarity invert"};std::array<Slider,3> sliders;std::array<ComboBox,2> slopes;std::array<std::unique_ptr<SA>,3> sa;std::array<std::unique_ptr<BA>,4> ba;std::array<std::unique_ptr<CA>,2> ca;
public:explicit Editor(EQ& x):AudioProcessorEditor(x),p(x){ToggleButton* buttons[]={&master,&lc,&hc,&phase};const char* bid[]={"preOn","preLCOn","preHCOn","prePhase"};for(int i=0;i<4;++i){addAndMakeVisible(*buttons[i]);ba[i]=std::make_unique<BA>(p.params,bid[i],*buttons[i]);}const char* sid[]={"preLC","preHC","preGain"};for(int i=0;i<3;++i){auto& sl=sliders[i];sl.setSliderStyle(Slider::LinearHorizontal);sl.setTextBoxStyle(Slider::TextBoxRight,false,90,22);sl.setTextValueSuffix(i==2?" dB":" Hz");sl.setColour(Slider::trackColourId,Colour(80,108,121));sl.setSliderSnapsToMousePosition(false);addAndMakeVisible(sl);sa[i]=std::make_unique<SA>(p.params,sid[i],sl);}for(int i=0;i<2;++i){slopes[i].addItemList(StringArray{"6 dB/Oct","12 dB/Oct","24 dB/Oct","36 dB/Oct","48 dB/Oct"},1);addAndMakeVisible(slopes[i]);ca[i]=std::make_unique<CA>(p.params,i==0?"preLCSlope":"preHCSlope",slopes[i]);}setSize(440,270);startTimerHz(20);}
 void timerCallback()override{repaint(8,8,getWidth()-16,126);}
 void resized()override{master.setBounds(10,139,90,24);lc.setBounds(10,167,90,24);hc.setBounds(10,195,90,24);phase.setBounds(288,235,145,24);for(int i=0;i<2;++i){sliders[i].setBounds(102,167+i*28,200,24);slopes[i].setBounds(307,167+i*28,124,24);}sliders[2].setBounds(102,235,180,24);}
 void paint(Graphics& g)override{g.fillAll(Colour(51,57,63));auto r=Rectangle<int>(8,8,getWidth()-16,126);Image image(Image::ARGB,r.getWidth(),r.getHeight(),true);{Image::BitmapData bits(image,Image::BitmapData::writeOnly);ceq_embed::paint({reinterpret_cast<ceq_embed::Pixel*>(bits.data),r.getWidth(),r.getHeight(),bits.lineStride/4,false},p.snapshot());}g.drawImageAt(image,r.getX(),r.getY());g.setColour(Colour(190,199,205));g.drawText("Gain",10,235,90,24,Justification::centredLeft);}
};
AudioProcessorEditor* EQ::createEditor(){return new Editor(*this);}
Steinberg::TPtrInt Embedded::dispatch(int m,Steinberg::TPtrInt a,Steinberg::TPtrInt b){switch(m){
case REAPER_FXEMBED_WM_IS_SUPPORTED:return 1;
case REAPER_FXEMBED_WM_GETMINMAXINFO:{auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_SizeHints*>(b);if(!h)return 0;h->preferred_aspect=1<<16;h->minimum_aspect=1<<15;h->min_width=24;h->min_height=18;h->max_width=2048;h->max_height=900;return 1;}
case REAPER_FXEMBED_WM_CREATE:return 1;
case REAPER_FXEMBED_WM_DESTROY:owner.gesture(selected,false);selected=-1;return 0;
case REAPER_FXEMBED_WM_PAINT:{auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_IBitmap*>(a);if(!h)return 0;return ceq_embed::paint({h->getBits(),h->getWidth(),h->getHeight(),h->getRowSpan(),h->isFlipped()},owner.snapshot())?1:0;}
case REAPER_FXEMBED_WM_LBUTTONDOWN:case REAPER_FXEMBED_WM_LBUTTONUP:case REAPER_FXEMBED_WM_LBUTTONDBLCLK:case REAPER_FXEMBED_WM_MOUSEMOVE:{auto* d=reinterpret_cast<reaper::REAPER_FXEMBED_DrawInfo*>(b);if(!d)return 0;auto r=ceq_embed::plot(d->width,d->height);if(r.right<=r.left)return 0;double x=double(d->mouse_x-r.left)/(r.right-r.left);if(m==REAPER_FXEMBED_WM_LBUTTONDOWN){owner.gesture(selected,false);selected=owner.nearest(x);owner.gesture(selected,true);}else if(m==REAPER_FXEMBED_WM_LBUTTONUP){owner.gesture(selected,false);selected=-1;}else if(m==REAPER_FXEMBED_WM_LBUTTONDBLCLK){owner.gesture(selected,false);selected=-1;owner.toggle(owner.nearest(x));}else if(selected>=0)owner.move(selected,x);return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}
default:return 0;}}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new EQ();}

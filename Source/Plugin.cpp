#include <JuceHeader.h>
#include "EQCore.h"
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
class EQ final : public AudioProcessor {
public:
 static String id(int i,const char* suffix){return "b"+String(i+1)+suffix;}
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
 return l;}
 AudioProcessorValueTreeState params{*this,nullptr,"ChannelEQState",layout()};
 EQ():AudioProcessor(BusesProperties().withInput("Input",AudioChannelSet::stereo(),true).withOutput("Output",AudioChannelSet::stereo(),true)),embed(*this){global=params.getRawParameterValue("eqOn");for(int i=0;i<4;++i){on[i]=params.getRawParameterValue(id(i,"on"));hz[i]=params.getRawParameterValue(id(i,"hz"));db[i]=params.getRawParameterValue(id(i,"db"));q[i]=params.getRawParameterValue(id(i,"q"));type[i]=(i==0||i==3)?params.getRawParameterValue(id(i,"type")):nullptr;}}
 ceq::Band band(int i) const {int t=type[i]?int(type[i]->load()):0;return {on[i]->load()>.5f,hz[i]->load(),db[i]->load(),q[i]->load(),t==0?ceq::Type::Bell:t==1?(i==0?ceq::Type::LowShelf:ceq::Type::HighShelf):(i==0?ceq::Type::HighPass:ceq::Type::LowPass)};}
 bool enabled()const{return global->load()>.5f;}
 double sampleRate() const{return sr.load();}
 float pre(const char* key)const{return params.getRawParameterValue(key)->load();}
 std::array<ceq::Coeff,6> coeffs()const{std::array<ceq::Coeff,6> c{};if(pre("preOn")>.5f){c[0]=ceq::design({pre("preLCOn")>.5f,pre("preLC"),0,.70710678,ceq::Type::HighPass},sampleRate());c[1]=ceq::design({pre("preHCOn")>.5f,pre("preHC"),0,.70710678,ceq::Type::LowPass},sampleRate());}if(enabled())for(int i=0;i<4;++i)c[i+2]=ceq::design(band(i),sampleRate());return c;}
 double preTarget()const{return pre("preOn")>.5f?std::pow(10.,pre("preGain")/20.)*(pre("prePhase")>.5f?-1.:1.):1.;}
 RangedAudioParameter* param(int i,const char* s){return params.getParameter(id(i,s));}
 void set(int i,const char* s,float v){auto* p=param(i,s);if(p)p->setValueNotifyingHost(p->convertTo0to1(v));}
 void gesture(int i,bool start){if(i<0)return;for(auto s:{"hz","db"}){auto* p=param(i,s);if(start)p->beginChangeGesture();else p->endChangeGesture();}}
 void toggle(int i){auto* p=param(i,"on");p->beginChangeGesture();p->setValueNotifyingHost(p->getValue()>.5f?0.f:1.f);p->endChangeGesture();}
 void move(int i,float x,float y){set(i,"hz",float(ceq::xToHz(x)));auto t=band(i).type;if(t!=ceq::Type::HighPass&&t!=ceq::Type::LowPass)set(i,"db",jlimit(-24.f,24.f,(.5f-y)*48.f));}
 void prepareToPlay(double s,int)override{sr.store(s);current=coeffs();state={};preLevel=preTarget();}
 void releaseResources()override{}
 bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainInputChannelSet()==l.getMainOutputChannelSet()&&l.getMainInputChannelSet().size()>=1&&l.getMainInputChannelSet().size()<=16;}
 bool supportsDoublePrecisionProcessing()const override{return true;}
 template<class T> void run(AudioBuffer<T>& b){ScopedNoDenormals no;auto target=coeffs();const auto gain=preTarget();double a=1.-std::exp(-1./(.005*sampleRate()));auto p=b.getArrayOfWritePointers();int n=std::min(16,b.getNumChannels());for(int j=0;j<b.getNumSamples();++j){preLevel+=(gain-preLevel)*a;for(int i=0;i<6;++i)ceq::approach(current[i],target[i],a);for(int ch=0;ch<n;++ch){double x=p[ch][j]*preLevel;for(int i=0;i<6;++i)x=state[i][ch].tick(x,current[i]);p[ch][j]=T(x);}}}
 void processBlock(AudioBuffer<float>& b,MidiBuffer&)override{run(b);}void processBlock(AudioBuffer<double>& b,MidiBuffer&)override{run(b);}
 const String getName()const override{return "Channel EQ";}bool acceptsMidi()const override{return false;}bool producesMidi()const override{return false;}bool isMidiEffect()const override{return false;}double getTailLengthSeconds()const override{return .5;}
 int getNumPrograms()override{return 1;}int getCurrentProgram()override{return 0;}void setCurrentProgram(int)override{}const String getProgramName(int)override{return "Default";}void changeProgramName(int,const String&)override{}
 bool hasEditor()const override{return true;}AudioProcessorEditor* createEditor()override;
 VST3ClientExtensions* getVST3ClientExtensions()override{return &embed;}
 void getStateInformation(MemoryBlock& b)override{if(auto x=params.copyState().createXml())copyXmlToBinary(*x,b);}void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n);x&&x->hasTagName(params.state.getType()))params.replaceState(ValueTree::fromXml(*x));}
private:
 std::atomic<float>* global=nullptr;std::array<std::atomic<float>*,4>on{},hz{},db{},q{},type{};std::atomic<double> sr{48000};double preLevel=1.;std::array<ceq::Coeff,6> current{};std::array<std::array<ceq::State,16>,6> state{};Embedded embed;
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
  auto r=Rectangle<float>(float(x),float(y),float(w),float(h)).reduced(1.f);bool active=s.isEnabled();bool grey=s.getName()=="Q";
  g.setColour(grey?Colour(92,105,114):Colour(35,57,44));g.fillRoundedRectangle(r,1.5f);
  if(!grey&&active){float fraction=float(s.valueToProportionOfLength(s.getValue()));float barX=r.getX()+r.getWidth()*fraction;g.setColour(Colour(69,116,53));g.fillRect(jlimit(r.getX()+1,r.getRight()-3,barX),r.getY()+2,3.f,r.getHeight()-4);}
  g.setColour(Colour(93,108,117));g.drawRoundedRectangle(r,1.5f,.8f);g.setColour(active?ink:muted);g.setFont(13.f);
  g.drawText(s.getTextFromValue(s.getValue()),r.reduced(5,0).toNearestInt(),Justification::centredRight);
  if(s.isMouseOverOrDragging()){g.setColour(Colour(137,154,160));g.drawRoundedRectangle(r,1.5f,1.f);}
 }
 void drawToggleButton(Graphics& g,ToggleButton& b,bool hover,bool)override{
  auto r=b.getLocalBounds().toFloat();bool on=b.getToggleState();bool lamp=b.getName()=="lamp";float d=lamp?8.f:6.f;g.setColour(on?(lamp?yellow:Colour(123,168,104)):Colour(73,86,93));g.fillEllipse(r.getX()+4,r.getCentreY()-d/2,d,d);g.setColour(on?ink:muted);g.setFont(12.f);g.drawText(b.getButtonText(),r.withTrimmedLeft(16).toNearestInt(),Justification::centredLeft);if(hover){g.setColour(ink.withAlpha(.15f));g.fillRect(r);}
 }
 void drawComboBox(Graphics& g,int w,int h,bool,int,int,int,int,ComboBox&)override{g.setColour(Colour(49,59,65));g.fillRoundedRectangle(0,0,float(w),float(h),2);g.setColour(muted);g.drawRoundedRectangle(.5f,.5f,w-1.f,h-1.f,2,.6f);Path p;p.startNewSubPath(float(w-10),float(h/2-2));p.lineTo(float(w-6),float(h/2+2));p.lineTo(float(w-2),float(h/2-2));g.strokePath(p,PathStrokeType(1.f));}
};
class Editor final:public AudioProcessorEditor,private Timer {
 using SA=AudioProcessorValueTreeState::SliderAttachment;using BA=AudioProcessorValueTreeState::ButtonAttachment;using CA=AudioProcessorValueTreeState::ComboBoxAttachment;
 EQ& p;ChannelLook lf;Graph graph;ToggleButton master{""},preOn{"PRE"},hcOn{"HC"},lcOn{"LC"},phase{"Phase 0°"};std::array<Slider,3> preSlider;std::array<std::unique_ptr<SA>,3> preA;std::array<std::unique_ptr<BA>,5> buttons;
 struct Controls{ToggleButton on;ComboBox type;std::array<Slider,3> slider;std::array<std::unique_ptr<SA>,3> a;std::unique_ptr<BA> b;std::unique_ptr<CA> c;};std::array<Controls,4> controls;
 void slider(Slider& s,const String& name,const String& suffix,double reset){s.setName(name);s.setSliderStyle(Slider::LinearHorizontal);s.setTextBoxStyle(Slider::NoTextBox,false,0,0);s.setSliderSnapsToMousePosition(false);s.setVelocityBasedMode(false);s.setMouseDragSensitivity(220);s.setTextValueSuffix(suffix);s.setNumDecimalPlacesToDisplay(name=="Frequency"?0:name=="Q"?2:1);s.setDoubleClickReturnValue(true,reset);s.setTooltip(name+" — drag or scroll; double-click to reset");addAndMakeVisible(s);}
public:explicit Editor(EQ& x):AudioProcessorEditor(x),p(x),graph(x){
 lf.setColour(ComboBox::textColourId,ink);lf.setColour(PopupMenu::backgroundColourId,panel);lf.setColour(PopupMenu::textColourId,ink);lf.setColour(PopupMenu::highlightedBackgroundColourId,Colour(59,83,56));setLookAndFeel(&lf);addAndMakeVisible(graph);
 std::array<ToggleButton*,5> b{{&master,&preOn,&hcOn,&lcOn,&phase}};const char* bid[]={"eqOn","preOn","preHCOn","preLCOn","prePhase"};for(int i=0;i<5;++i){addAndMakeVisible(*b[i]);buttons[i]=std::make_unique<BA>(p.params,bid[i],*b[i]);}preOn.setName("lamp");master.setTooltip("Global EQ bypass");master.setName("lamp");phase.setTooltip("Invert input polarity");
 const char* pid[]={"preHC","preLC","preGain"};for(int i=0;i<3;++i){slider(preSlider[i],i<2?"Frequency":"Gain",i<2?" Hz":" dB",i==0?20000:i==1?20:0);preA[i]=std::make_unique<SA>(p.params,pid[i],preSlider[i]);}
 const char* names[]={"1  LO","2  LMF","3  HMF","4  HI"};const char* ids[]={"db","hz","q"};for(int i=0;i<4;++i){auto& c=controls[i];c.on.setButtonText(names[i]);addAndMakeVisible(c.on);c.b=std::make_unique<BA>(p.params,EQ::id(i,"on"),c.on);
 if(i==0||i==3){c.type.addItemList(i==0?StringArray{"Bell","Shelf","Cut"}:StringArray{"Bell","Shelf","Cut"},1);c.c=std::make_unique<CA>(p.params,EQ::id(i,"type"),c.type);}else{c.type.addItem("Bell",1);c.type.setSelectedId(1);c.type.setEnabled(false);}addAndMakeVisible(c.type);for(int j=0;j<3;++j){auto& s=c.slider[j];slider(s,j==0?"Gain":j==1?"Frequency":"Q",j==0?" dB":j==1?" Hz":"",j==0?0:j==1?std::array<double,4>{100,500,2000,10000}[i]:.707);c.a[j]=std::make_unique<SA>(p.params,EQ::id(i,ids[j]),s);}}
 setSize(690,385);startTimerHz(15);}
 ~Editor()override{stopTimer();setLookAndFeel(nullptr);}
 void timerCallback()override{phase.setButtonText(phase.getToggleState()?"Phase 180°":"Phase 0°");bool pre=preOn.getToggleState();hcOn.setEnabled(pre);lcOn.setEnabled(pre);phase.setEnabled(pre);for(int j=0;j<3;++j)preSlider[j].setEnabled(pre);for(int i=0;i<4;++i){auto type=p.band(i).type;controls[i].slider[0].setEnabled(type!=ceq::Type::HighPass&&type!=ceq::Type::LowPass);}}
 void resized()override{graph.setBounds(7,6,getWidth()-14,258);master.setBounds(getWidth()-26,5,21,19);int x=10;preOn.setBounds(x,270,116,22);hcOn.setBounds(x+3,294,35,22);lcOn.setBounds(x+3,318,35,22);preSlider[0].setBounds(x+39,294,84,22);preSlider[1].setBounds(x+39,318,84,22);preSlider[2].setBounds(x+39,342,84,20);phase.setBounds(x+3,363,120,17);
 for(int i=0;i<4;++i){x=145+i*134;auto& c=controls[i];c.on.setBounds(x,270,73,22);c.type.setBounds(x+74,272,53,18);for(int j=0;j<3;++j)c.slider[j].setBounds(x+4,294+j*26,120,24);}}
 void paint(Graphics& g)override{g.fillAll(panel);g.setColour(Colour(83,93,100));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.f),4,1.2f);for(int i=0;i<5;++i){int x=i==0?7:142+(i-1)*134;g.setColour(Colour(45,54,60));g.fillRoundedRectangle(float(x),267,131,114,2);g.setColour(Colour(75,87,94));g.drawRoundedRectangle(float(x),267,131,114,2,.8f);}g.setColour(ink);g.setFont(11.f);g.drawText("Gain",13,342,33,20,Justification::centredLeft);}
};
AudioProcessorEditor* EQ::createEditor(){return new Editor(*this);}
Steinberg::TPtrInt Embedded::dispatch(int m,Steinberg::TPtrInt a,Steinberg::TPtrInt b){switch(m){case REAPER_FXEMBED_WM_IS_SUPPORTED:return 1;case REAPER_FXEMBED_WM_GETMINMAXINFO:{auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_SizeHints*>(b);if(!h)return 0;h->preferred_aspect=1<<16;h->minimum_aspect=1<<15;h->min_width=24;h->min_height=18;h->max_width=2048;h->max_height=900;return 1;}case REAPER_FXEMBED_WM_CREATE:return 1;case REAPER_FXEMBED_WM_DESTROY:owner.gesture(selected,false);selected=-1;return 0;case REAPER_FXEMBED_WM_PAINT:{
 auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_IBitmap*>(a);
 if(!h)return 0;
 ceq_embed::Snapshot snap;
 snap.coeffs=owner.coeffs();snap.enabled=owner.enabled();snap.sr=owner.sampleRate();
 snap.preFiltersActive=owner.pre("preOn")>.5f&&(owner.pre("preLCOn")>.5f||owner.pre("preHCOn")>.5f);
 for(int i=0;i<4;++i)snap.bands[i]=owner.band(i);
 const ceq_embed::Bitmap bmp{h->getBits(),h->getWidth(),h->getHeight(),h->getRowSpan(),h->isFlipped()};
 return ceq_embed::paint(bmp,snap)?1:0;}
 case REAPER_FXEMBED_WM_LBUTTONDOWN:case REAPER_FXEMBED_WM_LBUTTONUP:case REAPER_FXEMBED_WM_LBUTTONDBLCLK:case REAPER_FXEMBED_WM_MOUSEMOVE:{auto* d=reinterpret_cast<reaper::REAPER_FXEMBED_DrawInfo*>(b);if(!d)return 0;auto plot=ceq_embed::plot(d->width,d->height);auto r=Rectangle<float>(float(plot.left),float(plot.top),float(plot.right-plot.left),float(plot.bottom-plot.top));if(r.isEmpty())return 0;Point<float> pos(float(d->mouse_x),float(d->mouse_y));if(m==REAPER_FXEMBED_WM_LBUTTONDOWN){owner.gesture(selected,false);selected=nearest(owner,pos,r);owner.gesture(selected,true);}else if(m==REAPER_FXEMBED_WM_LBUTTONUP){owner.gesture(selected,false);selected=-1;}else if(m==REAPER_FXEMBED_WM_LBUTTONDBLCLK){int i=nearest(owner,pos,r);if(i>=0)owner.toggle(i);}else if(selected>=0)owner.move(selected,(pos.x-r.getX())/r.getWidth(),(pos.y-r.getY())/r.getHeight());return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}default:return 0;}}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new EQ();}

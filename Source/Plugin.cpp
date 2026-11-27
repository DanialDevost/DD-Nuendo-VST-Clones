#include <JuceHeader.h>
#include "EQCore.h"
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
 return l;}
 AudioProcessorValueTreeState params{*this,nullptr,"ChannelEQState",layout()};
 EQ():AudioProcessor(BusesProperties().withInput("Input",AudioChannelSet::stereo(),true).withOutput("Output",AudioChannelSet::stereo(),true)),embed(*this){global=params.getRawParameterValue("eqOn");for(int i=0;i<4;++i){on[i]=params.getRawParameterValue(id(i,"on"));hz[i]=params.getRawParameterValue(id(i,"hz"));db[i]=params.getRawParameterValue(id(i,"db"));q[i]=params.getRawParameterValue(id(i,"q"));type[i]=(i==0||i==3)?params.getRawParameterValue(id(i,"type")):nullptr;}}
 ceq::Band band(int i) const {int t=type[i]?int(type[i]->load()):0;return {on[i]->load()>.5f,hz[i]->load(),db[i]->load(),q[i]->load(),t==0?ceq::Type::Bell:t==1?(i==0?ceq::Type::LowShelf:ceq::Type::HighShelf):(i==0?ceq::Type::HighPass:ceq::Type::LowPass)};}
 bool enabled()const{return global->load()>.5f;}
 double sampleRate() const{return sr.load();}
 std::array<ceq::Coeff,4> coeffs()const{std::array<ceq::Coeff,4> c{};if(enabled())for(int i=0;i<4;++i)c[i]=ceq::design(band(i),sampleRate());return c;}
 RangedAudioParameter* param(int i,const char* s){return params.getParameter(id(i,s));}
 void set(int i,const char* s,float v){auto* p=param(i,s);if(p)p->setValueNotifyingHost(p->convertTo0to1(v));}
 void gesture(int i,bool start){if(i<0)return;for(auto s:{"hz","db"}){auto* p=param(i,s);if(start)p->beginChangeGesture();else p->endChangeGesture();}}
 void toggle(int i){auto* p=param(i,"on");p->beginChangeGesture();p->setValueNotifyingHost(p->getValue()>.5f?0.f:1.f);p->endChangeGesture();}
 void move(int i,float x,float y){set(i,"hz",float(ceq::xToHz(x)));auto t=band(i).type;if(t!=ceq::Type::HighPass&&t!=ceq::Type::LowPass)set(i,"db",jlimit(-24.f,24.f,(.5f-y)*48.f));}
 void prepareToPlay(double s,int)override{sr.store(s);current=coeffs();state={};}
 void releaseResources()override{}
 bool isBusesLayoutSupported(const BusesLayout& l)const override{return l.getMainInputChannelSet()==l.getMainOutputChannelSet()&&l.getMainInputChannelSet().size()>=1&&l.getMainInputChannelSet().size()<=16;}
 bool supportsDoublePrecisionProcessing()const override{return true;}
 template<class T> void run(AudioBuffer<T>& b){ScopedNoDenormals no;auto target=coeffs();double a=1.-std::exp(-1./(.005*sampleRate()));auto p=b.getArrayOfWritePointers();int n=std::min(16,b.getNumChannels());for(int j=0;j<b.getNumSamples();++j){for(int i=0;i<4;++i)ceq::approach(current[i],target[i],a);for(int ch=0;ch<n;++ch){double x=p[ch][j];for(int i=0;i<4;++i)x=state[i][ch].tick(x,current[i]);p[ch][j]=T(x);}}}
 void processBlock(AudioBuffer<float>& b,MidiBuffer&)override{run(b);}void processBlock(AudioBuffer<double>& b,MidiBuffer&)override{run(b);}
 const String getName()const override{return "Channel EQ";}bool acceptsMidi()const override{return false;}bool producesMidi()const override{return false;}bool isMidiEffect()const override{return false;}double getTailLengthSeconds()const override{return .5;}
 int getNumPrograms()override{return 1;}int getCurrentProgram()override{return 0;}void setCurrentProgram(int)override{}const String getProgramName(int)override{return "Default";}void changeProgramName(int,const String&)override{}
 bool hasEditor()const override{return true;}AudioProcessorEditor* createEditor()override;
 VST3ClientExtensions* getVST3ClientExtensions()override{return &embed;}
 void getStateInformation(MemoryBlock& b)override{if(auto x=params.copyState().createXml())copyXmlToBinary(*x,b);}void setStateInformation(const void* d,int n)override{if(auto x=getXmlFromBinary(d,n);x&&x->hasTagName(params.state.getType()))params.replaceState(ValueTree::fromXml(*x));}
private:
 std::atomic<float>* global=nullptr;std::array<std::atomic<float>*,4>on{},hz{},db{},q{},type{};std::atomic<double> sr{48000};std::array<ceq::Coeff,4> current{};std::array<std::array<ceq::State,16>,4> state{};Embedded embed;
};
static const Colour panel(52,57,63), graphBG(31,36,41), ink(211,219,225), accent(124,194,222);
static Rectangle<float> graphArea(Rectangle<float> r){return r.reduced(std::min(8.f,std::min(r.getWidth(),r.getHeight())*.10f));}
static Point<float> node(EQ& p,int i,Rectangle<float> r){auto b=p.band(i);return {r.getX()+r.getWidth()*float(ceq::hzToX(b.hz)),r.getY()+r.getHeight()*float(.5-b.db/48.)};}
static int nearest(EQ& p,Point<float> pos,Rectangle<float> r){int hit=-1;float d=18;for(int i=0;i<4;++i){auto dist=node(p,i,r).getDistanceFrom(pos);if(dist<d){hit=i;d=dist;}}return hit;}
static void paintGraph(Graphics& g,EQ& p,Rectangle<float> outer,bool large){g.setColour(graphBG);g.fillRect(outer);auto r=graphArea(outer);if(r.getWidth()<1||r.getHeight()<1)return;g.setColour(Colour(58,65,72));for(double f:{20.,50.,100.,200.,500.,1000.,2000.,5000.,10000.,20000.}){float x=r.getX()+r.getWidth()*float(ceq::hzToX(f));g.drawVerticalLine(roundToInt(x),r.getY(),r.getBottom());}for(int d:{-24,-12,0,12,24}){float y=r.getY()+r.getHeight()*(.5f-d/48.f);g.setColour(d==0?Colour(100,109,118):Colour(58,65,72));g.drawHorizontalLine(roundToInt(y),r.getX(),r.getRight());}
 auto c=p.coeffs();Path path;int w=std::max(2,int(r.getWidth()));for(int x=0;x<=w;++x){double f=ceq::xToHz(double(x)/w),db=0;for(auto b:c)db+=ceq::response(b,f,p.sampleRate());float y=r.getY()+r.getHeight()*float(.5-std::clamp(db,-24.,24.)/48.);if(!x)path.startNewSubPath(r.getX(),y);else path.lineTo(r.getX()+r.getWidth()*x/w,y);}g.setColour(p.enabled()?accent:Colour(116,125,132));g.strokePath(path,PathStrokeType(large?2.f:1.2f));
 for(int i=0;i<4;++i){auto pos=node(p,i,r);float radius=large?9.f:3.f;g.setColour(p.band(i).enabled&&p.enabled()?accent:Colour(89,99,109));g.fillEllipse(pos.x-radius,pos.y-radius,2*radius,2*radius);if(large){g.setColour(graphBG);g.setFont(11.f);g.drawText(String(i+1),Rectangle<float>(pos.x-9,pos.y-9,18,18).toNearestInt(),Justification::centred);}}
}
class Graph final:public Component,private Timer{EQ& p;int selected=-1;public:explicit Graph(EQ& x):p(x){startTimerHz(25);}~Graph()override{p.gesture(selected,false);}void timerCallback()override{repaint();}void paint(Graphics& g)override{paintGraph(g,p,getLocalBounds().toFloat(),true);}void mouseDown(const MouseEvent& e)override{selected=nearest(p,e.position,graphArea(getLocalBounds().toFloat()));p.gesture(selected,true);}void mouseDrag(const MouseEvent& e)override{if(selected<0)return;auto r=graphArea(getLocalBounds().toFloat());p.move(selected,(e.position.x-r.getX())/r.getWidth(),(e.position.y-r.getY())/r.getHeight());}void mouseUp(const MouseEvent&)override{p.gesture(selected,false);selected=-1;}void mouseDoubleClick(const MouseEvent& e)override{int i=nearest(p,e.position,graphArea(getLocalBounds().toFloat()));if(i>=0)p.toggle(i);}};
class Editor final:public AudioProcessorEditor{
 using SA=AudioProcessorValueTreeState::SliderAttachment;using BA=AudioProcessorValueTreeState::ButtonAttachment;using CA=AudioProcessorValueTreeState::ComboBoxAttachment;
 EQ& p;LookAndFeel_V4 lf;Graph graph;ToggleButton master{"EQ"};std::unique_ptr<BA> masterA;
 struct Controls{ToggleButton on;ComboBox type;std::array<Slider,3> slider;std::array<std::unique_ptr<SA>,3> a;std::unique_ptr<BA> b;std::unique_ptr<CA> c;};std::array<Controls,4> controls;
public:explicit Editor(EQ& x):AudioProcessorEditor(x),p(x),graph(x){lf.setColour(Slider::rotarySliderFillColourId,accent);lf.setColour(Slider::rotarySliderOutlineColourId,graphBG);lf.setColour(Slider::thumbColourId,ink);lf.setColour(Slider::textBoxTextColourId,ink);lf.setColour(Slider::textBoxBackgroundColourId,graphBG);lf.setColour(ComboBox::backgroundColourId,graphBG);lf.setColour(ComboBox::textColourId,ink);setLookAndFeel(&lf);addAndMakeVisible(graph);addAndMakeVisible(master);masterA=std::make_unique<BA>(p.params,"eqOn",master);
 const char* names[]={"Low","Low Mid","High Mid","High"};const char* ids[]={"db","hz","q"};for(int i=0;i<4;++i){auto& c=controls[i];c.on.setButtonText(names[i]);addAndMakeVisible(c.on);c.b=std::make_unique<BA>(p.params,EQ::id(i,"on"),c.on);if(i==0||i==3){c.type.addItemList(i==0?StringArray{"Bell","Low Shelf","Low Cut"}:StringArray{"Bell","High Shelf","High Cut"},1);c.c=std::make_unique<CA>(p.params,EQ::id(i,"type"),c.type);}else{c.type.addItem("Bell",1);c.type.setSelectedId(1);c.type.setEnabled(false);}addAndMakeVisible(c.type);for(int j=0;j<3;++j){auto& s=c.slider[j];s.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);s.setTextBoxStyle(Slider::TextBoxBelow,false,49,18);s.setNumDecimalPlacesToDisplay(j==2?2:1);addAndMakeVisible(s);c.a[j]=std::make_unique<SA>(p.params,EQ::id(i,ids[j]),s);s.setDoubleClickReturnValue(true,j==0?0:j==1?std::array<double,4>{100,500,2000,10000}[i]:.707);}}setSize(690,395);}
 ~Editor()override{setLookAndFeel(nullptr);}void resized()override{master.setBounds(12,7,68,24);graph.setBounds(12,36,getWidth()-24,201);for(int i=0;i<4;++i){auto& c=controls[i];int x=12+i*167;c.on.setBounds(x+4,246,100,23);c.type.setBounds(x+4,272,155,23);for(int j=0;j<3;++j)c.slider[j].setBounds(x+2+j*53,301,53,70);}}
 void paint(Graphics& g)override{g.fillAll(panel);g.setColour(ink);g.setFont(14.f);g.drawText("CHANNEL EQUALIZER",90,7,270,24,Justification::centredLeft);for(int i=0;i<4;++i){int x=12+i*167;g.setColour(Colour(44,49,54));g.fillRoundedRectangle(float(x),242,163,145,2);g.setColour(ink);g.setFont(10.f);for(int j=0;j<3;++j)g.drawText(std::array<String,3>{"GAIN","FREQ","Q"}[j],x+j*53,371,53,13,Justification::centred);}}
};
AudioProcessorEditor* EQ::createEditor(){return new Editor(*this);}
Steinberg::TPtrInt Embedded::dispatch(int m,Steinberg::TPtrInt a,Steinberg::TPtrInt b){switch(m){case REAPER_FXEMBED_WM_IS_SUPPORTED:return 1;case REAPER_FXEMBED_WM_GETMINMAXINFO:{auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_SizeHints*>(b);if(!h)return 0;h->preferred_aspect=2<<16;h->minimum_aspect=1<<15;h->min_width=24;h->min_height=18;h->max_width=2048;h->max_height=900;return 1;}case REAPER_FXEMBED_WM_CREATE:return 1;case REAPER_FXEMBED_WM_DESTROY:owner.gesture(selected,false);selected=-1;return 0;case REAPER_FXEMBED_WM_PAINT:{auto* h=reinterpret_cast<reaper::REAPER_FXEMBED_IBitmap*>(a);if(!h||!h->getBits()||h->getWidth()<1||h->getHeight()<1)return 0;int w=h->getWidth(),ht=h->getHeight();Image img(Image::RGB,w,ht,true);Graphics g(img);paintGraph(g,owner,{0.f,0.f,float(w),float(ht)},false);Image::BitmapData data(img,Image::BitmapData::readOnly);for(int y=0;y<ht;++y){auto* row=h->getBits()+std::ptrdiff_t(h->isFlipped()?ht-1-y:y)*h->getRowSpan();for(int x=0;x<w;++x){auto c=data.getPixelColour(x,y);row[x]=0xff000000u|(uint32_t(c.getRed())<<16)|(uint32_t(c.getGreen())<<8)|c.getBlue();}}return 1;}
 case REAPER_FXEMBED_WM_LBUTTONDOWN:case REAPER_FXEMBED_WM_LBUTTONUP:case REAPER_FXEMBED_WM_LBUTTONDBLCLK:case REAPER_FXEMBED_WM_MOUSEMOVE:{auto* d=reinterpret_cast<reaper::REAPER_FXEMBED_DrawInfo*>(b);if(!d)return 0;auto r=graphArea({0.f,0.f,float(d->width),float(d->height)});if(r.isEmpty())return 0;Point<float> pos(float(d->mouse_x),float(d->mouse_y));if(m==REAPER_FXEMBED_WM_LBUTTONDOWN){owner.gesture(selected,false);selected=nearest(owner,pos,r);owner.gesture(selected,true);}else if(m==REAPER_FXEMBED_WM_LBUTTONUP){owner.gesture(selected,false);selected=-1;}else if(m==REAPER_FXEMBED_WM_LBUTTONDBLCLK){int i=nearest(owner,pos,r);if(i>=0)owner.toggle(i);}else if(selected>=0)owner.move(selected,(pos.x-r.getX())/r.getWidth(),(pos.y-r.getY())/r.getHeight());return REAPER_FXEMBED_RETNOTIFY_INVALIDATE;}default:return 0;}}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new EQ();}

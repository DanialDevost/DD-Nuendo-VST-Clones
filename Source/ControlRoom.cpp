#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <cmath>

using namespace juce;
namespace {
constexpr int banks=8, width=16, channels=banks*width;
constexpr float ceiling=0.25118864f; // -12 dBFS sample-peak diagnostic guard
using Routes=std::array<std::array<std::atomic<bool>,channels>,channels>;

class ControlRoom final : public AudioProcessor {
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
public:
 Routes routes{};
 std::array<std::atomic<float>,channels> inputPeak{},outputPeak{};
 std::array<std::atomic<bool>,channels> inputLive{},outputLive{};
 std::atomic<bool> armed{false};
 std::atomic<float> trim{-30.f};
 std::atomic<int> inCount{0},outCount{0};
 ControlRoom():AudioProcessor(buses()){clearRoutes();}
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
  armed.store(false);rate.store(std::max(1.,sr));
  const int n=std::max(1,maxBlock);
  single.prepare(n);dual.prepare(n);capacity.store(n);
  gains={};setLatencySamples(0);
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
   const double level=std::pow(10.,double(std::clamp(trim.load(),-60.f,0.f))/20.);
   const int ramp=std::max(1,int(sr*.005));
   for(int o=0;o<channels;++o){
    if(!outs[o]){gains[o].fill(0);continue;}
    T* dest=outs[o]+start;
    FloatVectorOperations::clear(dest,n);
    if(!enabled){gains[o].fill(0);continue;}
    for(int i=0;i<channels;++i){
     auto& g=gains[o][i];
     if(!ins[i]){g=0;continue;}
     const double target=routes[o][i].load(std::memory_order_relaxed)?level:0.;
     if(g==0. && target==0.)continue;
     const T* src=s.input.getReadPointer(i);
     // A 5 ms full-scale slew, with an exact endpoint.
     const double delta=target-g;
     const double step=std::clamp(delta,-1./ramp,1./ramp);
     int count=0;
     if(step!=0.)count=std::min(n,int(std::ceil(std::abs(delta/step))));
     for(int j=0;j<count;++j){
      g=step>0?std::min(target,g+step):std::max(target,g+step);
      dest[j]+=src[j]*T(g);
     }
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
  xml.setAttribute("version",1);xml.setAttribute("trim",double(trim.load()));
  String bits;bits.preallocateBytes(channels*channels+1);
  for(auto& row:routes)for(auto& cell:row)bits+=cell.load()?"1":"0";
  xml.addTextElement(bits);copyXmlToBinary(xml,dest);
 }
 void setStateInformation(const void* data,int n)override{
  clearRoutes();trim.store(-30.f);
  auto x=getXmlFromBinary(data,n);
  if(!x||!x->hasTagName("ControlRoomDiagnostic")||x->getIntAttribute("version")!=1)return;
  const auto bits=x->getAllSubText();
  if(bits.length()!=channels*channels)return;
  for(int i=0;i<bits.length();++i)if(bits[i]!='0'&&bits[i]!='1')return;
  const auto db=x->getDoubleAttribute("trim",-30.);
  if(std::isfinite(db))trim.store(float(std::clamp(db,-60.,0.)));
  for(int o=0;o<channels;++o)for(int i=0;i<channels;++i)routes[o][i].store(bits[o*channels+i]=='1');
  // Never restore an armed monitor.
 }
};

class Panel final:public AudioProcessorEditor,private Timer {
 ControlRoom& p;
 ComboBox inBank,outBank;
 TextButton arm{"ENABLE OUTPUTS"},clear{"Clear routes"},identity{"Patch 1:1"};
 Slider level;
 int ib=0,ob=0;
 static constexpr int x0=72,y0=185,cell=29;
 const Colour bg{52,57,63},text{205,214,222},dark{27,32,36};
 void timerCallback()override{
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
 explicit Panel(ControlRoom& owner):AudioProcessorEditor(owner),p(owner){
  for(int k=0;k<banks;++k){
   const auto label=String(k*width+1)+"–"+String((k+1)*width);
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
  g.drawText("CONTROL ROOM  /  128 × 128 DIAGNOSTIC",12,5,676,24,Justification::centredLeft);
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
  g.setColour(text);g.drawText("Native REAPER routing • zero added latency • output enable is never saved",12,658,676,24,Justification::centredLeft);
 }
 void mouseDown(const MouseEvent& e)override{
  const int x=e.x-x0,y=e.y-y0;
  if(x<0||y<0||x>=width*cell||y>=width*cell)return;
  auto& route=p.routes[ob*width+y/cell][ib*width+x/cell];route.store(!route.load());repaint();
 }
};
AudioProcessorEditor* ControlRoom::createEditor(){return new Panel(*this);}
}
AudioProcessor* JUCE_CALLTYPE createPluginFilter(){return new ControlRoom();}

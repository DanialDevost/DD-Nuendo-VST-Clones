// Original JUCE rendering inspired by the compact Control Room layout.
class RoomLook final:public LookAndFeel_V4 {
public:
 void drawButtonBackground(Graphics& g,Button& b,const Colour& colour,bool over,bool down)override{
  auto r=b.getLocalBounds().toFloat().reduced(1);const bool header=b.getComponentID()=="rack";
  const bool round=b.getComponentID()=="round";const float radius=round?r.getHeight()*.5f:3.f;
  Colour base=b.getToggleState()?b.findColour(TextButton::buttonOnColourId):colour;
  if(!b.isEnabled())base=base.darker(.6f);else if(down)base=base.darker(.3f);else if(over)base=base.brighter(.12f);
  g.setColour(Colour(13,18,23));g.fillRoundedRectangle(r,radius);
  r=r.reduced(1);g.setGradientFill(ColourGradient(base.brighter(header?.08f:.30f),r.getX(),r.getY(),base.darker(.32f),r.getX(),r.getBottom(),false));
  g.fillRoundedRectangle(r,radius);g.setColour(Colour(127,135,140).withAlpha(.8f));g.drawRoundedRectangle(r,radius,.8f);
  g.setColour(Colours::white.withAlpha(.15f));g.drawLine(r.getX()+3,r.getY()+1,r.getRight()-3,r.getY()+1,.7f);
 }
 Font getTextButtonFont(TextButton&,int h)override{return Font(FontOptions(float(jlimit(10,13,h-8)),Font::bold));}
 void drawButtonText(Graphics& g,TextButton& b,bool,bool)override{
  g.setFont(getTextButtonFont(b,b.getHeight()));
  const bool header=b.getComponentID()=="rack";
  g.setColour((header||b.getComponentID()=="round")?Colours::white:Colour(16,21,25));
  if(!b.isEnabled())g.setColour(Colour(87,91,94));
  g.drawFittedText(b.getButtonText(),b.getLocalBounds().reduced(5,1),header?Justification::centredLeft:Justification::centred,1);
 }
 void drawRotarySlider(Graphics& g,int x,int y,int w,int h,float pos,float start,float end,Slider& s)override{
  float radius=std::min(w,h)*.43f,cx=x+w*.5f,cy=y+h*.5f;
  auto circle=Rectangle<float>(cx-radius,cy-radius,2*radius,2*radius);
  for(int i=0;i<=20;++i){float a=start+(end-start)*i/20.f;g.setColour(Colour(122,130,137));g.drawLine(cx+std::sin(a)*(radius+3),cy-std::cos(a)*(radius+3),cx+std::sin(a)*(radius+6),cy-std::cos(a)*(radius+6),1);}
  g.setColour(Colour(11,15,18));g.fillEllipse(circle.expanded(2));
  g.setGradientFill(ColourGradient(Colour(193,198,198),cx,cy-radius,Colour(55,62,67),cx,cy+radius,false));g.fillEllipse(circle);
  circle=circle.reduced(3);Colour c=s.findColour(Slider::rotarySliderFillColourId);
  g.setGradientFill(ColourGradient(c.brighter(.35f),cx,cy-radius,c.darker(.55f),cx,cy+radius,false));g.fillEllipse(circle);
  float a=start+(end-start)*pos;g.setColour(Colours::white);g.drawLine(cx+std::sin(a)*(radius-10),cy-std::cos(a)*(radius-10),cx+std::sin(a)*(radius-5),cy-std::cos(a)*(radius-5),2);
  g.setFont(Font(FontOptions(12.f,Font::bold)));g.drawText(String(s.getValue(),1),circle.toNearestInt(),Justification::centred);
 }
};
class Mixer final:public Component,private Timer {
 ControlRoom& p;
 RoomLook look;
 struct Rack:Component {Mixer& owner;explicit Rack(Mixer& m):owner(m){}void paint(Graphics& g)override{owner.paintRack(g);}} rack{*this};
 Viewport scroll;
 std::array<TextButton,9> headers;
 std::array<bool,9> expanded{{false,false,false,false,false,false,false,false,false}};
 ComboBox ext;
 std::array<ComboBox,5> src;
 std::array<TextButton,7> mix;
 std::array<TextButton,4> monitors,quickMon,mainCue,phoneCue,presetButtons;
 std::array<ComboBox,4> presetMenus;
 std::array<TextButton,16> speakers;
 std::array<TextButton,cr::GroupCount> groups;
 TextButton sourceSolo{"Source"},outputSolo{"Speakers"},center{"To C"},front{"S > L/R"},all{"Clear"};
 Label soloInfo,mainInfo,phoneInfo;
 std::array<Slider,6> level;
 std::array<TextButton,6> mute;
 std::array<TextButton,5> tb;
 TextButton dim{"Dim"},ref{"Ref"},talk{"Talkback"},mixListen{"Mix"},extListen{"Ext"},phoneMix{"Mix"},phoneExt{"Ext"},presetStep{"1"};
 std::array<Rectangle<int>,6> meters{};
 Rectangle<int> speakerArea;
 int menuMonitor=-1,lastSoloFormat=-1;
 const Colour bg{37,42,47},grey{142,149,153},blue{66,139,191},amber{197,146,64},red{164,66,60};
 void button(TextButton& b,const String& name,std::function<void()> cb,bool upper=false,const char* id=""){
  b.setButtonText(name);b.setComponentID(id);b.setColour(TextButton::buttonColourId,grey);b.setColour(TextButton::buttonOnColourId,blue);b.onClick=std::move(cb);
  (upper?static_cast<Component&>(rack):static_cast<Component&>(*this)).addAndMakeVisible(b);
 }
 void state(TextButton& b,bool on,Colour colour){b.setColour(TextButton::buttonOnColourId,colour);b.setToggleState(on,dontSendNotification);}
 void place(Component& c,Rectangle<int> b,bool v=true){c.setVisible(v);if(v)c.setBounds(b);}
 void fillSources(ComboBox& cb,int d){
  cb.clear(dontSendNotification);cb.addItem(d==0?"Follow Main":"Follow Mix / Ext",1);
  for(int i=0;i<cr::SourceCount;++i){cb.addItem(p.sourceName(i),i+2);cb.setItemEnabled(i+2,p.available(i));}
  cb.setSelectedId(p.source[d].load()+2,dontSendNotification);
 }
 void refreshPresets(int mon){
  if(menuMonitor!=mon){menuMonitor=mon;for(auto& cb:presetMenus){cb.clear(dontSendNotification);cb.addItem("Unused",1);cb.addItem("Auto / Native",2);for(int i=0;i<cr::FormatCount;++i)if(cr::presetAllowed(mon,i))cb.addItem(cr::formatNames[i],i+3);}}
  for(int j=0;j<4;++j){const int v=p.presets[mon][j].load();presetMenus[j].setSelectedId(v+3,dontSendNotification);presetButtons[j].setEnabled(v!=cr::Unused);state(presetButtons[j],p.presetSlot[mon].load()==j,blue);}
 }
 void stepPreset(){const int m=p.monitor.load(),slot=p.presetSlot[m].load();for(int n=1;n<=4;++n){int j=(slot+n)%4;if(p.presets[m][j].load()!=cr::Unused){p.selectPreset(m,j);break;}}}
 void selectPhone(int s){p.source[0].store(s);}
 void timerCallback()override{
  if(!isShowing())return;
  const int mon=p.monitor.load(),mc=p.mainCue.load(),source=p.source[0].load();
  state(mixListen,mc<0&&!p.externalActive.load(),amber);state(extListen,mc<0&&p.externalActive.load(),amber);
  state(phoneMix,source<0||source==p.mainSource.load(),amber);state(phoneExt,source==7+p.external.load(),amber);
  for(int i=0;i<4;++i){state(mainCue[i],mc==i,amber);state(phoneCue[i],source==9+i,amber);phoneCue[i].setEnabled(p.available(9+i));state(monitors[i],mon==i,blue);state(quickMon[i],mon==i,blue);}
  for(int i=0;i<7;++i){mix[i].setButtonText(p.sourceName(i));state(mix[i],mc<0&&!p.externalActive.load()&&p.mainSource.load()==i,blue);}
  ext.setSelectedId(p.external.load()+1,dontSendNotification);
  for(int i=0;i<6;++i){state(mute[i],p.muted[i].load(),red);if(!level[i].isMouseButtonDown())level[i].setValue(p.levels[i].load(),dontSendNotification);}
  for(int i=0;i<5;++i){state(tb[i],p.tbTo[i].load(),Colour(79,166,119));src[i].setSelectedId(p.source[i].load()+2,dontSendNotification);for(int k=11;k<13;++k)src[i].setItemEnabled(k+2,p.available(k));}
  state(dim,p.dim.load(),blue);state(ref,p.reference.load(),blue);state(talk,p.talk.load(),Colour(79,166,119));
  refreshPresets(mon);presetStep.setButtonText(String(p.presetSlot[mon].load()+1));
  mainInfo.setText(cr::formatNames[p.selectedPreset(mon)<0?cr::monitorFormats[mon]:p.selectedPreset(mon)],dontSendNotification);
  phoneInfo.setText(source<0?"Follow Main":p.sourceName(source),dontSendNotification);
  const int fmt=p.soloFormat();const unsigned avail=cr::layoutMask(fmt),mask=p.validSolo();
  state(sourceSolo,p.soloSource.load(),blue);state(outputSolo,!p.soloSource.load(),blue);
  for(int i=0;i<16;++i){speakers[i].setEnabled((avail&cr::roleBit(i))!=0);state(speakers[i],(mask&cr::roleBit(i))!=0,amber);}
  for(int i=0;i<cr::GroupCount;++i){unsigned m=cr::groupMask(i)&avail;groups[i].setEnabled(m!=0);state(groups[i],m&&m==mask,amber);}
  state(center,mask&&p.soloListen.load()==cr::CenterListen,amber);center.setEnabled(mask!=0);state(front,mask&&p.soloListen.load()==cr::FrontListen,amber);front.setEnabled((avail&cr::groupMask(cr::SurroundGroup))!=0);state(all,!mask,blue);
  soloInfo.setText(mask?"SOLO ACTIVE":cr::formatNames[fmt],dontSendNotification);state(headers[6],mask!=0,amber);
  headers[6].setButtonText(String::charToString(expanded[6]?0x25bc:0x25b6)+(mask?"  Channels [SOLO]":"  Channels"));
  if(fmt!=lastSoloFormat){lastSoloFormat=fmt;layoutRack();}
  rack.repaint();repaint();
 }
 void layoutRack(){
  const int w=std::max(180,scroll.getWidth()-12);int y=3;
  auto header=[&](int i,const String& n){headers[i].setButtonText(String::charToString(expanded[i]?0x25bc:0x25b6)+"  "+n);headers[i].setBounds(3,y,w-6,22);y+=26;};
  header(0,"External");place(ext,{5,y,w-10,24},expanded[0]);if(expanded[0])y+=29;
  header(1,"Monitor Sources");for(int i=0;i<7;++i)place(mix[i],{5+(i%2)*(w-10)/2,y+i/2*25,(w-10)/2-2,23},expanded[1]);if(expanded[1])y+=103;
  for(int i=0;i<4;++i){
   const int d=i+2;header(d,"Cue "+String(i+1)+"    stereo");bool v=expanded[d];meters[d]={};
   headers[d].setBounds(49,y-26,w-52,22);place(mute[d],{3,y-26,44,22});place(src[i+1],{5,y,w-10,24},v);place(tb[i+1],{5,y+40,48,27},v);place(level[d],{58,y+28,w-103,56},v);
   if(v){meters[d]={w-41,y+28,36,55};y+=89;}
  }
  header(6,"Channels");bool v=expanded[6];speakerArea={};
  place(sourceSolo,{5,y,(w-10)/2-2,22},v);place(outputSolo,{5+(w-10)/2,y,(w-10)/2,22},v);
  place(soloInfo,{5,y+24,w-10,19},v);
  if(v)speakerArea={16,y+45,w-32,145};
  const unsigned avail=cr::layoutMask(p.soloFormat());
  // Speaker positions in a compact room diagram, including overheads.
  const float xy[16][2]={{.12f,.10f},{.88f,.10f},{.50f,.10f},{.50f,.28f},{.08f,.52f},{.92f,.52f},{.23f,.88f},{.77f,.88f},{.30f,.37f},{.70f,.37f},{.30f,.55f},{.70f,.55f},{.30f,.71f},{.70f,.71f},{.12f,.32f},{.88f,.32f}};
  for(int i=0;i<16;++i)place(speakers[i],{int(16+(w-32)*xy[i][0])-16,int(y+45+145*xy[i][1])-10,32,20},v&&(avail&cr::roleBit(i)));
  for(int i=0;i<5;++i)place(groups[i],{5+i*(w-10)/5,y+194,(w-10)/5-2,22},v);
  place(center,{5,y+219,(w-10)/3-2,22},v);place(front,{5+(w-10)/3,y+219,(w-10)/3-2,22},v);place(all,{5+2*(w-10)/3,y+219,(w-10)/3,22},v);if(v)y+=245;
  header(7,"Downmix Presets");for(int i=0;i<4;++i){place(presetButtons[i],{5,y+i*26,42,23},expanded[7]);place(presetMenus[i],{50,y+i*26,w-55,23},expanded[7]);}if(expanded[7])y+=106;
  header(8,"Monitors");for(int i=0;i<4;++i)place(monitors[i],{5,y+i*26,w-10,23},expanded[8]);if(expanded[8])y+=106;
  rack.setSize(w,y+4);
 }
 void meter(Graphics& g,int d){
  auto r=meters[d];if(r.isEmpty())return;g.setColour(Colour(6,9,12));g.fillRoundedRectangle(r.toFloat(),3);
  const int mon=p.monitor.load(),first=d==0?cr::monitorOffsets[mon]:cr::destOffsets[d-1],n=d==0?cr::layouts[cr::monitorFormats[mon]].n:2;
  auto b=r.reduced(3);const int barW=std::max(1,(b.getWidth()-12)/n);
  for(int i=0;i<n;++i){float db=Decibels::gainToDecibels(p.outputPeak[first+i].load(),-60.f);float f=jlimit(0.f,1.f,(db+60)/60);
   Rectangle<int> lane(b.getX()+i*barW,b.getY(),std::max(1,barW-1),b.getHeight());g.setColour(Colour(19,25,29));g.fillRect(lane);
   g.setGradientFill(ColourGradient(Colour(230,171,54),0,float(b.getY()),Colour(68,151,188),0,float(b.getBottom()),false));g.fillRect(lane.removeFromBottom(roundToInt(b.getHeight()*f)));
  }
  g.setColour(Colour(134,144,151));g.setFont(9.f);for(int db:{0,-12,-24,-40}){int yy=b.getY()+(-db)*b.getHeight()/60;g.drawText(String(-db),r.getRight()-13,yy-4,12,9,Justification::centred);}
  g.setColour(Colour(105,114,121));g.drawRoundedRectangle(r.toFloat().reduced(.5f),3,1);
 }
 void paintRack(Graphics& g){g.fillAll(bg);if(!speakerArea.isEmpty()){g.setColour(Colour(7,10,12));g.fillRoundedRectangle(speakerArea.toFloat(),14);}for(int d=2;d<6;++d)meter(g,d);}
 public:
 explicit Mixer(ControlRoom& owner):p(owner){
  setLookAndFeel(&look);look.setColour(ComboBox::backgroundColourId,Colour(10,14,17));look.setColour(ComboBox::outlineColourId,Colour(108,117,123));look.setColour(ComboBox::textColourId,Colours::white);
  addAndMakeVisible(scroll);scroll.setViewedComponent(&rack,false);scroll.setScrollBarsShown(true,false);scroll.setScrollBarThickness(9);
  for(int i=0;i<9;++i){button(headers[i],"",[this,i]{expanded[i]=!expanded[i];layoutRack();},true,"rack");headers[i].setColour(TextButton::buttonColourId,Colour(89,95,100));}
  rack.addAndMakeVisible(ext);ext.addItem("External 7.1",1);ext.addItem("External Stereo",2);ext.onChange=[this]{if(ext.getSelectedId())p.chooseExternal(ext.getSelectedId()-1);};
  for(int i=0;i<7;++i)button(mix[i],p.sourceName(i),[this,i]{p.chooseMix(i);},true);
  const char* monNames[]={"7.1.4","7.1","Stereo","Stereo"};
  for(int i=0;i<4;++i){
   String a=String::charToString('A'+i);button(monitors[i],a+"   "+monNames[i],[this,i]{p.chooseMonitor(i);},true);button(quickMon[i],a,[this,i]{p.chooseMonitor(i);});
   button(mainCue[i],"C"+String(i+1),[this,i]{p.chooseCue(i);});button(phoneCue[i],"C"+String(i+1),[this,i]{selectPhone(9+i);});
   button(presetButtons[i],String(i+1),[this,i]{p.selectPreset(p.monitor.load(),i);},true);
   rack.addAndMakeVisible(presetMenus[i]);presetMenus[i].onChange=[this,i]{if(menuMonitor==p.monitor.load()&&presetMenus[i].getSelectedId())p.assignPreset(menuMonitor,i,presetMenus[i].getSelectedId()-3);};
  }
  button(mixListen,"Mix",[this]{p.chooseExternalMode(false);});button(extListen,"Ext",[this]{p.chooseExternalMode(true);});
  button(phoneMix,"Mix",[this]{selectPhone(-1);});button(phoneExt,"Ext",[this]{selectPhone(7+p.external.load());});
  button(presetStep,"1",[this]{stepPreset();});button(dim,"Dim",[this]{p.dim.store(!p.dim.load());},false,"round");button(ref,"Ref",[this]{p.reference.store(!p.reference.load());},false,"round");
  button(talk,"Talkback",[]{});talk.onStateChange=[this]{p.talk.store(talk.isDown());};
  button(sourceSolo,"Source",[this]{p.chooseSoloDomain(true);},true);button(outputSolo,"Speakers",[this]{p.chooseSoloDomain(false);},true);
  for(int i=0;i<16;++i)button(speakers[i],cr::roleNames[i],[this,i]{p.toggleSoloRole(i,ModifierKeys::getCurrentModifiersRealtime().isCtrlDown());},true);
  const char* names[]={"L/R","Front","Surr","LFE","Height"};for(int i=0;i<5;++i)button(groups[i],names[i],[this,i]{p.toggleSoloGroup(i);},true);
  button(center,"To C",[this]{p.centerSolo();},true);button(front,"S > L/R",[this]{p.surroundFront();},true);button(all,"Clear",[this]{p.clearSolo();},true);
  rack.addAndMakeVisible(soloInfo);soloInfo.setJustificationType(Justification::centred);addAndMakeVisible(mainInfo);mainInfo.setJustificationType(Justification::centred);mainInfo.setFont(Font(FontOptions(11.f)));addAndMakeVisible(phoneInfo);
  for(int i=0;i<5;++i){auto& parent=i==0?static_cast<Component&>(*this):static_cast<Component&>(rack);parent.addAndMakeVisible(src[i]);fillSources(src[i],i);src[i].onChange=[this,i]{if(src[i].getSelectedId()){p.source[i].store(src[i].getSelectedId()-2);p.clearSolo();}};button(tb[i],"TB",[this,i]{p.tbTo[i].store(!p.tbTo[i].load());},i>0,"round");}
  for(int i=0;i<6;++i){auto& s=level[i];s.setRange(-80,0,.1);s.setValue(p.levels[i].load(),dontSendNotification);s.setSliderStyle(i<2?Slider::RotaryHorizontalVerticalDrag:Slider::LinearVertical);s.setTextBoxStyle(Slider::NoTextBox,false,0,0);s.setColour(Slider::rotarySliderFillColourId,i==0?red:Colour(76,139,81));s.setColour(Slider::thumbColourId,red);s.onValueChange=[this,i]{p.levels[i].store(float(level[i].getValue()));};(i<2?static_cast<Component&>(*this):static_cast<Component&>(rack)).addAndMakeVisible(s);button(mute[i],"Mute",[this,i]{p.muted[i].store(!p.muted[i].load());},i>=2,"round");}
  startTimerHz(25);
 }
 ~Mixer()override{stopTimer();p.talk.store(false);scroll.setViewedComponent(nullptr,false);setLookAndFeel(nullptr);}
 void refreshSources(){for(int i=0;i<5;++i)fillSources(src[i],i);}
 void resized()override{
  const int w=getWidth(),h=getHeight(),mainY=h-188,phoneY=mainY-139;
  scroll.setBounds(3,3,w-6,std::max(20,phoneY-6));layoutRack();
  auto row=[&](int y,bool phones){const int cell=(w-12)/6;place(phones?phoneMix:mixListen,{6,y,cell-2,25});place(phones?phoneExt:extListen,{6+cell,y,cell-2,25});for(int i=0;i<4;++i)place(phones?phoneCue[i]:mainCue[i],{6+(i+2)*cell,y,cell-2,25});};
  row(phoneY+25,true);place(mute[1],{6,phoneY+2,45,20});place(tb[0],{8,phoneY+82,45,25});place(level[1],{w/2-40,phoneY+53,80,65});meters[1]={w-53,phoneY+54,44,65};place(src[0],{6,phoneY+119,w-12,19});place(phoneInfo,{},false);
  row(mainY+25,false);place(dim,{8,mainY+54,42,24});place(ref,{8,mainY+80,42,24});place(mute[0],{6,mainY+2,45,20});place(level[0],{w/2-47,mainY+51,94,82});meters[0]={w-64,mainY+53,55,78};
  const int cw=(w-12)/6;for(int i=0;i<4;++i)place(quickMon[i],{6+i*cw,mainY+135,cw-2,23});place(mainInfo,{6+4*cw,mainY+135,cw-2,23});place(presetStep,{6+5*cw,mainY+135,cw-2,23});place(talk,{6,mainY+160,w-12,24});
 }
 void paint(Graphics& g)override{
  g.fillAll(bg);const int w=getWidth(),mainY=getHeight()-188,phoneY=mainY-139;
  auto bar=[&](int y,const String& n,const String& fmt){Rectangle<float> r(5.f,float(y+2),float(w-10),20.f);g.setColour(Colour(91,98,104));g.fillRoundedRectangle(r,3);g.setColour(Colour(142,150,155));g.drawRoundedRectangle(r,3,1);g.setColour(Colours::white);g.setFont(12.f);g.drawText(n,55,y+2,w-65,20,Justification::centredLeft);g.drawText(fmt,10,y+2,w-20,20,Justification::centredRight);};
  bar(phoneY,"Phones","stereo");bar(mainY,"Main",cr::formatNames[cr::monitorFormats[p.monitor.load()]]);
  meter(g,0);meter(g,1);
 }
};

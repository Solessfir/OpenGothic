#include "dialogmenu.h"
#include "safearea.h"
#include "utils/feedback.h"

#include <Tempest/Painter>
#include <Tempest/Log>
#include <Tempest/Application>
#include <Tempest/SystemApi>
#include <algorithm>
#include <cassert>

#include "utils/gthfont.h"
#include "utils/mouseutil.h"
#include "utils/string_frm.h"
#include "world/objects/npc.h"
#include "world/world.h"
#include "gothic.h"
#include "inventorymenu.h"
#include "resources.h"

using namespace Tempest;

bool DialogMenu::Pipe::output(Npc &npc, std::string_view text) {
  return owner.aiOutput(npc,text);
  }

bool DialogMenu::Pipe::outputSvm(Npc &npc, std::string_view text) {
  return owner.aiOutput(npc,text);
  }

bool DialogMenu::Pipe::outputOv(Npc &npc, std::string_view text) {
  return owner.aiOutput(npc,text);
  }

bool DialogMenu::Pipe::printScr(Npc& npc, int time, std::string_view msg, int x, int y, std::string_view font) {
  return owner.aiPrintScr(npc,time,msg,x,y,font);
  }

bool DialogMenu::Pipe::close() {
  return owner.aiClose();
  }

bool DialogMenu::Pipe::isFinished() {
  return !owner.isNpcInDialog(nullptr);
  }

DialogMenu::DialogMenu(InventoryMenu &trade)
  :trade(trade), pipe(*this) {
  tex     = Resources::loadTexture("DLG_CHOICE.TGA");
  ambient = Resources::loadTexture("DLG_AMBIENT.TGA");

  setCursorShape(CursorShape::Hidden);
  setFocusPolicy(NoFocus);

  Gothic::inst().onSettingsChanged.bind(this,&DialogMenu::setupSettings);
  setupSettings();
  }

DialogMenu::~DialogMenu() {
  Gothic::inst().onSettingsChanged.ubind(this,&DialogMenu::setupSettings);
  }

void DialogMenu::setupSettings() {
  dlgAnimation        = Gothic::settingsGetI("GAME","animatedWindows");
  showSubtitles       = Gothic::settingsGetI("GAME","subTitles");
  showSubtitlesPlayer = Gothic::settingsGetI("GAME","subTitlesPlayer");

  const float volume = Gothic::settingsVoiceVolume();
  soundDevice.setGlobalVolume(volume);
  }

void DialogMenu::tick(uint64_t dt) {
  {
  // the choices wait until the characters finish what the script queued (as the original engine does): the scripts of
  // CoM depend on it, the player could finish the petting of the dog before the dog even came
  // only for the games that have the mods of Ikarus and LeGo: the original Gothic 1 and 2 show the choices at once
  const bool mods = pl!=nullptr && pl->world().script().hasDma();
  bool busy = mods && state==State::Active && (!pl->isAiQueueEmpty() || (other && other!=pl && !other->isAiQueueEmpty()));
  if(mods && state==State::Active)
    for(auto g:guests)
      busy = busy || !g->isAiQueueEmpty();
  queueWaitTime   = busy ? queueWaitTime+dt : 0;
  }
  if(prompt.active)
    update();   // the cursor of the text blinks

  if(pl!=nullptr) {
    const auto* entry = isChoiceMenuActive() && !prompt.active && dlgSel<choice.size() ? &choice[dlgSel] : nullptr;
    const bool subChoice = entry!=nullptr && entry->isSubChoice;
    pl->world().script().dmaDialogChoice(entry,subChoice,int(dlgSel));
    }

  if(state==State::PreStart) {
    except.clear();
    dlgTrade=false;
    trade.close();
    onStart(*this->pl,*this->other);
    return;
    }

  if(remPrint>0 || choiceAnimTime>0 || current.time>0 || pscreen.size()>0)
    update();

  if(remPrint<dt) {
    for(size_t i=1;i<MAX_PRINT;++i)
      printMsg[i-1u]=printMsg[i];
    printMsg[MAX_PRINT-1]=PScreen();
    remPrint=1500;
    } else {
    remPrint-=dt;
    }

#if !defined(__MOBILE_PLATFORM__)
  const auto cursor = (isChoiceMenuActive() && MouseUtil::isPointerEnabled()) ? CursorShape::Custom : CursorShape::Hidden;
  if(cursorShape()!=cursor)
    setCursorShape(cursor);
#endif

  if(isChoiceMenuActive()) {
    if(choiceAnimTime+dt>ANIM_TIME)
      choiceAnimTime = ANIM_TIME; else
      choiceAnimTime+=dt;
    } else {
    if(choiceAnimTime<dt)
      choiceAnimTime = 0; else
      choiceAnimTime-=dt;
    }

  if(current.time<=dt){
    current.time = 0;
    if(dlgTrade && !haveToWaitOutput()) {
      startTrade();
      }
    else if(choice.size()==0 && state!=State::Idle && !haveToWaitOutput() && !haveToWaitQueues()) {
      close();
      }
    } else {
    current.time-=dt;
    }

  for(size_t i=0;i<pscreen.size();){
    auto& p=pscreen[i];
    if(p.time<dt){
      pscreen.erase(pscreen.begin()+int(i));
      } else {
      p.time-=dt;
      ++i;
      }
    }

  // update();
  }

// Size settings for the spoken lines and the dialogue choices: 1 to 2 times the interface scale
static float subtitleScale() {
  return 1.f+std::clamp(Gothic::settingsGetF("GAME","subtitleScale"),0.f,1.f);
  }

static float choiceScale() {
  return 1.f+std::clamp(Gothic::settingsGetF("GAME","dialogueScale"),0.f,1.f);
  }

void DialogMenu::drawTextMultiline(Painter &p, int x, int y, int w, int h, std::string_view txt, bool isPl) {
  auto sz = processTextMultiline(nullptr,0,0,w,h,txt,isPl);
  y+=std::max(0, (h-sz.h)/2);
  processTextMultiline(&p,x,y,w,h,txt,isPl);
  }

Size DialogMenu::processTextMultiline(Painter* p, int x, int y, int w, int h, std::string_view txt, bool /*isPl*/) {
  const float scale = Gothic::interfaceScale(this)*subtitleScale();
  const int   pdd   = int(10*scale);

  auto fnt = Resources::font(scale);
  Size ret = {0,0};
  if(!subtitleName.empty()) {
    y += fnt.pixelSize();
    // in a trialog the name is the name of the one who speaks
    auto sz   = fnt.textSize(w,subtitleName);
    if(p!=nullptr)
      fnt.drawText(*p,x+(w-sz.w)/2,y,subtitleName);
    h     -= int(sz.h);
    ret.w  = std::max(ret.w,sz.w);
    ret.h += sz.h;
    }

  const auto c = subtitleColor;
  fnt = Resources::font(scale).tinted(Color(float((c>>16)&255)/255.f,float((c>>8)&255)/255.f,
                                          float(c&255)/255.f,float(c>>24)/255.f));

  y     += fnt.pixelSize();
  ret.h += fnt.pixelSize();
  if(p!=nullptr) {
    fnt.drawText(*p,x+pdd, y,
                 w-2*pdd, h, txt, Tempest::AlignHCenter);
    }
  auto sz = fnt.textSize(w,txt);
  ret.w  = std::max(ret.w,sz.w);
  ret.h += sz.h;

  return ret;
  }

void DialogMenu::clear() {
  for(auto& i:printMsg)
    i=PScreen();
  pscreen.clear();
  }

void DialogMenu::onWorldChanged() {
  close();
  clear();
  }

bool DialogMenu::isMobsiDialog() const {
  return pl!=nullptr && other==pl && pl->interactive()!=nullptr;
  }

void DialogMenu::dialogCamera(Camera& camera) {
  if(pl && other){
    // in a trialog the camera follows who speaks
    Npc* partner = other;
    if(speaker!=nullptr && speaker!=pl && std::find(guests.begin(),guests.end(),speaker)!=guests.end())
      partner = speaker;
    auto p0 = pl     ->cameraBone();
    auto p1 = partner->cameraBone();
    camera.setTarget((p0+p1)*0.5f + Vec3(0,50,0));
    p0 -= p1;

    if(pl==other) {
      // float a = pl->rotation();
      // camera.setSpin(PointF(0,a));
      } else {
      float l = p0.length();
      float a = 0;
      if(curentIsPl) {
        a = other->rotation()-45;
        } else {
        a = pl->rotation()+45;
        }

      camera.setDialogDistance(l);
      camera.setSpin(PointF(0,a));
      }
    }
  }

void DialogMenu::openPipe(Npc &player, Npc &npc, AiOuputPipe *&out) {
  out    = &pipe;
  pl     = &player;
  other  = &npc;
  state  = State::PreStart;
  }

void DialogMenu::addGuest(Npc& guest) {
  if(state==State::Idle || &guest==pl || &guest==other)
    return;
  if(std::find(guests.begin(),guests.end(),&guest)==guests.end())
    guests.push_back(&guest);
  guest.setOutputPipe(&pipe);
  }

bool DialogMenu::isNpcInDialog(const Npc* npc) const {
  if(state==State::Idle)
    return false;
  return npc==pl || npc==other || npc==nullptr || std::find(guests.begin(),guests.end(),npc)!=guests.end();
  }

/// the gestures of the hands of everyone in the dialog, except one who is about to speak
void DialogMenu::stopGestures(Npc* except) {
  if(pl!=nullptr && pl!=except)
    pl->stopDlgAnim();
  if(other!=nullptr && other!=except)
    other->stopDlgAnim();
  for(auto g:guests)
    if(g!=except)
      g->stopDlgAnim();
  }

bool DialogMenu::aiOutput(Npc &npc, std::string_view msg) {
  const bool guest = std::find(guests.begin(),guests.end(),&npc)!=guests.end();
  if(&npc!=pl && &npc!=other && !guest){
    Log::e("unexpected aiOutput call: ",msg.data());
    return true;
    }

  if(current.time>0)
    return false;

  auto game = Gothic::inst().gameSession();
  if(game==nullptr)
    return false;

  auto msgSound = game->messageSound(msg);
  if(msgSound==nullptr)
    return false;

  if(pl==&npc) {
    if(other!=nullptr)
      other->stopDlgAnim();
    } else {
    if(pl!=nullptr)
      pl->stopDlgAnim();
    }
  stopGestures(&npc);   // those who spoke before him: a trialog has more than two characters

  currentSnd      = soundDevice.load(*msgSound);
  current.txt     = game->messageByName(msg);
  current.msgTime = game->messageTime(msg);
  current.time    = current.msgTime + (dlgAnimation ? ANIM_TIME * 2 : 0);
  curentIsPl      = (pl == &npc);
  speaker         = &npc;

  currentSnd.play();
  npc.setAiOutputBarrier(current.msgTime, false);
  npc.startFaceAnim("VISEME", 1, current.msgTime);
  update();
  return true;
  }

bool DialogMenu::aiPrintScr(Npc& npc, int time, std::string_view msg, int x, int y, std::string_view font) {
  if(current.time>0)
    return false;
  auto& f = Resources::font(font, Resources::FontType::Normal, 1.0);
  Gothic::inst().onPrintScreen(msg,x,y,time,f);
  return true;
  }

bool DialogMenu::aiClose() {
  if(current.time>0 || (pl!=nullptr && pl->world().script().dmaTrialogFinishPending())) {
    return false;
    }

  choice.clear();
  close();
  state=State::Idle;
  update();
  return true;
  }

bool DialogMenu::isActive() const {
  return (state!=State::Idle) || current.time>0;
  }

bool DialogMenu::hasContent() const {
  return (current.time>0 || choice.size()>0);
  }

bool DialogMenu::onStart(Npc &p, Npc &ot, bool important) {
  choice         = ot.dialogChoices(p,except,important || state==State::PreStart);
  state          = State::Active;
  depth          = 0;
  curentIsPl     = true;
  choiceAnimTime = 0;

  if(choice.size()>0 && choice[0].title.size()==0){
    // important dialog
    onEntry(choice[0]);
    }

  dlgSel=0;
  update();
  return true;
  }

void DialogMenu::printScreen(std::string_view msg, int x, int y, int time, const GthFont &font) {
  if(x>=0 && y>=0) {
    for(auto& sc:pscreen) {
      if(sc.x==x && sc.y==y) {
        sc.txt  = msg;
        sc.font = &font;
        sc.time = uint32_t(time*1000);
        return;
        }
      }
    }
  PScreen e;
  e.txt  = msg;
  e.font = &font;
  e.time = uint32_t(time*1000);
  e.x    = x;
  e.y    = y;
  pscreen.emplace_back(std::move(e));
  update();
  }

void DialogMenu::drawMsg(Tempest::Painter& p, int offsetY) {
  for(size_t i=0;i<MAX_PRINT;++i){
    auto& sc  = printMsg[i];
    if(sc.font==nullptr)
      continue;

    auto& fnt = *sc.font;
    auto  sz  = fnt.textSize(sc.txt);
    int   x   = SafeArea::center(w(),sz.w,margins().left,margins().right);
    fnt.drawText(p, x, offsetY + int(i*2+1)*sz.h, sc.txt);
    }
  }

void DialogMenu::print(std::string_view msg) {
  if(msg.empty())
    return;

  const float scale = Gothic::interfaceScale(this);
  for(size_t i=1;i<MAX_PRINT;++i)
    printMsg[i-1u]=printMsg[i];

  remPrint=1500;
  PScreen& e=printMsg[MAX_PRINT-1];
  e.txt  = msg;
  e.font = &Resources::font(scale);
  e.time = remPrint;
  e.x    = -1;
  e.y    = -1;
  update();
  }

void DialogMenu::onDoneText() {
  choice = Gothic::inst().updateDialog(selected,*pl,*other);
  dlgSel = 0;
  if(choice.size()==0){
    if(depth>0) {
      // Important infos run one after another before the choices: otherwise the next valid one stays pending
      // and the character starts the same talk again. One that ends the talk leaves the next for the next talk.
      onStart(*pl,*other,selected.title.empty() && !selectedStops);
      } else if(!haveToWaitQueues()) {
      close();
      }
    }
  }

void DialogMenu::close() {
  auto prevPl  = pl;
  auto prevNpc = other;

  if(pl!=nullptr)
    pl->world().script().dmaDialogChoice(nullptr,false,-1);

  if(pl!=nullptr) {
    // the guests of a trialog go back to the speech that is not a dialog
    for(auto g:guests)
      if(g->haveOutputPipe(&pipe))
        g->setOutputPipe(pl->world().script().openAiOuput());
    }
  guests.clear();
  speaker = nullptr;

  pl=nullptr;
  other=nullptr;
  depth=0;
  dlgTrade=false;
  prompt = Prompt();
  current.time=0;
  choice.clear();
  state=State::Idle;
  currentSnd = SoundEffect();
  update();

  if(prevPl!=nullptr && prevPl==prevNpc){
    auto i = prevPl->interactive();
    if(i!=nullptr)
      prevPl->setInteraction(nullptr);
    }
  if(prevPl){
    prevPl->stopDlgAnim();
    }
  if(prevNpc && prevNpc!=prevPl){
    prevNpc->stopDlgAnim();
    }
  }

bool DialogMenu::haveToWaitOutput() const {
  if(pl && pl->haveOutput()){
    return true;
    }
  if(other && other->haveOutput()){
    return true;
    }
  for(auto g:guests)
    if(g->haveOutput())
      return true;
  return false;
  }

/// the limit is for a queue that never ends, so that the dialog is never stuck
bool DialogMenu::haveToWaitQueues() const {
  // _TRIA_Finish is queued on the hero. Closing an empty choice list before
  // it executes ends ZS_TALK early, even when the NPC queues are synchronized.
  if(pl!=nullptr && pl->world().script().dmaTrialogFinishPending())
    return true;
  if(queueWaitTime==0 || queueWaitTime>QUEUE_WAIT_MAX)
    return false;
  return true;
  }

bool DialogMenu::haveToShowSubtitles(bool isPl) const {
  return showSubtitles && (showSubtitlesPlayer || !isPl);
  }

void DialogMenu::startTrade() {
  if(pl!=nullptr && other!=nullptr)
    trade.trade(*pl,*other);
  dlgTrade=false;
  }

void DialogMenu::stopSounds() {
  // RemoveAllActiveSounds stops voices too, without advancing the phrase or AI.
  currentSnd = SoundEffect();
  }

void DialogMenu::skipPhrase() {
  if(current.time>0) {
    Feedback::play(Feedback::Effect::Navigate);
    if(pl!=nullptr)
      pl->setAiOutputBarrier(0,false);
    if(other!=nullptr)
      other->setAiOutputBarrier(0,false);
    // the speaker of a trialog can be a guest: his next line waits for the barrier of the line that is skipped, and the gestures of the
    // hands end with the line, as in the original
    for(auto g:guests)
      g->setAiOutputBarrier(0,false);
    if(speaker!=nullptr)
      speaker->setAiOutputBarrier(0,false);
    stopGestures(nullptr);
    // Skipping dismisses the voice as well as the subtitle, including trialogs
    // with a scripted camera. Retaining it here overlapped consecutive speakers.
    currentSnd = SoundEffect();
    current.time = 1;
    }
  }

void DialogMenu::onEntry(const GameScript::DlgChoice &e) {
  if(pl && other && e.isInput) {
    openPrompt(e);
    return;
    }
  if(pl && other) {
    pl->world().script().dmaDialogChoice(nullptr,false,-1);
    selected = e;
    depth    = 1;
    dlgTrade = e.isTrade;
    except.push_back(e.scriptFn);
    auto&          script = pl->world().script();
    const uint32_t stops  = script.stopInfosCount();
    Gothic::inst().dialogExec(e,*pl,*other);
    selectedStops = script.stopInfosCount()!=stops;

    onDoneText();
    }
  }

void DialogMenu::paintEvent(Tempest::PaintEvent &e) {
  const float scale = Gothic::interfaceScale(this);
  const auto  area  = clientRect();

  Painter p(e);
  const uint64_t da = dlgAnimation ? ANIM_TIME : 0;
  const int      dw = std::min(area.w,int(600*scale*subtitleScale()));
  const int      dh = int(100*scale*subtitleScale());
  const int      dx = SafeArea::center(w(),dw,margins().left,margins().right);
  const int      dy = std::max(20,margins().top);

  if(current.time>0 && trade.isOpen()==InventoryMenu::State::Closed && haveToShowSubtitles(curentIsPl)) {
    subtitleName.clear();
    if(!curentIsPl && other!=nullptr)
      subtitleName = (speaker!=nullptr && speaker!=pl) ? speaker->displayName() : other->displayName();
    subtitleColor = curentIsPl ? 0xFFFFFFFFu : 0xFFFFFF1Au;
    bool bottom = false;
    if(auto* world = Gothic::inst().world())
      world->script().dmaDialogMessage(subtitleName,subtitleColor,bottom,curentIsPl);
    const int subtitleY = bottom ? std::max(dy,h()-dh-std::max(20,margins().bottom)) : dy;
    if(ambient!=nullptr) {
      int dlgW = dw;
      int dlgH = dh;

      if(current.time>current.msgTime+da) {
        float k = 1.f-float(current.time-current.msgTime-da)/float(da);
        dlgW = int(float(dlgW)*k);
        dlgH = int(float(dlgH)*k);
        }
      else if(current.time<da) {
        float k = float(current.time)/float(da);
        dlgW = int(float(dlgW)*k);
        dlgH = int(float(dlgH)*k);
        }

      p.setBrush(*ambient);
      p.drawRect(dx+(dw-dlgW)/2, subtitleY+(dh-dlgH)/2, dlgW, dlgH,
                 0,0,ambient->w(),ambient->h());
      }

    if(current.time>da && current.time<current.msgTime+da)
      drawTextMultiline(p,dx,subtitleY,dw,dh,current.txt,curentIsPl);
    }

  if(prompt.active)
    paintPrompt(p); else
    paintChoice(e);

  for(size_t i=0;i<pscreen.size();++i){
    auto& sc   = pscreen[i];
    auto  fnt  = *sc.font;
    fnt.setScale(Gothic::interfaceScale(this));

    auto  sz   = fnt.textSize(sc.txt);

    int x = sc.x;
    int y = sc.y;
    if(x<0){
      x = SafeArea::center(w(),sz.w,margins().left,margins().right);
      } else {
      x = area.x+(area.w*x)/100;
      }
    if(y<0){
      const int baseline = fnt.pixelSize();
      y = SafeArea::position((h()-sz.h)/2-baseline,sz.h,margins().top,h()-margins().bottom)+baseline;
      } else {
      y = area.y+((area.h-sz.h)*y)/100+sz.h;
      }
    fnt.drawText(p, x, y, sc.txt);
    }
  }

void DialogMenu::paintChoice(PaintEvent &e) {
  if(choice.size()==0)
    return;

  const float scale    = Gothic::interfaceScale(this)*choiceScale();
  const auto  area     = clientRect();
  const int   padd     = int(20*scale);
  const int   dw       = std::min(area.w,int(600*scale));
  const bool  isActive = isChoiceMenuActive();

  int  dh = padd*2;
  for(size_t i=0;i<choice.size();++i){
    auto fnt = Resources::dialogFont(scale);
    Size choiceTextSize = fnt.textSize(dw-padd, choiceTitle(i));
    dh += choiceTextSize.h;
    }

  const int  x        = SafeArea::center(w(),dw,margins().left,margins().right);
  const int  y        = h()-dh-std::max(int(20*scale),margins().bottom);

  if(tex!=nullptr && (choiceAnimTime>0 || isActive)) {
    float k    = dlgAnimation ? (float(choiceAnimTime)/float(ANIM_TIME)) : 1.f;
    int   dlgW = int(float(dw)*k);
    int   dlgH = int(float(dh)*k);

    Painter p(e);
    p.setBrush(*tex);
    p.drawRect(x+(dw-dlgW)/2,y+(dh-dlgH)/2,dlgW,dlgH,
               0,0,tex->w(),tex->h());
    }

  if(choiceAnimTime<ANIM_TIME && dlgAnimation)
    return;

  if(!isChoiceMenuActive())
    return;

  int textHeightOffset = padd;
  Painter p(e);
  for(size_t i=0;i<choice.size();++i){
    GthFont fnt;
    if(i==dlgSel)
      fnt = Resources::font(Resources::FontType::Hi, scale); else
      fnt = Resources::dialogFont(scale);

    const std::string title = choiceTitle(i);
    Size choiceTextSize = fnt.textSize(dw-padd, title);
    fnt.drawText(p,x+padd,y+padd+textHeightOffset,dw-padd,0,title,AlignLeft);
    textHeightOffset += choiceTextSize.h;
    }
  }

/// The keys 1-9 pick a choice on the keyboard, so the choices show their numbers there
std::string DialogMenu::choiceTitle(size_t i) const {
#if !defined(__MOBILE_PLATFORM__)
  if(i<9 && MouseUtil::isPointerEnabled())
    return std::to_string(i+1)+". "+choice[i].title;
#endif
  return choice[i].title;
  }

bool DialogMenu::isChoiceMenuActive() const {
  return choice.size()!=0 && current.time==0 && !haveToWaitOutput() && !haveToWaitQueues() && trade.isOpen()==InventoryMenu::State::Closed;
  }

void DialogMenu::onSelect() {
  if(prompt.active)
    return;
  if(!isChoiceMenuActive()) {
    return;
    }

  if(dlgSel<choice.size()) {
    Feedback::play(Feedback::Effect::Confirm);
    onEntry(choice[dlgSel]);
    choiceAnimTime = dlgAnimation ? ANIM_TIME : 0;
    }
  }

void DialogMenu::mouseDownEvent(MouseEvent &event) {
  if(state==State::Idle || trade.isOpen()!=InventoryMenu::State::Closed){
    event.ignore();
    return;
    }

  if(event.button==MouseEvent::ButtonLeft) {
#if !defined(__MOBILE_PLATFORM__)
    // Clicking beside the choices must not pick the highlighted one.
    if(isChoiceMenuActive() && MouseUtil::isPointerEnabled()) {
      const size_t id = choiceAt(event.pos());
      if(id>=choice.size())
        return;
      dlgSel = id;
      }
#endif
    onSelect();
    }
  if(event.button==MouseEvent::ButtonRight) {
    skipPhrase();
    }
  }

void DialogMenu::mouseMoveEvent(MouseEvent& event) {
  // Accept moves during a dialog, so the game does not turn them into mouse look.
  if(state==State::Idle || trade.isOpen()!=InventoryMenu::State::Closed) {
    event.ignore();
    return;
    }
#if !defined(__MOBILE_PLATFORM__)
  if(!MouseUtil::isPointerEnabled()) {
    event.ignore();
    return;
    }
#endif
  if(!isChoiceMenuActive())
    return;
  const size_t id = choiceAt(event.pos());
  if(id<choice.size() && id!=dlgSel) {
    dlgSel = id;
    Feedback::play(Feedback::Effect::Navigate);
    update();
    }
  }

bool DialogMenu::tapChoice(Point pos) {
  // The player hid the keyboard while a text is asked for: a tap brings it back
  if(prompt.active && state!=State::Idle) {
    SystemApi::showSoftInput("");
    return true;
    }
  if(state==State::Idle || trade.isOpen()!=InventoryMenu::State::Closed || !isChoiceMenuActive())
    return false;
  const size_t id = choiceAt(pos);
  if(id>=choice.size())
    return false;
  dlgSel = id;
  onSelect();
  return true;
  }

size_t DialogMenu::choiceAt(Point pos) const {
  // Same layout as paintChoice.
  const float scale = Gothic::interfaceScale(this)*choiceScale();
  const int   padd  = int(20*scale);
  const int   dw    = std::min(w(),int(600*scale));
  const auto  fnt   = Resources::dialogFont(scale);

  int dh = padd*2;
  for(size_t i=0; i<choice.size(); ++i)
    dh += fnt.textSize(dw-padd, choiceTitle(i)).h;

  const int x = (w()-dw)/2;
  if(pos.x<x || pos.x>=x+dw)
    return size_t(-1);

  // Text is drawn from its baseline, one font height below the line top.
  int top = h()-dh-int(20*scale)+padd*2-fnt.pixelSize();
  for(size_t i=0; i<choice.size(); ++i) {
    const int lineH = fnt.textSize(dw-padd, choiceTitle(i)).h;
    if(pos.y>=top && pos.y<top+lineH)
      return i;
    top += lineH;
    }
  return size_t(-1);
  }

void DialogMenu::mouseWheelEvent(MouseEvent &e) {
  if(state==State::Idle || trade.isOpen()!=InventoryMenu::State::Closed){
    e.ignore();
    return;
    }

  const auto previous=dlgSel;
  if(e.delta>0)
    dlgSel--;
  if(e.delta<0)
    dlgSel++;
  dlgSel = (dlgSel+choice.size())%std::max<size_t>(choice.size(),1);
  if(dlgSel!=previous && isChoiceMenuActive())
    Feedback::play(Feedback::Effect::Navigate);
  update();
  }

void DialogMenu::keyDownEvent(KeyEvent &e) {
  if(state==State::Idle || trade.isOpen()!=InventoryMenu::State::Closed){
    e.ignore();
    return;
    }

  if(prompt.active) {
    promptKey(e);
    return;
    }

  if(e.key==Event::K_Return){
    onSelect();
    return;
    }
  if(e.key>=Event::K_1 && e.key<=Event::K_9) {
    const size_t id = size_t(e.key-Event::K_1);
    if(isChoiceMenuActive() && id<choice.size()) {
      dlgSel = id;
      onSelect();
      }
    return;
    }
  if(e.key==Event::K_W || e.key==Event::K_S || e.key==Event::K_Up || e.key==Event::K_Down || e.key==Event::K_ESCAPE){
    const auto previous=dlgSel;
    if(e.key==Event::K_W || e.key==Event::K_Up){
      dlgSel--;
      }
    if(e.key==Event::K_S || e.key==Event::K_Down){
      dlgSel++;
      }
    if(e.key==Event::K_ESCAPE){
      skipPhrase();
      }
    dlgSel = (dlgSel+choice.size())%std::max<size_t>(choice.size(),1);
    if(dlgSel!=previous && isChoiceMenuActive())
      Feedback::play(Feedback::Effect::Navigate);
    update();
    return;
    }
  e.ignore();
  }

void DialogMenu::keyRepeatEvent(KeyEvent& event) {
  if(prompt.active && state!=State::Idle) {
    promptKey(event);
    return;
    }
  event.ignore();
  }

/// A choice that is an answer to type (CoM names the dog and the wine this way): the text goes to the scripts
void DialogMenu::openPrompt(const GameScript::DlgChoice& e) {
  prompt.active          = true;
  prompt.text.clear();
  prompt.choice          = e;
  Log::d("DialogMenu: text prompt '",e.title,"' is open");
  // Phones have no keys without the keyboard of the screen
  SystemApi::showSoftInput("");
  update();
  }

void DialogMenu::promptKey(KeyEvent& e) {
  e.accept();
  Log::d("DialogMenu: prompt key ",int(e.key)," code ",e.code,
         " modifiers ",int(e.modifier)," length ",prompt.text.size());
  if(e.key==Event::K_ESCAPE) {
    promptDone(false);
    return;
    }
  if(e.key==Event::K_Return) {
    if(!prompt.text.empty())
      promptDone(true);
    return;
    }
  if(e.key==Event::K_Back) {
    if(!prompt.text.empty())
      prompt.text.pop_back();
    update();
    return;
    }

  // the characters (the touch keyboard sends them as the key code, they are lower case)
  uint32_t c = e.code;
  if(e.modifier&Event::M_Ctrl)
    return;
  const bool capital = (e.modifier&Event::M_Shift) || prompt.text.empty() || prompt.text.back()==' ';   // names start with a capital
  if(c>126) {
    // the Polish letters: the scripts and the fonts of the mods use the code page 1250 (the lower case, the upper case)
    static const struct { uint32_t uni; uint8_t lower, upper; } pl[] = {
      {0x105,0xB9,0xA5}, {0x107,0xE6,0xC6}, {0x119,0xEA,0xCA}, {0x142,0xB3,0xA3}, {0x144,0xF1,0xD1},
      {0x0F3,0xF3,0xD3}, {0x15B,0x9C,0x8C}, {0x17A,0x9F,0x8F}, {0x17C,0xBF,0xAF},
      {0x104,0xB9,0xA5}, {0x106,0xE6,0xC6}, {0x118,0xEA,0xCA}, {0x141,0xB3,0xA3}, {0x143,0xF1,0xD1},
      {0x0D3,0xF3,0xD3}, {0x15A,0x9C,0x8C}, {0x179,0x9F,0x8F}, {0x17B,0xBF,0xAF},
      };
    uint32_t mapped = 0;
    for(auto& i:pl)
      if(i.uni==c) {
        // an upper case letter of the keyboard (the entries after the first nine) or the start of the name
        const bool upperKey = (&i-pl)>=9;
        mapped = (upperKey || capital) ? i.upper : i.lower;
        break;
        }
    if(mapped==0)
      return;
    c = mapped;
    } else {
    if(c<32)
      return;
    if((e.modifier&Event::M_Shift) && c>='a' && c<='z')
      c -= 'a'-'A';
    else if(c>='a' && c<='z' && (prompt.text.empty() || prompt.text.back()==' '))
      c -= 'a'-'A';
    }
  if(prompt.text.size()<24) {
    prompt.text.push_back(char(c));
    update();
    }
  }

void DialogMenu::promptDone(bool ok) {
  prompt.active = false;
  SystemApi::hideSoftInput();
  update();
  if(!ok || pl==nullptr)
    return;

  auto choice    = prompt.choice;
  choice.isInput = false;
  pl->world().script().setDialogAnswer(prompt.text);
  onEntry(choice);
  }

void DialogMenu::paintPrompt(Painter& p) {
  const float scale = Gothic::interfaceScale(this);
  const int   dw    = std::min(w(),int(520*scale));
  const int   dh    = int(120*scale);
  const int   padd  = int(16*scale);
  const int   x     = (w()-dw)/2;
#if defined(__MOBILE_PLATFORM__)
  const int   y     = int(float(h())*0.12f);   // the keyboard of the screen is on the bottom
#else
  const int   y     = h()-dh-int(40*scale);
#endif

  p.setBrush(Brush(Color(0.86f,0.68f,0.30f,0.95f)));
  p.drawRect(x,y,dw,dh);
  p.setBrush(Brush(Color(0.02f,0.025f,0.035f,0.90f)));
  p.drawRect(x+2,y+2,dw-4,dh-4);

  GthFont hi  = Resources::font(Resources::FontType::Hi,scale);
  GthFont fnt = Resources::dialogFont(scale);
  hi.drawText(p,x+padd,y+padd+hi.pixelSize(),dw-2*padd,0,prompt.choice.title,AlignLeft);

  const bool        caret = (Application::tickCount()/500)%2==0;
  const std::string line  = prompt.text + (caret ? "_" : " ");
  fnt.drawText(p,x+padd,y+dh-padd,dw-2*padd,0,line,AlignLeft);
  }

void DialogMenu::keyUpEvent(KeyEvent &event) {
  if(state==State::Idle && current.time>0){
    event.ignore();
    return;
    }
  }

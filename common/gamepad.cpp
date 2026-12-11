#include "mainwindow.h"
#include "utils/feedback.h"
#include "gothic.h"
#include "utils/cameramath.h"
#include "utils/gthfont.h"
#include "world/objects/npc.h"
#include "world/objects/interactive.h"
#include "world/objects/item.h"
#include "game/quickslots.h"
#include "utils/mouseutil.h"
#include <Tempest/Application>
#include <cctype>
#include <cmath>

using namespace Tempest;
using PadAction=GamepadBindings::Action;
using Context=GamepadBindings::Context;
using Phase=GamepadBindings::Phase;

#if defined(OPENGOTHIC_GAMEPAD)
// Gamepad.ini uses Xbox names; a Sony pad has symbols the game fonts cannot draw, so they are spelled out
static std::string playStationNames(std::string_view keys) {
  static constexpr std::pair<std::string_view,std::string_view> names[] = {
    {"A","Cross"}, {"B","Circle"}, {"X","Square"}, {"Y","Triangle"}, {"LB","L1"}, {"RB","R1"},
    {"LT","L2"}, {"RT","R2"}, {"Menu","Options"}, {"View","Share"}, {"Start","Options"}, {"Select","Share"},
    };
  std::string out;
  size_t at=0;
  while(at<keys.size()) {
    size_t end=at;
    while(end<keys.size() && std::isalnum(static_cast<unsigned char>(keys[end])))
      ++end;
    if(end==at) {
      out+=keys[at++];
      continue;
      }
    std::string_view token=keys.substr(at,end-at);
    for(auto& [from,to]:names)
      if(token==from) {
        token=to;
        break;
        }
    out+=token;
    at=end;
    }
  return out;
  }

static std::string wheelPageHint(const GamepadBindings& bindings, bool playStation) {
  const auto pages=bindings.hint(PadAction::PreviousPage,Context::EquipmentWheel)+" / "+
                   bindings.hint(PadAction::NextPage,Context::EquipmentWheel);
  return (playStation ? playStationNames(pages) : pages)+": pages";
  }
#endif

void MainWindow::updateControllerOverlay() {
#if defined(OPENGOTHIC_GAMEPAD)
  const auto context=controllerContext();
  const bool enabled=controllerConnected && Gothic::settingsGetI("DEBUG","gamepadControls")!=0 &&
                     !video.isActive() && Gothic::inst().checkLoading()==Gothic::LoadState::Idle;
  const int key=enabled ? (int(context)*2+int(player.isClassicCombat()))*2+int(controllerPlayStation) : -1;
  if(key==controllerOverlayContext) return;
  controllerOverlayContext=key;
  for(auto& group:controllerOverlayGroups) group.lines.clear();
  if(enabled) {
    constexpr const char* names[]={"Default","Classic combat","Modern combat","Bow / magic","Menus","Inventory","Radial wheel","Interaction"};
    controllerOverlayTitle=std::string("CONTROLS / ")+names[size_t(context)];
    const bool navigation=context==Context::UI || context==Context::Inventory || context==Context::EquipmentWheel;
    const char* titles[]={navigation ? "NAVIGATION" : "MOVEMENT","ACTIONS","SHORTCUTS","QUICK SLOTS","SPELL SLOTS"};
    for(size_t i=0;i<controllerOverlayGroups.size();++i) controllerOverlayGroups[i].title=titles[i];
    auto& movement=controllerOverlayGroups[size_t(GamepadBindings::HintGroup::Movement)].lines;
    const auto& options=controllerBindings.options;
    if(context==Context::EquipmentWheel)
      movement={"Either stick: Select","Release held button: Apply"};
    else if(context!=Context::UI && context!=Context::Inventory && context!=Context::Interaction) {
      movement.push_back(std::string(options.swapMovement ? "RS" : "LS")+": Move / turn (light input walks)");
      movement.push_back(std::string(options.swapCamera ? "LS" : "RS")+": Look / change locked target");
      }
    for(const auto& hint:controllerBindings.hints(context)) {
      auto keys=controllerPlayStation ? playStationNames(hint.keys) : hint.keys;
      auto replace=[&](std::string_view from,std::string_view to) {
        size_t at=0;
        while((at=keys.find(from,at))!=std::string::npos) {
          keys.replace(at,from.size(),to);
          at+=to.size();
          }
        };
      replace("Hold:","Hold ");
      replace("LeftStick","LS ");
      replace("RightStick","RS ");
      replace("Dpad","D-pad ");
      replace("+"," + ");
      auto label=std::string(hint.label);
      if(hint.action>=PadAction::AssignUp && hint.action<=PadAction::AssignRight) {
        keys="Hold "+keys;
        label=label.substr(0,label.find(" ("));
        }
      controllerOverlayGroups[size_t(hint.group)].lines.push_back(keys+": "+label);
      }
    }
  update();
#endif
  }

void MainWindow::paintControllerOverlay(PaintEvent& event,int top) {
#if defined(OPENGOTHIC_GAMEPAD)
  if(controllerOverlayContext<0) return;
  const auto safe=safeArea();
  const int pad=std::max(12,int(16.f*uiScale()));
  // Let long bindings wrap instead of shrinking the whole guide to fit one line.
  const int columnWidth=std::max(1,(safe.w-2*pad)*42/100);
  constexpr int columns[]={0,1,0,1,1};
  float scale=1.4f*std::min(std::max(uiScale(),1.f),float(h())/720.f);
  auto requiredHeight=[&](float s) {
    const auto& font=Resources::font(s*0.92f);
    const int gap=std::max(4,int(6.f*s));
    int heights[2]={};
    for(size_t i=0;i<controllerOverlayGroups.size();++i) {
      const auto& group=controllerOverlayGroups[i];
      if(group.lines.empty()) continue;
      heights[columns[i]]+=Resources::font(s).pixelSize()+3*gap;
      for(const auto& text:group.lines)
        heights[columns[i]]+=font.textSize(columnWidth,text).h+gap;
      }
    return std::max(heights[0],heights[1])+Resources::font(s).pixelSize()+2*gap;
    };
  const int available=std::max(1,safe.h-top-3*pad);
  for(int i=0;i<20 && requiredHeight(scale)>available;++i) scale*=0.95f;
  const auto& heading=Resources::font(scale);
  const auto& font=Resources::font(scale*0.92f);
  const int gap=std::max(4,int(6.f*scale));
  const int baseline=safe.y+top+pad+heading.pixelSize();
  Painter painter(event);
  heading.drawTextShadow(painter,safe.x+pad,baseline,safe.w-2*pad,heading.pixelSize(),controllerOverlayTitle);
  int cursor[2]={baseline+heading.pixelSize()+2*gap,baseline+heading.pixelSize()+2*gap};
  for(size_t i=0;i<controllerOverlayGroups.size();++i) {
    const auto& group=controllerOverlayGroups[i];
    if(group.lines.empty()) continue;
    const int column=columns[i];
    const int x=column==0 ? safe.x+pad : safe.x+safe.w-pad-columnWidth;
    int y=cursor[column];
    heading.drawTextShadow(painter,x,y,columnWidth,heading.pixelSize(),group.title);
    painter.setPen(Pen(Color(0.843f,0.761f,0.631f,0.25f),Painter::Alpha,1.f));
    painter.drawLine(x,y+gap,x+columnWidth,y+gap);
    y+=font.pixelSize()+2*gap;
    for(const auto& text:group.lines) {
      const int height=font.textSize(columnWidth,text).h;
      font.drawTextShadow(painter,x,y,columnWidth,height,text);
      y+=height+gap;
      }
    cursor[column]=y+heading.pixelSize()-font.pixelSize();
    }
#else
  (void)event;
  (void)top;
#endif
  }

void MainWindow::applyEquipmentWheel(size_t id) {
  auto pl   = Gothic::inst().player();
  auto item = pl!=nullptr ? pl->getItem(id) : nullptr;
  if(item==nullptr || !QuickSlots::canPin(*item) || QuickSlots::kind(*item)==QuickSlots::Kind::Weapons) {
    player.controllerEquip(id);
    return;
    }
  // Consumables and documents retain their normal scripted use restrictions.
  if(pl->isDown() || pl->isAiBusy() || pl->interactive()!=nullptr || pl->isSwim() || pl->isDive() ||
     pl->weaponState()!=WeaponState::NoWeapon || !pl->canSwitchWeapon())
    return;
  pl->useItem(id);
  }

void MainWindow::controllerQuickSlot(size_t slot,bool toggleDraw) {
  auto pl=Gothic::inst().player();
  if(pl==nullptr || pl->isDown() || pl->isMonster() || pl->isAiBusy() || pl->interactive()!=nullptr ||
     pl->isSwim() || pl->isDive()) return;
  auto item=QuickSlots::resolve(*pl,slot);
  if(item==nullptr || !item->checkCond(*pl)) return;
  const auto category=QuickSlots::kind(*item);
  if(category==QuickSlots::Kind::Weapons || category==QuickSlots::Kind::Magic) {
    player.controllerEquip(item->clsId(),toggleDraw);
    return;
    }
  // Consumables and documents retain their normal scripted use restrictions.
  if(pl->weaponState()!=WeaponState::NoWeapon || !pl->canSwitchWeapon()) return;
  if(category==QuickSlots::Kind::Potions && !Gothic::settingsGetI("GAME","usePotionKeys")) return;
  pl->useItem(item->clsId());
  }

Context MainWindow::controllerContext() const {
  if(video.isActive() || rootMenu.isActive() || chapter.isActive() || document.isActive() || console.isActive()) return Context::UI;
  if(inventory.isWheelOpen()) return Context::EquipmentWheel;
  if(inventory.isOpen()==InventoryMenu::State::LockPicking) return Context::Interaction;
  if(inventory.isActive()) return Context::Inventory;
  if(dialogs.isActive()) return Context::UI;
  auto pl=Gothic::inst().player();
  if(pl==nullptr) return Context::UI;
  if(pl->interactive()!=nullptr) return Context::Interaction;
  if(pl->isSwim() || pl->isDive()) return Context::Gameplay;
  const auto ws=pl->weaponState();
  if(ws==WeaponState::Bow || ws==WeaponState::CBow || ws==WeaponState::Mage) return Context::Ranged;
  if(ws==WeaponState::NoWeapon) return Context::Gameplay;
#if defined(OPENGOTHIC_GAMEPAD)
  if(player.isClassicCombat() && !controllerExploration) return Context::ClassicMelee;
#endif
  return Context::ModernMelee;
  }

void MainWindow::controllerUiKey(Event::KeyType key,bool repeat,bool touchNavigation) {
  Widget* target=nullptr;
  if(video.isActive()) target=&video;
  else if(rootMenu.isActive()) target=&rootMenu;
  else if(chapter.isActive()) target=&chapter;
  else if(document.isActive()) target=&document;
  else if(console.isActive()) target=&console;
  else if(dialogs.isActive()) target=&dialogs;
  if(target==nullptr) return;
  if(target!=&rootMenu && (key==Event::K_Left || key==Event::K_Right)) {
    if(repeat || !touchNavigation) return;
    key=key==Event::K_Left ? Event::K_ESCAPE : Event::K_Return;
    }
  KeyEvent event(key,Event::M_NoModifier,repeat?Event::KeyRepeat:Event::KeyDown);
  // Dispatch only to the active layer. Ignored UI input must never reach gameplay.
  if(target==&rootMenu) {
    if(key==Event::K_Left || key==Event::K_Right) rootMenu.directionalInput(key==Event::K_Right,repeat,touchNavigation);
    else if(repeat) rootMenu.keyRepeatEvent(event); else rootMenu.keyDownEvent(event);
    }
  else if(target==&video) { if(!repeat) video.keyDownEvent(event); }
  else if(target==&chapter) { if(!repeat) chapter.keyDownEvent(event); }
  else if(target==&document) { if(!repeat) document.keyDownEvent(event); }
  else if(target==&dialogs) dialogs.keyDownEvent(event);
  else if(target==&console && key==Event::K_ESCAPE) console.close();
  // Console text input remains owned by the keyboard/IME.
  }

void MainWindow::controllerAction(const GamepadBindings::Event& event) {
#if defined(OPENGOTHIC_GAMEPAD)
  const auto action=event.action;
  const bool pressed=event.phase==Phase::Press;
  const bool repeat=event.phase==Phase::Repeat;
  const bool released=event.phase==Phase::Release || event.phase==Phase::Cancel;
  const auto context=controllerContext();
  if(released) {
    if(action==PadAction::Interact) player.setPickupHeld(false);
    const bool cancel=event.phase==Phase::Cancel;
    if(action==PadAction::AttackForward) player.controllerCombat(0,false,cancel);
    if(action==PadAction::AttackLeft) player.controllerCombat(2,false,cancel);
    if(action==PadAction::AttackRight) player.controllerCombat(3,false,cancel);
    if(action==PadAction::Block) player.controllerCombat(1,false,cancel);
    if(action==PadAction::LookBehind) player.releaseControllerKey(KeyCodec::LookBack,cancel);
    if(action==PadAction::Jump) player.releaseControllerKey(KeyCodec::Jump,cancel);
    if(action==PadAction::Up) player.releaseControllerKey(KeyCodec::Forward,cancel);
    if(action==PadAction::Down || action==PadAction::Back) player.releaseControllerKey(KeyCodec::Back,cancel);
    if(action==PadAction::Accept || action==PadAction::CombatStance)
      player.releaseControllerKey(KeyCodec::ActionGeneric,cancel);
    return;
    }
  if(!pressed && !repeat) return;
  if(context==Context::EquipmentWheel) {
    if(action==PadAction::PreviousPage) inventory.wheelPage(-1);
    if(action==PadAction::NextPage) inventory.wheelPage(1);
    if(action==PadAction::Cancel) { inventory.close(); wheelHeldMask=0; player.clearInput(); }
    return;
    }
  if(context==Context::Inventory) { inventory.controllerAction(int(action),repeat); return; }
  if(context==Context::UI) {
    if(rootMenu.isActive() && !video.isActive()) {
      if(action==PadAction::Accept && pressed && rootMenu.overwriteSelectedSave()) return;
      if(action==PadAction::RenameSave && pressed) { rootMenu.renameSelectedSave(); return; }
      }
    if(action==PadAction::AdjustLeft || action==PadAction::AdjustRight) {
      if(rootMenu.isActive() && !video.isActive())
        rootMenu.adjustValue(action==PadAction::AdjustRight ? 1 : -1);
      return;
      }
    if(action==PadAction::DeleteSave && pressed && rootMenu.isActive() && !video.isActive()) {
      auto accept=controllerBindings.hint(PadAction::Accept,context);
      auto back=controllerBindings.hint(PadAction::Back,context);
      if(controllerPlayStation) {
        accept=playStationNames(accept);
        back=playStationNames(back);
        }
      accept=accept.substr(0,accept.find(" / "));
      back=back.substr(0,back.find(" / "));
      rootMenu.requestDeleteSave(accept+": Delete    "+back+": Cancel");
      return;
      }
    Event::KeyType key=Event::K_NoKey;
    if(action==PadAction::Accept) key=Event::K_Return;
    if(action==PadAction::Back) key=Event::K_ESCAPE;
    if(action==PadAction::Up) key=Event::K_Up;
    if(action==PadAction::Down) key=Event::K_Down;
    if(action==PadAction::Left) key=Event::K_Left;
    if(action==PadAction::Right) key=Event::K_Right;
    if(key!=Event::K_NoKey) controllerUiKey(key,repeat);
    return;
    }
  auto& gothic=Gothic::inst();
  auto pl=gothic.player();
  auto world=gothic.world();
  auto camera=gothic.camera();
  if(pl==nullptr || world==nullptr || gothic.isPause() || world->isCutsceneLock() || (camera && camera->isCutscene())) return;
  auto key=[&](KeyCodec::Action a) { player.onKeyPressed(a,Event::K_NoKey,KeyCodec::Mapping::Secondary); };
  if(context==Context::Interaction) {
    // Each deliberate press turns the lock once; holding a direction must not consume the combination.
    if(repeat && inventory.isOpen()==InventoryMenu::State::LockPicking) return;
    if(action==PadAction::Up) key(KeyCodec::Forward);
    if(action==PadAction::Down || action==PadAction::Back) key(KeyCodec::Back);
    if(action==PadAction::Left) { key(KeyCodec::Left); player.releaseControllerKey(KeyCodec::Left); }
    if(action==PadAction::Right) { key(KeyCodec::Right); player.releaseControllerKey(KeyCodec::Right); }
    if(action==PadAction::Accept) key(KeyCodec::ActionGeneric);
    return;
    }
  if(repeat) return;
  if(action>=PadAction::QuickUp && action<=PadAction::QuickRight) {
    controllerQuickSlot(size_t(action)-size_t(PadAction::QuickUp));
    return;
    }
  if(action>=PadAction::WheelUp && action<=PadAction::WheelRight) {
    const auto slot=size_t(action)-size_t(PadAction::WheelUp);
    if(QuickSlots::kind(slot)==QuickSlots::Kind::Empty) return;
    player.clearInput();
    inventory.openQuickWheel(*pl,slot);
    if(inventory.isWheelOpen()) {
      wheelQuickSlot=slot;
      wheelHeldMask=event.mask;
      inventory.setWheelPageHint(wheelPageHint(controllerBindings,controllerPlayStation));
      }
    return;
    }
  switch(action) {
    case PadAction::Interact:
      player.setPickupHeld(pl->weaponState()==WeaponState::NoWeapon);
      player.controllerInteract(controllerExploration);
      break;
    case PadAction::Back:
      if(world->script().isScriptMapOpen())
        world->script().closeScriptMap(); else
      if(pl->interactive()!=nullptr)
        key(KeyCodec::Back); else
      if(controllerOverlayContext>=0) {
        // The controls guide is a setting; Back turns it off as the system wheel would, when it has nothing else to do
        Gothic::settingsSetI("DEBUG","gamepadControls",0);
        Gothic::flushSettings();
        updateControllerOverlay();
        }
      break;
    case PadAction::Jump: key(KeyCodec::Jump); break;
    case PadAction::Walk: key(KeyCodec::Walk); break;
    case PadAction::Sneak: key(KeyCodec::Sneak); break;
    case PadAction::AutoRun: key(KeyCodec::AutoRun); break;
    case PadAction::FirstPerson: key(KeyCodec::FirstPerson); break;
    case PadAction::LookBehind: key(KeyCodec::LookBack); break;
    case PadAction::DrawSheathe: key(KeyCodec::Weapon); break;
    case PadAction::DrawMelee: key(KeyCodec::WeaponMele); break;
    case PadAction::DrawRanged: key(KeyCodec::WeaponBow); break;
    case PadAction::LockTarget: key(KeyCodec::LockTarget); break;
    case PadAction::CombatStance: key(KeyCodec::ActionGeneric); break;
    case PadAction::AttackForward: player.controllerCombat(0,true,false,controllerBindings.options.holdMs); break;
    case PadAction::AttackLeft: player.controllerCombat(2,true); break;
    case PadAction::AttackRight: player.controllerCombat(3,true); break;
    case PadAction::Block: player.controllerCombat(1,true); break;
    case PadAction::Finish: player.controllerCombat(6,true); break;
    case PadAction::HealthPotion: world->script().playerHotLameHeal(*pl); break;
    case PadAction::ManaPotion: world->script().playerHotLamePotion(*pl); break;
    case PadAction::Map:
      if(world->script().isScriptMapOpen())
        world->script().closeScriptMap(); else
        world->script().playerHotKeyScreenMap(*pl);
      break;
    case PadAction::QuickSave:
      if(gothic.isInGameAndAlive() && Gothic::settingsGetI("GAME","useQuickSaveKeys")) gothic.quickSave();
      break;
    case PadAction::QuickLoad:
      if(Gothic::settingsGetI("GAME","useQuickSaveKeys")) gothic.quickLoad();
      break;
    case PadAction::Inventory: player.clearInput(); inventory.open(*pl); break;
    case PadAction::SystemWheel:
    case PadAction::EquipmentWheel:
    case PadAction::CharacterWheel: {
      if(action==PadAction::CharacterWheel && sceneLocksUi())
        break;
      player.clearInput();
      const auto kind = action==PadAction::SystemWheel ? InventoryMenu::WheelKind::System :
                        (action==PadAction::CharacterWheel ? InventoryMenu::WheelKind::Character : InventoryMenu::WheelKind::Equipment);
      inventory.openWheel(*pl,kind);
      if(inventory.isWheelOpen()) {
        wheelQuickSlot=size_t(-1);
        wheelHeldMask=event.mask;
        if(action==PadAction::EquipmentWheel)
          inventory.setWheelPageHint(wheelPageHint(controllerBindings,controllerPlayStation));
        }
      break;
      }
    case PadAction::Pause:
    case PadAction::CharacterStats:
    case PadAction::Journal: {
      const auto act=action==PadAction::Pause?KeyCodec::Escape:(action==PadAction::Journal?KeyCodec::Log:KeyCodec::Status);
      rootMenu.setMenu(action==PadAction::Pause?gothic.menuMain():(action==PadAction::Journal?"MENU_LOG":"MENU_STATUS"),act);
      rootMenu.showVersion(action==PadAction::Pause);
      rootMenu.setPlayer(*pl);
      player.clearInput();
      break;
      }
    default: break;
    }
#else
  (void)event;
#endif
  }

#if defined(OPENGOTHIC_GAMEPAD)
void MainWindow::setControllerInput(bool enabled) {
  if(controllerConnected==enabled) return;
  // Cancel the previous device's held actions and wheel without applying a selection.
#if defined(__MOBILE_PLATFORM__)
  mobileUi.setTouchEnabled(false);
  mobileUi.setTouchEnabled(controllerFocused);
#endif
  if(inventory.isWheelOpen()) inventory.close();
  player.clearInput(true);
#if defined(__MOBILE_PLATFORM__)
  touchHeldAction.reset();
  touchTapRelease.reset();
  touchStrafe.reset();
  touchStrafeReleased=false;
  touchWheelOwned=false;
  touchMovementBlocked=false;
  touchLookIdle=0;
  touchLookSteerIdle=TouchLookSteerHoldMs;
#endif
  if(!enabled) controllerBindings.reset(controllerButtons);
  controllerButtons=0;
  controllerTriggers=0;
  wheelHeldMask=0;
  wheelQuickSlot=size_t(-1);
  wheelStickInput.reset();
  controllerAxesBlocked=false;
  controllerLookIdle=0;
  dMouse=Point();
  controllerConnected=enabled;
  Feedback::setGamepad(enabled);
#if defined(__MOBILE_PLATFORM__)
  // The next touch hands input back to touch and shows the buttons again.
  mobileUi.setButtonsHidden(enabled);
  mobileUi.setDebugOverlay(!enabled && Gothic::settingsGetI("DEBUG","touchControls")!=0);
#else
  // The next mouse movement or key press hands input back and shows the pointer again
  MouseUtil::setGamepadActive(enabled);
  rootMenu.refreshPointer();
#endif
  updateControllerOverlay();
  }
#endif

void MainWindow::tickGamepad() {
#if defined(OPENGOTHIC_GAMEPAD)
  const auto now=Application::tickCount();
  const auto dt=std::min<uint64_t>(50,now-controllerLastPoll);
  controllerLastPoll=now;
  const auto gp=SystemApi::gamepadState();
  auto& options=controllerBindings.options;
  controllerPlayStation=gp.vendorId==0x054c;
#if defined(__MOBILE_PLATFORM__)
  player.setMeleeAssist(options.meleeAssist,options.meleeAssistMaxAngle,options.meleeAssistMaxDistance);
  if(auto world=Gothic::inst().world()) world->setMeleeFocusRangeScale(options.meleeFocusRangeScale);
#endif
  // Track physical presence separately from focus so background disconnections are not lost.
  if(controllerWasPresent && !gp.connected)
    controllerDisconnectPending = Gothic::inst().isInGame() || Gothic::inst().checkLoading()!=Gothic::LoadState::Idle;
  controllerWasPresent = gp.connected && options.enabled;
  const bool available=gp.connected && options.enabled && controllerFocused;
  auto activity=[&](const auto& sample) {
    return controllerActivity.update(available,sample.buttons,sample.leftStickX,sample.leftStickY,
                                     sample.rightStickX,sample.rightStickY,sample.leftTrigger,sample.rightTrigger,
                                     options.deadZone,options.triggerPress,options.triggerRelease);
    };
  bool fresh=false;
  for(const auto& sample:gp.changes) fresh=activity(sample) || fresh;
  fresh=activity(gp) || fresh;
#if !defined(__MOBILE_PLATFORM__)
  // Menus take mouse events before the main window does, so a moving cursor is polled instead
  if(Point cursor; MouseUtil::cursorPosition(cursor.x,cursor.y)) {
    const auto d = cursor-lastMousePos;
    lastMousePos = cursor;
    if(controllerConnected && std::abs(d.x)+std::abs(d.y)>4)
      setControllerInput(false);
    }
#endif
  if(!available) setControllerInput(false);
  else if(fresh && !gp.overflow) setControllerInput(true);
  const bool connected=available && controllerConnected;
#if !defined(__MOBILE_PLATFORM__)
  // Keyboard and mouse keep the vanilla melee focus
  player.setMeleeAssist(connected && options.meleeAssist,options.meleeAssistMaxAngle,options.meleeAssistMaxDistance);
  if(auto world=Gothic::inst().world()) world->setMeleeFocusRangeScale(connected ? options.meleeFocusRangeScale : 1.f);
#endif
  if(!connected) {
    // Remember held controls without dispatching them while touch owns input.
    // A later takeover must not replay an old attack, menu action or inventory drop.
    uint32_t held=gp.buttons;
    if(gp.leftTrigger>options.triggerRelease) held|=1u<<14;
    if(gp.rightTrigger>options.triggerRelease) held|=1u<<15;
    auto directions=[&](float x,float y,int shift) {
      if(y< -0.55f) held|=1u<<shift;
      if(y> 0.55f) held|=1u<<(shift+1);
      if(x< -0.55f) held|=1u<<(shift+2);
      if(x> 0.55f) held|=1u<<(shift+3);
      };
    directions(gp.leftStickX,gp.leftStickY,16);
    directions(gp.rightStickX,gp.rightStickY,20);
    controllerBindings.reset(available ? held : 0);
    }
  Feedback::setGamepad(connected);
#if defined(__MOBILE_PLATFORM__)
  mobileUi.setTouchEnabled(controllerFocused);
  if(touchWheelOwned && (!inventory.isWheelOpen() || Gothic::inst().isPause() ||
     Gothic::inst().checkLoading()!=Gothic::LoadState::Idle || rootMenu.isActive() ||
     dialogs.isActive() || video.isActive() || chapter.isActive() || document.isActive() || console.isActive()))
    mobileUi.cancelWheel();
  const auto touchPlayer = Gothic::inst().player();
  const auto touchWeapon = touchPlayer!=nullptr ? touchPlayer->weaponState() : WeaponState::NoWeapon;
  const auto touchCamera=Gothic::inst().camera();
  // Keep quickload gestures available after death; individual gameplay actions still check player state.
  mobileUi.setGesturesEnabled(touchPlayer!=nullptr && touchPlayer->interactive()==nullptr &&
                             touchCamera!=nullptr && !touchCamera->isCutscene() && !Gothic::inst().isPause() &&
                             Gothic::inst().checkLoading()==Gothic::LoadState::Idle);
  mobileUi.setDebugContext(player.isClassicCombat(),
                           video.isActive() || rootMenu.isActive() || chapter.isActive() ||
                           document.isActive() || dialogs.isActive() || (inventory.isActive() && !inventory.isWheelOpen()) || console.isActive(),
                           touchPlayer!=nullptr && touchPlayer->weaponState()!=WeaponState::NoWeapon &&
                           !Gothic::inst().isPause() && Gothic::inst().checkLoading()==Gothic::LoadState::Idle,
                           player.lockedTarget()!=nullptr,
                           (touchWeapon==WeaponState::Fist || touchWeapon==WeaponState::W1H || touchWeapon==WeaponState::W2H) &&
                           !Gothic::inst().isPause() && Gothic::inst().checkLoading()==Gothic::LoadState::Idle);
  mobileUi.setMenuAdjustment(rootMenu.canAdjustValue() && !video.isActive());
  if(mobileUi.isLayoutEditing() && (rootMenu.isActive() || video.isActive() || Gothic::inst().checkLoading()!=Gothic::LoadState::Idle)) {
    // Leaving without Done keeps the old layout
    setLayoutEditing(false);
    onSettings();
    }
  mobileUi.setMenuOpen(rootMenu.isActive() || video.isActive() || chapter.isActive() || console.isActive() ||
                       Gothic::inst().checkLoading()!=Gothic::LoadState::Idle);
  mobileUi.setDocumentOpen(document.isActive() && !rootMenu.isActive() && !video.isActive() && !chapter.isActive());
  mobileUi.setLockPicking(inventory.isOpen()==InventoryMenu::State::LockPicking);
  mobileUi.setTransformed(touchPlayer!=nullptr && touchPlayer->isTransformed());
  const Item* touchSpell = touchWeapon==WeaponState::Mage ? touchPlayer->inventory().activeWeapon() : nullptr;
  mobileUi.setTransformSpell(touchSpell!=nullptr && touchPlayer->world().script().isTransformSpell(touchSpell->spellId()));
  mobileUi.setInventoryNavigation(controllerContext()==Context::Inventory &&
                                  Gothic::inst().checkLoading()==Gothic::LoadState::Idle);
  const bool menuTaps = rootMenu.isActive() && !video.isActive() && !chapter.isActive() && !document.isActive() &&
                        !dialogs.isActive() && !inventory.isActive() && !console.isActive();
  mobileUi.setSaveDeleteEnabled(menuTaps && rootMenu.canRequestDeleteSave());
  // Three fingers in any other menu bring up the keyboard, so the MARVIN cheat can be typed as on PC
  mobileUi.setMenuKeyboardEnabled(menuTaps && !rootMenu.canRequestDeleteSave());
  mobileUi.tick();
  mobileUi.setDebugOverlay(!connected && Gothic::settingsGetI("DEBUG","touchControls")!=0);
#endif
  updateControllerOverlay();
  if(controllerDisconnectPending && controllerFocused && Gothic::inst().checkLoading()==Gothic::LoadState::Idle) {
    controllerDisconnectPending = false;
    if(auto pl = Gothic::inst().player(); pl!=nullptr && !rootMenu.isActive()) {
      rootMenu.setMenu(Gothic::inst().menuMain(),KeyCodec::Escape);
      rootMenu.showVersion(true);
      rootMenu.setPlayer(*pl);
      player.clearInput();
      controllerBindings.reset(controllerButtons);
      controllerAxesBlocked = true;
      }
    }
  auto camera=Gothic::inst().camera();
#if !defined(__MOBILE_PLATFORM__)
  // Keyboard and mouse own the input
  if(!connected)
    return;
#else
  if(!connected) {
    const auto touchMove=mobileUi.movementAxis();
    const auto look=mobileUi.takeLookDelta();
    const bool touchUiActive = video.isActive() || rootMenu.isActive() || chapter.isActive() || document.isActive() ||
                               console.isActive() || dialogs.isActive() || inventory.isActive();
    if(touchUiActive || !controllerFocused || Gothic::inst().isPause() || camera==nullptr || camera->isCutscene() ||
       Gothic::inst().checkLoading()!=Gothic::LoadState::Idle) {
      mobileUi.setAnalogMovement(false);
      if(!touchMovementBlocked)
        player.clearInput();
      touchMovementBlocked = true;
      player.setGamepadAxis(0.f,0.f);
      touchLookIdle = 0;
      touchLookSteerIdle = TouchLookSteerHoldMs;
      return;
      }
    if(!mobileUi.isLooking())
      touchLookSteerIdle = TouchLookSteerHoldMs;
    else if(look.x!=0)
      touchLookSteerIdle = 0;
    else
      touchLookSteerIdle = std::min(touchLookSteerIdle+dt,TouchLookSteerHoldMs);
    if(touchMove==PointF())
      touchMovementBlocked = false;
    const auto raw    = touchMovementBlocked ? PointF() : touchMove;
    const auto axis   = controllerBindings.movementAxis(raw.x, raw.y, true);
    const auto ground = controllerBindings.touchMovementAxis(raw.x, raw.y);
    // In a mob the stick only climbs a ladder or gets up from a bench or campfire; it must not turn
    if(touchPlayer!=nullptr && touchPlayer->interactive()!=nullptr) {
      mobileUi.setAnalogMovement(true);
      player.setGamepadAxis(axis.first,axis.second);
      return;
      }
    const bool swimming = touchPlayer!=nullptr && (touchPlayer->isSwim() || touchPlayer->isDive());
    mobileUi.setSwimming(swimming);
    const bool locked = !swimming && player.lockedTarget()!=nullptr;
    const bool classicAction = player.isClassicCombat() && player.isPressed(KeyCodec::ActionGeneric);
    const bool targetMovement = locked && !classicAction;
    const bool analogMovement = !classicAction || swimming;
    mobileUi.setClassicAction(classicAction);
    mobileUi.setAnalogMovement(analogMovement);
    if(analogMovement) {
      // Remove keyboard-style turning without clearing target lock or held combat actions.
      if(targetMovement || swimming)
        player.clearMovementInput();
      if(swimming)
        player.setControllerSwim(axis.first,axis.second,camera->spin().y,camera->spin().x,options.movementTurnSpeed);
      else if(targetMovement)
        player.setControllerMovement(axis.first,axis.second,camera->spin().y,
                                     controllerBindings.automaticWalk(raw.x,raw.y,true,true),options.movementTurnSpeed);
      else {
        // The game's mouse speed slider also scales how fast the stick turns the hero, as it does for touch look.
        // Even at the bottom of the slider the hero can still turn.
        const float turnSpeed=options.touchTurnSpeed*std::max(0.2f,Gothic::settingsGetF("GAME","mouseSensitivity"))/0.5f;
        // Walk or run follows the whole drag distance, so a wide turn keeps running
        const float travel=ground.second!=0.f ? std::hypot(raw.x,raw.y) : 0.f;
        // While the look side is actively dragged it steers, and the stick only moves forward or back
        const bool lookSteering = mobileUi.isLooking() && touchLookSteerIdle<TouchLookSteerHoldMs;
        player.setTurnMovement(lookSteering ? 0.f : ground.first,ground.second,controllerBindings.automaticWalk(0.f,travel,false,true),turnSpeed);
        }
      }
    else {
      player.setGamepadAxis(0.f,0.f);
      }
    const float dtSec=float(dt)/1000.f;
    float yaw=float(look.x)*300.f/float(std::max(w(),1));
    float pitch=float(look.y)*220.f/float(std::max(h(),1));
    const float sensitivity=std::max(0.1f,Gothic::settingsGetF("GAME","mouseSensitivity"))/0.5f;
    yaw*=sensitivity; pitch*=sensitivity;
    if(Gothic::settingsGetI("GAME","camLookaroundInverse")) pitch=-pitch;
    if(mobileUi.isLooking() || look!=Point()) touchLookIdle=0;
    else touchLookIdle+=dt;
    if(swimming && touchLookIdle>=SwimViewDelayMs) camera->easeToSwimView();
    camera->onRotateMouse(PointF(pitch,locked ? 0.f : -yaw));
    // Looking sideways turns the hero with the camera, in place when standing. The swimmer steers from the camera.
    if(!locked && !swimming)
      player.onRotateMouse(-yaw,camera->isFirstPerson() ? -pitch : 0.f);
    const float movement       = std::max(std::abs(raw.x), std::abs(raw.y));
    const auto  followMovement = targetMovement || swimming ? axis : ground;
    // Classic attack gestures retain their button-direction threshold.
    const bool moving = analogMovement ? followMovement.first != 0.f || followMovement.second != 0.f : movement > 0.35f;
    const float followSpeed=camera->followSpeed();
    if(auto pl = Gothic::inst().player(); pl!=nullptr && !player.isPressed(KeyCodec::LookBack) &&
       !camera->isFirstPerson() && (locked || (swimming && touchLookIdle>uint64_t(800.f/followSpeed) && moving))) {
      const float follow = CameraMath::followYawDelta(camera->spin().y,pl->rotation(),dtSec*followSpeed,options.cameraSmoothing,
                                                    locked ? 1.f : movement);
      camera->onRotateMouse(PointF(0.f,follow));
      }
    return;
    }
#endif
  auto trigger=[&](float value,uint32_t bit) {
    if(value>=((controllerTriggers&bit)?options.triggerRelease:options.triggerPress)) controllerTriggers|=bit;
    else controllerTriggers&=~bit;
    };
  uint32_t axes=0;
  auto directions=[&](float x,float y,int shift) {
    if(y< -0.55f) axes|=1u<<shift;
    if(y> 0.55f) axes|=1u<<(shift+1);
    if(x< -0.55f) axes|=1u<<(shift+2);
    if(x> 0.55f) axes|=1u<<(shift+3);
    };
  auto dispatch=[&](const auto& sample) {
    trigger(sample.leftTrigger,1u<<14); trigger(sample.rightTrigger,1u<<15);
    axes=0;
    directions(sample.leftStickX,sample.leftStickY,16); directions(sample.rightStickX,sample.rightStickY,20);
    controllerButtons=sample.buttons|controllerTriggers|axes;
    controllerExploration=(controllerButtons&options.explorationModifier)!=0;
    auto context=controllerContext();
    if(gp.overflow || Gothic::inst().checkLoading()!=Gothic::LoadState::Idle) {
      controllerAxesBlocked=true;
      controllerBindings.reset(controllerButtons); player.clearInput(); return;
      }
    if(inventory.isWheelOpen() && (controllerButtons&wheelHeldMask)!=wheelHeldMask) {
      const auto selected=inventory.wheelSelection();
      const auto kind=inventory.currentWheelKind();
      const auto quickSlot=wheelQuickSlot;
      wheelQuickSlot=size_t(-1);
      inventory.close(); wheelHeldMask=0;
      player.clearInput(); controllerBindings.reset(controllerButtons);
      if(selected!=size_t(-1)) {
        if(kind==InventoryMenu::WheelKind::System) applySystemWheelSelection(selected);
        else if(kind==InventoryMenu::WheelKind::Character) {
          if(auto pl=Gothic::inst().player(); pl!=nullptr && !pl->isDown() && !sceneLocksUi()) {
            const bool stats = selected==0;
            rootMenu.setMenu(stats ? "MENU_STATUS" : "MENU_LOG",stats ? KeyCodec::Status : KeyCodec::Log);
            rootMenu.showVersion(false);
            rootMenu.setPlayer(*pl);
            }
          }
        else if(kind==InventoryMenu::WheelKind::Equipment) {
          Feedback::play(Feedback::Effect::Confirm);
          if(quickSlot<4) {
            auto pl=Gothic::inst().player();
            auto item=pl!=nullptr ? pl->getItem(selected) : nullptr;
            if(item!=nullptr && QuickSlots::assign(*pl,quickSlot,*item)) controllerQuickSlot(quickSlot,false);
            }
          else applyEquipmentWheel(selected);
          }
        }
      return;
      }
    auto events=controllerBindings.update(controllerButtons,context,now);
    for(auto& event:events) {
      controllerAction(event);
      if(controllerContext()!=context) { controllerAxesBlocked=true; break; }
      }
    };
  if(!gp.overflow) for(auto& sample:gp.changes) dispatch(sample);
  dispatch(gp);

  auto deadZone=[&](float x,float y) {
    const float magnitude=std::sqrt(x*x+y*y);
    if(magnitude<=options.deadZone) return PointF();
    const float scale=(std::min(magnitude,1.f)-options.deadZone)/(1.f-options.deadZone)/magnitude;
    return PointF(x*scale,y*scale);
    };
  const auto left=deadZone(gp.leftStickX,gp.leftStickY), right=deadZone(gp.rightStickX,gp.rightStickY);
  if(inventory.isWheelOpen()) {
    const auto stick=wheelStickInput.update(left.x,left.y,right.x,right.y);
    inventory.wheelMove(stick.first,stick.second,now);
    }
  else wheelStickInput.reset();
  const auto context=controllerContext();
  if(context==Context::UI || context==Context::Inventory || context==Context::EquipmentWheel || context==Context::Interaction ||
     Gothic::inst().isPause() || camera==nullptr || camera->isCutscene()) {
    controllerAxesBlocked=true;
    player.setGamepadAxis(0,0);
    // Mobs consume vertical movement (climbing a ladder, getting up) even though interactions suppress analog steering.
    auto pl=Gothic::inst().player();
    if(context==Context::Interaction && !Gothic::inst().isPause() && camera!=nullptr && !camera->isCutscene() &&
       pl!=nullptr && pl->interactive()!=nullptr) {
      const float x=options.swapMovement ? gp.rightStickX : gp.leftStickX;
      const float y=options.swapMovement ? gp.rightStickY : gp.leftStickY;
      const auto axis=controllerBindings.movementAxis(x,y);
      player.setGamepadAxis(axis.first,axis.second);
      }
    return;
    }
  if(controllerAxesBlocked) {
    if(left!=PointF() || right!=PointF()) {
      player.setGamepadAxis(0,0);
      return;
      }
    controllerAxesBlocked=false;
    }
  const PointF raw=options.swapMovement ? PointF(gp.rightStickX,gp.rightStickY) : PointF(gp.leftStickX,gp.leftStickY);
  const auto movement=controllerBindings.movementAxis(raw.x,raw.y);
  const auto ground = controllerBindings.turnMovementAxis(raw.x, raw.y);
  const PointF move(movement.first,movement.second);
  auto look=options.swapCamera?left:right;
  const float magnitude=std::max(std::abs(raw.x),std::abs(raw.y));
  auto pl=Gothic::inst().player();
  const bool swimming=pl!=nullptr && (pl->isSwim() || pl->isDive());
  const bool lockedGround=player.lockedTarget()!=nullptr && !swimming;
  // Classic stance and stick-direction chords (e.g. A+LeftStick) use the movement stick for attacks instead of walking/turning.
  const bool movementSuppressed = !swimming &&
    ((player.isClassicCombat() && player.isPressed(KeyCodec::ActionGeneric)) ||
     controllerBindings.suppressesMovementStick(controllerButtons,context));
  if(movementSuppressed)
    player.setGamepadAxis(0.f,0.f);
  else if(swimming)
    player.setControllerSwim(move.x,move.y,camera->spin().y,camera->spin().x,options.movementTurnSpeed);
  else if(!lockedGround) {
    const float travel=ground.second!=0.f ? std::hypot(raw.x,raw.y) : 0.f;
    const bool automaticWalk=controllerBindings.automaticWalk(0.f,travel,false);
    // While the right stick steers horizontally, suppress slight left-stick sideways wobble from fighting it.
    player.setTurnMovement(look.x!=0.f ? 0.f : ground.first,ground.second,automaticWalk,options.movementTurnSpeed);
    }
  else
    player.setControllerMovement(move.x,move.y,camera->spin().y,
                                 controllerBindings.automaticWalk(raw.x,raw.y,true),options.movementTurnSpeed);
  const float dtSec=float(dt)/1000.f;
  const float sensitivity=std::max(0.1f,Gothic::settingsGetF("GAME","mouseSensitivity"))/0.5f;
  const float inverse=Gothic::settingsGetI("GAME","camLookaroundInverse")?-1.f:1.f;
  const bool locked=player.lockedTarget()!=nullptr;
  // Lock owns horizontal tracking, but vertical look remains under player control.
  camera->onRotateMouse(PointF(look.y*140.f*dtSec*sensitivity*inverse,locked?0.f:-look.x*180.f*dtSec*sensitivity));
  // Looking sideways turns the hero with the camera, in place when standing, like touch look. The swimmer steers from the camera.
  if(!locked && !swimming)
    player.onRotateMouse(-look.x*180.f*dtSec*sensitivity,camera->isFirstPerson() ? -look.y*140.f*dtSec*sensitivity*inverse : 0.f);
  if(locked) {
    if(std::abs(look.x)<options.switchReset) controllerSwitchReady=true;
    if(controllerSwitchReady && std::abs(look.x)>options.switchThreshold && now-controllerLastSwitch>=options.switchCooldownMs) {
      player.switchControllerTarget(look.x>0); controllerSwitchReady=false; controllerLastSwitch=now;
      }
    }
  if(look!=PointF()) controllerLookIdle=0; else controllerLookIdle+=dt;
  if(swimming && controllerLookIdle>=SwimViewDelayMs) camera->easeToSwimView();
  const float followSpeed=camera->followSpeed();
  const auto followMovement = lockedGround || swimming ? movement : ground;
  const bool moving = followMovement.first != 0.f || followMovement.second != 0.f;
  if(pl && !player.isPressed(KeyCodec::LookBack) && !camera->isFirstPerson() &&
     (locked || (swimming && options.cameraAssist && moving &&
                 controllerLookIdle>uint64_t(800.f/followSpeed)))) {
    // Gentle movement should produce gentle camera assistance, without disabling stationary lock tracking.
    const float strength=player.lockedTarget()!=nullptr?1.f:magnitude;
    const float yaw=CameraMath::followYawDelta(camera->spin().y,pl->rotation(),dtSec*followSpeed,options.cameraSmoothing,strength);
    camera->onRotateMouse(PointF(0,yaw));
    }
#endif
  }

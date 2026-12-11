#include "touchinput.h"

#include <Tempest/Painter>
#include <Tempest/Application>

#include "gothic.h"
#include "resources.h"
#include "utils/gthfont.h"
#include "utils/twofingerswipe.h"
#include "utils/touchmovement.h"

#include "touchasset.h"
#include "utils/uitext.h"

#include <algorithm>
#include <charconv>
#include <cmath>

using namespace Tempest;

TouchInput::TouchInput(CommandHandler command, WheelHandler wheel, AdjustmentHandler adjust)
  :command(std::move(command)),wheel(std::move(wheel)),adjustment(std::move(adjust)) {
  resetPlaces();
  }

void TouchInput::setMenuAdjustment(bool enabled) {
  if(menuAdjustment==enabled) return;
  menuAdjustment=enabled;
  if(!enabled && adjustmentPointer>=0) {
    touches.erase(adjustmentPointer);
    adjustmentPointer=-1;
    adjustmentDrag.reset();
    }
  update();
  }

void TouchInput::setLockPicking(bool enabled) {
  if(lockPicking==enabled) return;
  lockPicking=enabled;
  update();
  }

void TouchInput::setTransformed(bool enabled) {
  if(transformed==enabled) return;
  transformed=enabled;
  update();
  }

void TouchInput::setTransformSpell(bool enabled) {
  if(transformSpell==enabled) return;
  transformSpell=enabled;
  update();
  }

void TouchInput::setDebugLeftInset(int inset) {
  if(debugLeftInset==inset)
    return;
  debugLeftInset = inset;
  update();
  }

void TouchInput::setSafeEdges(int left, int right) {
  if(leftEdge==left && rightEdge==right) return;
  leftEdge  = left;
  rightEdge = right;
  update();
  }

float TouchInput::leftLimit() const {
  return float(std::max(margins().left,leftEdge));
  }

float TouchInput::rightLimit() const {
  const int right = w()-margins().right;
  return float(rightEdge>0 ? std::min(right,rightEdge) : right);
  }

void TouchInput::setDebugSafeArea(Rect area) {
  if(debugSafeArea==area) return;
  debugSafeArea=area;
  update();
  }

void TouchInput::paintEvent(Tempest::PaintEvent& e) {
  Painter p(e);
  if(layoutEditing) {
    drawControls(p);
    drawEditor(p);
    return;
    }
  if(buttonOpacity>0.f && touchEnabled && !buttonsHidden)
    drawControls(p);
  if(debugOverlay)
    drawDebug(p);
  }

void TouchInput::drawDebug(Painter& p) {
  const auto gold = Color(0.843f,0.761f,0.631f,0.28f);
  const auto active = Color(1.f,0.85f,0.4f,0.95f);
  const float scale = 1.4f*std::min(Gothic::interfaceScale(this),float(h())/720.f);
  const auto& font = Resources::font(scale);
  const auto& detail = Resources::font(scale*0.92f);
  const int pad = std::max(8,int(12*scale));
  const int line = font.pixelSize();
  const int moveEnd = w()/2;
  const int lookEnd = (w()*3)/4;
  p.setPen(Pen(gold,Painter::Alpha,std::max(1.f,scale)));
  p.setBrush(gold);
  p.drawLine(moveEnd,0,moveEnd,h());

  const auto safe=debugSafeArea.isEmpty() ? Rect(0,0,w(),h()) : debugSafeArea;
  const int leftX=safe.x+pad;
  const int leftWidth=moveEnd-pad-leftX, rightX=moveEnd+pad, rightWidth=lookEnd-moveEnd-2*pad;
  const int baseline=safe.y+pad+line;
  font.drawTextShadow(p,leftX+debugLeftInset,baseline,std::max(1,leftWidth-debugLeftInset),line,uiActive ? "NAVIGATE" : "MOVE / TURN");
  font.drawTextShadow(p,rightX,baseline,rightWidth,line,uiActive ? (menuAdjustment ? "ADJUST VALUE" : "NAVIGATE") : "LOOK");
  detail.drawTextShadow(p,leftX,baseline+2*line,leftWidth,line,
                        uiActive ? "Touch controls / Menus" : (classicCombat ? "Touch controls / Classic combat" : "Touch controls / Modern combat"));
  if(!uiActive)
    detail.drawTextShadow(p,rightX,baseline+2*line,rightWidth,line,"Drag to move the camera");
  else
    detail.drawTextShadow(p,rightX,baseline+2*line,rightWidth,2*line,
                          lockPicking ? "Left / right: turn pick" : (menuAdjustment ? "Drag left / right" : "Right: accept / Left: back"));
  int legendY=baseline+5*line;
  auto legend=[&](std::string_view text,bool heading=false) {
    const auto& f=heading ? font : detail;
    f.drawTextShadow(p,leftX,legendY,leftWidth,2*line,text);
    legendY+=f.textSize(leftWidth,text).h+std::max(4,int(6.f*scale));
    };
  if(!touchEnabled)
    legend("Gamepad active / Keyboard available");
  else if(lockPicking) {
    legend("LOCKPICKING",true);
    legend("Left / right: turn pick");
    legend("Center between turns");
    legend("Down / Back: stop picking");
    }
  else if(uiActive) {
    legend("NAVIGATION",true);
    legend("Up / down: select");
    legend("Left: back / Right: accept");
    if(saveDeleteEnabled) legend("3-finger tap: delete save");
    }
  else if(gesturesEnabled) {
    legend("GESTURES",true);
    legend("Left side: 2 fingers down / up - sneak / stand");
    legend("Right side: 2 fingers up - first person");
    legend("Right side: 2 fingers down + hold - look behind");
    legend("Anywhere: 2 fingers left / right - health / mana");
    legend("Anywhere: 3-finger tap - save / 4-finger tap - load");
    if(classicCombat) {
      legendY+=line;
      legend("CLASSIC COMBAT",true);
      legend("Hold Action + movement up / sides: attack");
      legend("Hold Action + pull straight down: block");
      }
    }

  auto cross = [&](Point pos,int radius) {
    p.drawLine(pos.x-radius,pos.y,pos.x+radius,pos.y);
    p.drawLine(pos.x,pos.y-radius,pos.x,pos.y+radius);
    };
  auto box = [&](Point pos,int radius) {
    p.drawLine(pos.x-radius,pos.y-radius,pos.x+radius,pos.y-radius);
    p.drawLine(pos.x+radius,pos.y-radius,pos.x+radius,pos.y+radius);
    p.drawLine(pos.x+radius,pos.y+radius,pos.x-radius,pos.y+radius);
    p.drawLine(pos.x-radius,pos.y+radius,pos.x-radius,pos.y-radius);
    };
  for(const auto& [id,touch]:touches) {
    p.setPen(Pen(active,Painter::Alpha,2.f));
    p.setBrush(active);
    cross(touch.anchor,pad);
    p.drawLine(touch.anchor,touch.last);
    box(touch.last,pad);
    if(touch.role==Role::Move) {
      const int radius = movementRadius();
      p.setPen(Pen(gold,Painter::Alpha,2.f));
      p.setBrush(gold);
      box(touch.anchor,radius);
      box(touch.anchor,int(float(radius)*DirectionThreshold));
      if(classicCombat && canBlock && !uiActive) {
        const int top=int(float(radius)*0.65f);
        const int topWidth=int(float(top)*0.40f), bottomWidth=int(float(radius)*0.40f);
        p.drawLine(touch.anchor.x-topWidth,touch.anchor.y+top,touch.anchor.x+topWidth,touch.anchor.y+top);
        p.drawLine(touch.anchor.x-topWidth,touch.anchor.y+top,touch.anchor.x-bottomWidth,touch.anchor.y+radius);
        p.drawLine(touch.anchor.x+topWidth,touch.anchor.y+top,touch.anchor.x+bottomWidth,touch.anchor.y+radius);
        p.drawLine(touch.anchor.x-bottomWidth,touch.anchor.y+radius,touch.anchor.x+bottomWidth,touch.anchor.y+radius);
        }
      }
    }
  }

void TouchInput::resizeEvent(Tempest::SizeEvent&) {
  // A moved layout must not apply the selection from a gesture in the old viewport.
  reset();
  }

void TouchInput::mouseDownEvent(Tempest::MouseEvent& e) {
  if(!touchEnabled) {
    // Consume gameplay touches instead of forwarding them as desktop mouse input.
    // Android's text editor receives its own input outside this widget.
    e.accept();
    return;
    }

  if(onTouchStarted) onTouchStarted();
  if(layoutEditing) {
    editDown(e);
    return;
    }

  Touch touch;
  touch.anchor = e.pos();
  touch.last   = e.pos();
  touch.pressedAt = Application::tickCount();

  int button = buttonAt(e.pos());
  const bool onBlock=button>=0 && Buttons[button]==Command::Block;
  multiTap.down(e.mouseID,float(e.x),float(e.y),touch.pressedAt,
                (saveDeleteEnabled || menuKeyboardEnabled || (gesturesEnabled && !uiActive)) && wheelPointer<0);
  if(tapCaptured || multiTap.ready()) {
    captureTap(e.mouseID,touch);
    return;
    }
  if(wheelPointer>=0 || gestureActive())
    return;
  if(tryGesture(e.mouseID,touch))
    return;

  if(onBlock) {
    if(blockPointer>=0)
      return;
    blockPointer = e.mouseID;
    touch.role = Role::Button;
    touch.command = Command::Block;
    touch.pendingButton = multiTap.joining(touch.pressedAt);
    if(!touch.pendingButton) {
      touch.actionSent = true;
      command(Command::Block,true);
      }
    }
  else if(button>=0) {
    touch.role = Role::Button;
    touch.command = Buttons[button];
    touch.pendingAction = touch.command==Command::Accept && canLock && !uiActive;
    touch.pendingWheel = !uiActive && (touch.command==Command::Weapon || touch.command==Command::Back ||
                                      touch.command==Command::Inventory);
    if(!touch.pendingAction && !touch.pendingWheel) {
      touch.pendingButton = multiTap.joining(touch.pressedAt);
      if(!touch.pendingButton) {
        touch.actionSent = true;
        command(touch.command,true);
        }
      }
    }
  else if(uiActive && onItemTouch && onItemTouch(ItemPhase::Begin,e.pos())) {
    touch.role = Role::Item;
    }
  else if(uiActive && menuAdjustment && e.x>=w()/2) {
    if(adjustmentPointer>=0) return;
    touch.role=Role::Adjust;
    adjustmentPointer=e.mouseID;
    adjustmentDrag.reset();
    }
  else if(e.x<w()/2 || uiActive) {
    if(movePointer>=0)
      return;
    touch.role = Role::Move;
    movePointer = e.mouseID;
    }
  else {
    if(lookPointer>=0)
      return;
    touch.role = Role::Look;
    lookPointer = e.mouseID;
    }
  touches[e.mouseID] = touch;
  update();
  }

void TouchInput::mouseDragEvent(Tempest::MouseEvent& e) {
  if(layoutEditing) {
    editDrag(e);
    return;
    }
  multiTap.move(e.mouseID,float(e.x),float(e.y),tapSlop());
  auto it = touches.find(e.mouseID);
  if(it==touches.end())
    return;
  auto& touch = it->second;
  const auto travel = e.pos()-touch.anchor;
  touch.moved |= std::hypot(float(travel.x),float(travel.y))>=tapSlop();
  if(touch.role==Role::MultiTap) {
    touch.last=e.pos();
    update();
    return;
    }
  if(touch.role==Role::Item) {
    touch.last=e.pos();
    if(onItemTouch)
      onItemTouch(ItemPhase::Move,e.pos());
    return;
    }
  if(touch.role==Role::Gesture) {
    touch.last=e.pos();
    updateGesture();
    update();
    return;
    }
  if(wheelPointer>=0) {
    if(e.mouseID==wheelPointer) {
      moveWheel(touch,e.pos());
      }
    return;
    }
  if(touch.pendingAction) {
    const auto delta = e.pos()-touch.anchor;
    const float distance = std::hypot(float(delta.x),float(delta.y));
    const float threshold = float(std::max(32,std::min(w(),h())/18));
    if(Application::tickCount()-touch.pressedAt>=ActionHoldMs && !multiTap.joining(Application::tickCount())) {
      touch.pendingAction = false;
      touch.actionSent = true;
      command(Command::Accept,true);
      }
    else if(distance>=threshold) {
      touch.pendingAction = false;
      touch.command = Command::LockTarget;
      command(Command::LockTarget,true);
      }
    }
  if(touch.role==Role::Move)
    updateMovement(e.pos());
  else if(touch.role==Role::Adjust) {
    adjustValue(touch,e.pos());
    return;
    }
  else if(touch.role==Role::Look) {
    lookDelta += e.pos()-touch.last;
    }
  touch.last = e.pos();
  update();
  }

void TouchInput::mouseUpEvent(Tempest::MouseEvent& e) {
  if(layoutEditing) {
    editUp(e);
    return;
    }
  multiTap.move(e.mouseID,float(e.x),float(e.y),tapSlop());
  const int tap=multiTap.up(e.mouseID,Application::tickCount());
  if(tapCaptured) {
    touches.erase(e.mouseID);
    if(multiTap.empty()) {
      tapCaptured=false;
      // Decide only after every finger is lifted: four fingers must never save first.
      switch(MultiFingerTap::action(tap,saveDeleteEnabled || menuKeyboardEnabled)) {
        case MultiFingerTap::Action::QuickSave: command(Command::QuickSave,true); break;
        case MultiFingerTap::Action::QuickLoad: command(Command::QuickLoad,true); break;
        case MultiFingerTap::Action::MenuTap:   command(saveDeleteEnabled ? Command::DeleteSave : Command::Keyboard,true); break;
        case MultiFingerTap::Action::Console:   command(Command::Console,true); break;
        case MultiFingerTap::Action::None: break;
        }
      }
    update();
    return;
    }
  // Recognize long holds even when Android batches the last move and release.
  tick();
  auto it = touches.find(e.mouseID);
  if(it==touches.end())
    return;
  if(it->second.role==Role::Gesture) {
    it->second.last=e.pos();
    updateGesture();
    releaseGesture();
    if(e.mouseID==gestureFirst) gestureFirst=-1;
    if(e.mouseID==gestureSecond) gestureSecond=-1;
    touches.erase(e.mouseID);
    update();
    return;
    }
  if(e.mouseID==wheelPointer) {
    const auto action=it->second.command;
    moveWheel(it->second,e.pos());
    wheelPointer=-1;
    touches.erase(e.mouseID);
    wheel(action,WheelPhase::Apply,e.pos());
    update();
    return;
    }
  // Callbacks below may open or close a menu, which resets every touch: take this one out of the map first.
  auto touch = it->second;
  touches.erase(it);
  if(touch.role==Role::Item) {
    if(onItemTouch)
      onItemTouch(touch.moved || touch.held ? ItemPhase::Release : ItemPhase::Tap,e.pos());
    update();
    return;
    }

  const auto travel = e.pos()-touch.anchor;
  // Swipes keep navigating; a finger lifted in place points at the menu item under it.
  const bool menuTap = uiActive && !touch.moved && std::hypot(float(travel.x),float(travel.y))<tapSlop() &&
                       (touch.role==Role::Adjust || touch.role==Role::Move);
  if(touch.role==Role::Adjust) {
    adjustValue(touch,e.pos());
    adjustmentPointer=-1;
    adjustmentDrag.reset();
    if(menuTap && onTap) onTap(e.pos());
    update();
    return;
    }
  if(touch.role==Role::Move) {
    movePointer = -1;
    moveAxis = PointF();
    setDirection(Command::Up,false);
    setDirection(Command::Down,false);
    setDirection(Command::Left,false);
    setDirection(Command::Right,false);
    if(menuTap && onTap) onTap(e.pos());
    }
  else if(touch.role==Role::Look) {
    lookPointer = -1;
    }
  else {
    if(touch.command==Command::Block)
      blockPointer = -1;
    if(touch.pendingWheel || touch.pendingButton) {
      command(touch.command,true);
      command(touch.command,false);
      update();
      return;
      }
    if(touch.pendingAction)
      command(Command::TapAccept,true);
    else if(touch.actionSent)
      command(touch.command,false);
    }
  update();
  }

void TouchInput::setTouchEnabled(bool enabled) {
  if(touchEnabled==enabled)
    return;
  touchEnabled = enabled;
  if(!enabled)
    reset();
  update();
  }

void TouchInput::setGesturesEnabled(bool enabled) {
  if(gesturesEnabled==enabled) return;
  gesturesEnabled=enabled;
  if(!enabled && (gestureActive() || tapCaptured)) reset();
  update();
  }

void TouchInput::setSaveDeleteEnabled(bool enabled) {
  if(saveDeleteEnabled==enabled) return;
  // Never reinterpret a tap that started in another menu or in gameplay.
  reset();
  saveDeleteEnabled=enabled;
  update();
  }

void TouchInput::setMenuKeyboardEnabled(bool enabled) {
  if(menuKeyboardEnabled==enabled) return;
  reset();
  menuKeyboardEnabled=enabled;
  update();
  }

void TouchInput::setButtonStyle(bool labels, float opacity) {
  if(buttonLabels==labels && buttonOpacity==opacity) return;
  buttonLabels=labels;
  buttonOpacity=opacity;
  update();
  }

void TouchInput::setMenuOpen(bool open) {
  if(menuOpen==open) return;
  menuOpen=open;
  update();
  }

void TouchInput::setDocumentOpen(bool open) {
  if(documentOpen==open) return;
  documentOpen=open;
  update();
  }

void TouchInput::setButtonsHidden(bool hidden) {
  if(buttonsHidden==hidden) return;
  buttonsHidden=hidden;
  update();
  }

void TouchInput::setDebugOverlay(bool enabled) {
  if(debugOverlay==enabled)
    return;
  debugOverlay = enabled;
  update();
  }

void TouchInput::setAnalogMovement(bool enabled) {
  if(analogMovement==enabled)
    return;
  analogMovement = enabled;
  for(size_t i=0;i<4;++i)
    setDirection(Command(i),false);
  if(!enabled && movePointer>=0)
    updateMovement(touches.at(movePointer).last);
  }

void TouchInput::setClassicAction(bool held) {
  if(classicAction==held) return;
  classicAction=held;
  if(movePointer>=0) updateMovement(touches.at(movePointer).last);
  }

void TouchInput::setDebugContext(bool classic, bool ui, bool lockAllowed, bool locked, bool blockAllowed) {
  if(classicCombat==classic && uiActive==ui && canLock==lockAllowed && targetLocked==locked && canBlock==blockAllowed)
    return;
  classicCombat = classic;
  if(uiActive!=ui)
    for(auto& [id,touch]:touches) touch.pendingButton=false;
  uiActive = ui;
  canLock = lockAllowed;
  targetLocked = locked;
  canBlock = blockAllowed;
  if(uiActive && (gestureActive() || tapCaptured)) reset();
  if(uiActive || !canLock) {
    for(auto& [id,touch]:touches)
      touch.pendingAction = false;
    }
  if(uiActive)
    for(auto& [id,touch]:touches)
      touch.pendingWheel=false;
  if(!blockVisible()) {
    for(auto& [id,touch]:touches) {
      if(touch.command==Command::Block && touch.actionSent) {
        touch.actionSent = false;
        command(Command::Block,false);
        }
      }
    blockPointer = -1;
    }
  update();
  }

float TouchInput::layoutUnit() const {
  // Fit a 1280x720 reference screen, so nearly square screens like unfolded foldables keep the buttons at the edge
  return std::min(float(h())/720.f,float(w())/1280.f);
  }

TouchInput::ButtonShape TouchInput::buttonShape(size_t index) const {
  // Laid out on a 1280x720 reference screen: Attack in the bottom-right corner, three actions on an arc around it
  // within the thumb's reach, and the two buttons with hold wheels in the top-right corner.
  const auto  m      = margins();
  const float left   = leftLimit();
  const float right  = rightLimit();
  const float top    = float(m.top);
  const float bottom = float(h()-m.bottom);
  const float u      = layoutUnit();
  const PointF attack(right-100.f*u,bottom-114.f*u);
  auto arc = [&](float degrees) {
    const float a = degrees*3.14159265f/180.f;
    return PointF(attack.x+255.f*u*std::cos(a),attack.y-255.f*u*std::sin(a));
    };
  ButtonShape ret;
  switch(Buttons[index]) {
    case Command::Back:      ret = {PointF(right-52.f*u,top+56.f*u),28.f*u};  break;
    case Command::Inventory: ret = {PointF(right-52.f*u,top+156.f*u),28.f*u}; break;
    case Command::Stats:     ret = {PointF(right-240.f*u,top+56.f*u),28.f*u}; break;
    case Command::Journal:   ret = {PointF(right-240.f*u,top+228.f*u),28.f*u}; break;
    case Command::Block:     ret = {arc(180.f),42.f*u};                       break;
    case Command::Jump:      ret = {arc(140.f),42.f*u};                       break;
    case Command::Weapon:    ret = {arc(100.f),42.f*u};                       break;
    case Command::Bow:       ret = {PointF(right-52.f*u,top+266.f*u),36.f*u}; break;
    case Command::QuickSave: ret = {PointF(left+28.f*u,top+156.f*u),28.f*u};  break;
    case Command::QuickLoad: ret = {PointF(left+28.f*u,top+256.f*u),28.f*u};  break;
    case Command::HealthPotion: ret = {PointF(left+36.f*u,top+356.f*u),36.f*u}; break;
    case Command::ManaPotion:   ret = {PointF(left+36.f*u,top+486.f*u),36.f*u}; break;
    case Command::StrafeLeft:   ret = {PointF(attack.x-500.f*u,attack.y),36.f*u}; break;
    case Command::StrafeRight:  ret = {PointF(attack.x-340.f*u,attack.y),36.f*u}; break;
    default:                 ret = {attack,78.f*u};                           break;
    }

  // The place from the HUD editor, kept on the screen
  const auto& place = places[index];
  ret.radius *= float(place.size)/100.f;
  if(place.x>=0.f)
    ret.center = PointF(place.x*float(w()),place.y*float(h()));
  ret.center.x = std::clamp(ret.center.x,ret.radius,std::max(ret.radius,float(w())-ret.radius));
  // Done and Reset of the HUD editor stay uncovered
  const auto reset = editorButton(false), done = editorButton(true);
  if(ret.center.x+ret.radius>float(reset.x) && ret.center.x-ret.radius<float(done.x+done.w))
    ret.center.y = std::max(ret.center.y,float(done.y+done.h)+ret.radius);
  ret.center.y = std::clamp(ret.center.y,ret.radius,std::max(ret.radius,float(h())-ret.radius));
  return ret;
  }

bool TouchInput::buttonShown(size_t index) const {
  const auto c = Buttons[index];
  if(layoutEditing)
    return true;
  if(places[index].hidden)
    return false;
  // The inventory needs no buttons: cells are tapped directly and a tap on free space closes it.
  // Documents keep Back and let free-space taps close them, without an unused Accept button blocking the right side.
  if(uiActive)
    return !inventoryNavigation && (c==Command::Back || (!documentOpen && c==Command::Accept));
  // Jump and Draw do nothing in the water, so their space turns the camera instead
  if(swimming && (c==Command::Jump || c==Command::Weapon || c==Command::Bow || c==Command::StrafeLeft || c==Command::StrafeRight))
    return false;
  return c!=Command::Block || blockVisible();
  }

int TouchInput::buttonAt(Point pos) const {
  // A touch a little outside a button still counts, and the gap between two buttons goes to the nearer one.
  int   best = -1;
  float bestDistance = 1.35f;
  for(size_t i=0;i<std::size(Buttons);++i) {
    if(!buttonShown(i))
      continue;
    const auto  b = buttonShape(i);
    const float d = std::hypot(float(pos.x)-b.center.x,float(pos.y)-b.center.y)/b.radius;
    if(d<bestDistance) {
      bestDistance = d;
      best = int(i);
      }
    }
  return best;
  }

bool TouchInput::buttonPressed(Command c) const {
  for(const auto& [id,touch]:touches)
    if(touch.role==Role::Button && touch.command==c)
      return true;
  return false;
  }

bool TouchInput::blockVisible() const {
  return touchEnabled && !classicCombat && !uiActive && canBlock;
  }

void TouchInput::drawControls(Painter& p) {
  enum Image : uint8_t { Attack, Use, Block, Jump, Draw, Sheathe, Menu, Inventory, Pressed, PressedSquare, Transform, TurnBack, Bow, QuickSave, QuickLoad,
                         HealthPotion, ManaPotion, Stats, Journal, StrafeLeft, StrafeRight };
  if(textures.empty()) {
    for(auto name:{"touch_attack.png","touch_use.png","touch_block.png","touch_jump.png","touch_draw.png","touch_sheathe.png",
                   "touch_menu.png","touch_inventory.png","touch_pressed.png","touch_pressed_square.png",
                   "touch_transform.png","touch_turnback.png","touch_bow.png","touch_quicksave.png","touch_quickload.png",
                   "touch_health.png","touch_mana.png","touch_stats.png","touch_journal.png",
                   "touch_strafe_left.png","touch_strafe_right.png"})
      textures.push_back(Resources::loadTexturePm(TouchAsset::pixmap(name)));
    }
  // Nothing over game menus, videos and loading screens; dialogue keeps Back and Accept, documents keep Back
  if(menuOpen)
    return;

  const float u     = layoutUnit();
  const float scale = std::min(Gothic::interfaceScale(this),u);
  auto        font  = Resources::font(scale);
  auto        small = Resources::font(scale*0.8f);
  const bool  armed   = canLock;
  // The editor shows every button, even with the opacity at zero, and dims the hidden ones
  const float opacity = layoutEditing ? 1.f : buttonOpacity;
  const bool  labels  = layoutEditing || buttonLabels;
  float       dim     = 1.f;
  font.fade(opacity);
  small.fade(opacity);

  // The images leave room around the button: a circle fills 97% of its image, a rounded square 220 of 256 px.
  auto image = [&](Image i,PointF center,float size,float alpha=1.f) {
    const auto& t = textures[i];
    const int   s = int(size);
    p.setBrush(Brush(t,Color(1.f,1.f,1.f,alpha*opacity*dim),PaintDevice::Alpha,ClampMode::ClampToEdge));
    p.drawRect(int(center.x-size*0.5f),int(center.y-size*0.5f),s,s,0,0,t.w(),t.h());
    };
  auto below = [&](PointF center,float radius,std::string_view text,std::string_view hint) {
    if(!labels)
      return;
    const int width = int(radius*4.f);
    const int y     = int(center.y+radius)+font.pixelSize()+int(2.f*u);
    font.drawTextShadow(p,int(center.x)-width/2,y,width,font.pixelSize(),UiText::tr(text),AlignHCenter);
    if(!hint.empty())
      small.drawTextShadow(p,int(center.x)-width/2,y+small.pixelSize(),width,small.pixelSize(),UiText::tr(hint),AlignHCenter);
    };
  auto left = [&](PointF center,float radius,std::string_view text,std::string_view hint) {
    if(!labels)
      return;
    const int width = int(240.f*u);
    const int x     = int(center.x-radius*1.4f)-width;
    const int y     = int(center.y)-(hint.empty() ? -font.pixelSize()/2 : 0);
    font.drawTextShadow(p,x,y,width,font.pixelSize(),UiText::tr(text),AlignRight);
    if(!hint.empty())
      small.drawTextShadow(p,x,y+small.pixelSize(),width,small.pixelSize(),UiText::tr(hint),AlignRight);
    };

  for(size_t i=0;i<std::size(Buttons);++i) {
    if(!buttonShown(i))
      continue;
    const auto c = Buttons[i];
    if(uiActive && c!=Command::Back && c!=Command::Accept)
      continue;
    const auto b = buttonShape(i);
    const float d = 2.f*b.radius;
    dim = layoutEditing && places[i].hidden ? 0.3f : 1.f;
    switch(c) {
      case Command::Back:
        image(Menu,b.center,d*256.f/220.f);
        left(b.center,b.radius,uiActive ? "Back" : "Menu",uiActive ? "" : "Hold: System");
        break;
      case Command::Inventory:
        image(Inventory,b.center,d*256.f/220.f);
        left(b.center,b.radius,"Inventory","Hold: Character");
        break;
      case Command::Stats:
        image(Stats,b.center,d*256.f/220.f);
        below(b.center,b.radius,"Stats","");
        break;
      case Command::Journal:
        image(Journal,b.center,d*256.f/220.f);
        below(b.center,b.radius,"Journal","");
        break;
      case Command::Jump:
        image(Jump,b.center,d/0.97f);
        below(b.center,b.radius,"Jump","");
        break;
      case Command::Weapon:
        // An armed animal form turns back with this button instead of sheathing
        if(armed && transformed) {
          image(TurnBack,b.center,d/0.97f);
          below(b.center,b.radius,"Turn back","Hold: Equipment");
          break;
          }
        image(armed ? Sheathe : Draw,b.center,d/0.97f);
        below(b.center,b.radius,armed ? "Sheathe" : "Draw","Hold: Equipment");
        break;
      case Command::Block:
        image(Block,b.center,d/0.97f);
        below(b.center,b.radius,"Block","");
        break;
      case Command::Bow:
        image(Bow,b.center,d/0.97f);
        below(b.center,b.radius,"Bow","");
        break;
      case Command::QuickSave:
        image(QuickSave,b.center,d*256.f/220.f);
        below(b.center,b.radius,"Quicksave","");
        break;
      case Command::QuickLoad:
        image(QuickLoad,b.center,d*256.f/220.f);
        below(b.center,b.radius,"Quickload","");
        break;
      case Command::HealthPotion:
        image(HealthPotion,b.center,d/0.97f);
        below(b.center,b.radius,"Health","");
        break;
      case Command::ManaPotion:
        image(ManaPotion,b.center,d/0.97f);
        below(b.center,b.radius,"Mana","");
        break;
      case Command::StrafeLeft:
        image(StrafeLeft,b.center,d/0.97f);
        below(b.center,b.radius,"Strafe left","");
        break;
      case Command::StrafeRight:
        image(StrafeRight,b.center,d/0.97f);
        below(b.center,b.radius,"Strafe right","");
        break;
      default:
        if(armed && !uiActive && transformSpell) {
          image(Transform,b.center,d/0.97f);
          below(b.center,b.radius,"Transform","");
          break;
          }
        image(armed && !uiActive ? Attack : Use,b.center,d/0.97f);
        below(b.center,b.radius,uiActive ? "Accept" : (armed ? (classicCombat ? "Action" : "Attack") : "Use"),"");
        break;
      }
    const bool pressed = c==Command::Block ? blockPointer>=0 : buttonPressed(c);
    const bool square  = c==Command::Back || c==Command::Inventory || c==Command::QuickSave || c==Command::QuickLoad ||
                         c==Command::Stats || c==Command::Journal;
    if(pressed)
      image(square ? PressedSquare : Pressed,b.center,square ? d*256.f/220.f : d);
    }

  }

bool TouchInput::canHide(size_t index) const {
  // Without Menu or Use the game cannot be played
  return Buttons[index]!=Command::Back && Buttons[index]!=Command::Accept;
  }

bool TouchInput::hiddenByDefault(size_t index) {
  // Extra buttons the player turns on in the HUD editor
  const auto c = Buttons[index];
  return c==Command::QuickSave || c==Command::QuickLoad || c==Command::Bow || c==Command::HealthPotion || c==Command::ManaPotion ||
         c==Command::Stats || c==Command::Journal || c==Command::StrafeLeft || c==Command::StrafeRight;
  }

void TouchInput::resetPlaces() {
  for(size_t i=0;i<std::size(places);++i) {
    places[i]        = ButtonPlace();
    places[i].hidden = hiddenByDefault(i);
    }
  }

void TouchInput::setLayout(std::string_view layout) {
  // "x,y,size,hidden" entries separated by '|' (the ini parser cuts values at ';'), positions in thousandths of the screen, size in percent.
  // Buttons added later than the saved layout keep their defaults.
  resetPlaces();
  for(size_t i=0; i<std::size(places) && !layout.empty(); ++i) {
    const auto entry = layout.substr(0,layout.find('|'));
    layout.remove_prefix(std::min(layout.size(),entry.size()+1));
    int  v[4] = {-1,-1,100,hiddenByDefault(i) ? 1 : 0};
    auto at   = entry.data();
    for(auto& n:v) {
      auto r = std::from_chars(at,entry.data()+entry.size(),n);
      at = r.ptr<entry.data()+entry.size() ? r.ptr+1 : r.ptr;
      }
    auto& pl = places[i];
    if(v[0]>=0 && v[1]>=0) {
      pl.x = float(std::min(v[0],1000))/1000.f;
      pl.y = float(std::min(v[1],1000))/1000.f;
      }
    pl.size   = std::clamp(v[2],MinSize,MaxSize);
    pl.hidden = v[3]!=0 && canHide(i);
    }
  update();
  }

auto TouchInput::layoutString() const -> std::string {
  std::string ret;
  bool        custom = false;
  for(size_t i=0;i<std::size(places);++i) {
    const auto& pl = places[i];
    const int   x  = pl.x<0.f ? -1 : int(std::lround(pl.x*1000.f));
    const int   y  = pl.y<0.f ? -1 : int(std::lround(pl.y*1000.f));
    ret += std::to_string(x)+","+std::to_string(y)+","+std::to_string(pl.size)+","+(pl.hidden ? "1" : "0")+"|";
    custom |= pl.x>=0.f || pl.size!=100 || pl.hidden!=hiddenByDefault(i);
    }
  return custom ? ret : std::string();
  }

void TouchInput::setLayoutEditing(bool enabled) {
  if(layoutEditing==enabled)
    return;
  reset();
  layoutEditing = enabled;
  editPointer   = -1;
  pinchPointer  = -1;
  update();
  }

Rect TouchInput::editorButton(bool done) const {
  const float u   = layoutUnit();
  const int   bw  = int(180.f*u), bh = int(56.f*u), gap = int(16.f*u);
  const int   top = margins().top+int(24.f*u);
  return done ? Rect(w()/2+gap/2,top,bw,bh) : Rect(w()/2-gap/2-bw,top,bw,bh);
  }

void TouchInput::editDown(MouseEvent& e) {
  if(editPointer>=0) {
    if(pinchPointer>=0)
      return;
    // A second finger pinches the button under the first one, or the button between both fingers
    pinchPointer = e.mouseID;
    pinchLast    = e.pos();
    editMoved    = true;
    snapGuideX   = -1.f;
    snapGuideY   = -1.f;
    if(editButton<0) {
      const PointF mid(float(editLast.x+pinchLast.x)*0.5f,float(editLast.y+pinchLast.y)*0.5f);
      float        best = 160.f*layoutUnit();
      for(size_t i=0;i<std::size(Buttons);++i) {
        const auto  c = buttonShape(i).center;
        const float d = std::hypot(c.x-mid.x,c.y-mid.y);
        if(d<best) {
          best       = d;
          editButton = int(i);
          }
        }
      }
    const auto d = editLast-pinchLast;
    pinchDistance = std::hypot(float(d.x),float(d.y));
    pinchSize     = editButton>=0 ? places[editButton].size : 0;
    update();
    return;
    }
  editPointer   = e.mouseID;
  // Done and Reset win over a button just below them, whose touch area reaches past its edge
  const bool bar = editorButton(false).contains(e.pos()) || editorButton(true).contains(e.pos());
  editButton    = bar ? -1 : buttonAt(e.pos());
  editAnchor    = e.pos();
  editLast      = e.pos();
  editPressedAt = Application::tickCount();
  editMoved     = false;
  editHeld      = false;
  }

void TouchInput::editDrag(MouseEvent& e) {
  if(e.mouseID==pinchPointer)
    pinchLast = e.pos();
  else if(e.mouseID==editPointer)
    editLast = e.pos();
  else
    return;
  if(pinchPointer>=0) {
    editPinch();
    return;
    }
  const auto travel = e.pos()-editAnchor;
  editMoved |= std::hypot(float(travel.x),float(travel.y))>=tapSlop();
  if(editButton<0 || !editMoved)
    return;
  const float sw = float(std::max(1,w())), sh = float(std::max(1,h()));
  auto&       pl = places[editButton];
  pl.x = -1.f;
  const auto home = buttonShape(size_t(editButton)).center;
  pl.x = float(e.x)/sw;
  pl.y = float(e.y)/sh;
  auto c = buttonShape(size_t(editButton)).center;

  const float range = 20.f*layoutUnit();
  snapGuideX = -1.f;
  snapGuideY = -1.f;
  if(std::hypot(c.x-home.x,c.y-home.y)<range) {
    pl.x = -1.f;
    update();
    return;
    }

  // Snap to the screen edges and to the center lines of the other buttons
  const auto  m = margins();
  const float r = buttonShape(size_t(editButton)).radius;
  float xs[std::size(Buttons)+2] = {leftLimit()+r,rightLimit()-r};
  float ys[std::size(Buttons)+2] = {float(m.top)+r,float(h()-m.bottom)-r};
  size_t n = 2;
  for(size_t i=0;i<std::size(Buttons);++i) {
    if(int(i)==editButton)
      continue;
    const auto o = buttonShape(i).center;
    xs[n] = o.x;
    ys[n] = o.y;
    ++n;
    }
  auto snap = [&](float& v, const float* lines, float& guide) {
    float best = range;
    for(size_t i=0;i<n;++i) {
      if(std::abs(lines[i]-v)<best) {
        best  = std::abs(lines[i]-v);
        guide = lines[i];
        }
      }
    if(guide>=0.f)
      v = guide;
    };
  snap(c.x,xs,snapGuideX);
  snap(c.y,ys,snapGuideY);

  // Store the place as it is drawn, kept on the screen
  pl.x = c.x/sw;
  pl.y = c.y/sh;
  c    = buttonShape(size_t(editButton)).center;
  pl.x = c.x/sw;
  pl.y = c.y/sh;
  // The bar of Done and Reset can push the button off a snapped line
  if(std::abs(c.x-snapGuideX)>0.5f)
    snapGuideX = -1.f;
  if(std::abs(c.y-snapGuideY)>0.5f)
    snapGuideY = -1.f;
  update();
  }

void TouchInput::editPinch() {
  const auto d = editLast-pinchLast;
  if(editButton<0 || pinchDistance<1.f)
    return;
  const float scale = std::hypot(float(d.x),float(d.y))/pinchDistance;
  places[editButton].size = std::clamp(int(std::lround(float(pinchSize)*scale)),MinSize,MaxSize);
  update();
  }

void TouchInput::editUp(MouseEvent& e) {
  if(e.mouseID==pinchPointer) {
    // The pinch ends the gesture, so the remaining finger does not move the button
    pinchPointer = -1;
    editPointer  = -1;
    update();
    return;
    }
  if(e.mouseID!=editPointer)
    return;
  editPointer = -1;
  if(pinchPointer>=0) {
    pinchPointer = -1;
    update();
    return;
    }
  snapGuideX  = -1.f;
  snapGuideY  = -1.f;
  if(!editMoved) {
    if(editButton>=0) {
      // A hold already switched the button in tick
      if(!editHeld) {
        auto&      pl   = places[editButton];
        const auto next = std::upper_bound(std::begin(ButtonSizes),std::end(ButtonSizes),pl.size);
        pl.size = next!=std::end(ButtonSizes) ? *next : ButtonSizes[0];
        }
      }
    else if(editorButton(false).contains(e.pos())) {
      resetPlaces();
      }
    else if(editorButton(true).contains(e.pos())) {
      if(onLayoutDone)
        onLayoutDone(layoutString());
      return;
      }
    }
  update();
  }

void TouchInput::drawEditor(Painter& p) {
  const float u     = layoutUnit();
  const float scale = std::min(Gothic::interfaceScale(this),u);
  auto&       font  = Resources::font(scale);
  p.setBrush(Color(1.f,0.85f,0.4f,0.7f));
  if(snapGuideX>=0.f)
    p.drawRect(int(snapGuideX)-1,0,2,h());
  if(snapGuideY>=0.f)
    p.drawRect(0,int(snapGuideY)-1,w(),2);
  for(bool done:{false,true}) {
    const auto r = editorButton(done);
    p.setBrush(Color(0.f,0.f,0.f,0.6f));
    p.drawRect(r.x,r.y,r.w,r.h);
    font.drawTextShadow(p,r.x,r.y+(r.h+font.pixelSize())/2,r.w,font.pixelSize(),UiText::tr(done ? "Done" : "Reset"),AlignHCenter);
    }
  const auto r = editorButton(false);
  font.drawTextShadow(p,0,r.y+r.h+2*font.pixelSize(),w(),font.pixelSize(),
                      UiText::tr("Drag to move, tap or pinch to resize, hold to show or hide"),AlignHCenter);
  }

void TouchInput::tick() {
  const auto now = Application::tickCount();
  if(layoutEditing) {
    // A hold shows or hides the button as soon as it is long enough, so the finger can be lifted then
    if(editPointer>=0 && editButton>=0 && !editMoved && !editHeld && now-editPressedAt>=ItemHoldMs) {
      editHeld = true;
      if(canHide(size_t(editButton))) {
        places[editButton].hidden = !places[editButton].hidden;
        update();
        }
      }
    return;
    }
  if(tapCaptured) return;
  if(inventoryNavigation && uiActive && !analogMovement) {
    for(size_t i=0;i<4;++i) {
      if(directions[i] && now>=directionRepeat[i]) {
        directionRepeat[i]=now+150;
        command(Command(i),true);
        }
      }
    }
  if(wheelPointer>=0) {
    auto& touch=touches.at(wheelPointer);
    moveWheel(touch,touch.last);
    return;
    }
  for(auto& [id,touch]:touches) {
    if(touch.role==Role::Item) {
      if(!touch.held && !touch.moved && now-touch.pressedAt>=ItemHoldMs) {
        touch.held = true;
        if(onItemTouch)
          onItemTouch(ItemPhase::Hold,touch.last);
        }
      continue;
      }
    // Short button taps fire on release; reserve the joining window for a multi-finger gesture.
    if(multiTap.joining(now)) continue;
    if(touch.pendingWheel && now-touch.pressedAt>=WheelHoldMs) {
      startWheel(id);
      return;
      }
    if(touch.pendingAction && now-touch.pressedAt>=ActionHoldMs) {
      touch.pendingAction = false;
      touch.actionSent = true;
      command(Command::Accept,true);
      }
    if(touch.pendingButton) {
      touch.pendingButton=false;
      touch.actionSent=true;
      command(touch.command,true);
      return;
      }
    }
  }

void TouchInput::startWheel(int pointer) {
  auto touch=touches.at(pointer);
  // Release other held controls before the wheel becomes modal.
  reset();
  touch.pendingWheel=false;
  touch.pendingAction=false;
  touch.actionSent=false;
  // Start from the finger's position when the wheel opens, so hold-time drift stays neutral.
  touch.anchor=touch.last;
  touch.wheelMoved=false;
  touches[pointer]=touch;
  if(wheel(touch.command,WheelPhase::Begin,touch.anchor))
    wheelPointer=pointer;
  update();
  }

void TouchInput::moveWheel(Touch& touch, Point pos) {
  touch.last=pos;
  const auto delta=pos-touch.anchor;
  touch.wheelMoved |= std::hypot(float(delta.x),float(delta.y))>=12.f;
  // Ignore initial finger jitter, but always use the final release position after dragging.
  if(touch.wheelMoved)
    wheel(touch.command,WheelPhase::Move,pos);
  if(debugOverlay)
    update();
  }

void TouchInput::cancelWheel() {
  if(wheelPointer>=0)
    reset();
  }

PointF TouchInput::movementAxis() const {
  return moveAxis;
  }

Point TouchInput::takeLookDelta() {
  auto ret = lookDelta;
  lookDelta = Point();
  return ret;
  }

bool TouchInput::isLooking() const {
  return lookPointer>=0;
  }

void TouchInput::adjustValue(Touch& touch, Point pos) {
  const int delta=pos.x-touch.last.x;
  touch.last=pos;
  const int steps=adjustmentDrag.drag(delta,std::max(8,std::min(w(),h())/40));
  if(steps!=0 && uiActive && menuAdjustment) adjustment(steps);
  if(debugOverlay) update();
  }

void TouchInput::updateMovement(const Point& pos) {
  auto it = touches.find(movePointer);
  if(it==touches.end())
    return;
  const auto  delta  = pos-it->second.anchor;
  const float radius = float(movementRadius());
  moveAxis.x = std::clamp(float(delta.x)/radius,-1.f,1.f);
  moveAxis.y = std::clamp(float(delta.y)/radius,-1.f,1.f);

  if(analogMovement)
    return;
  if(uiActive) {
    const bool vertical=std::abs(moveAxis.y)>=std::abs(moveAxis.x);
    const bool requested[]={vertical && moveAxis.y < -DirectionThreshold,vertical && moveAxis.y > DirectionThreshold,
                            !vertical && moveAxis.x < -DirectionThreshold,!vertical && moveAxis.x > DirectionThreshold};
    for(size_t i=0;i<4;++i) if(!requested[i]) setDirection(Command(i),false);
    for(size_t i=0;i<4;++i) if(requested[i]) setDirection(Command(i),true);
    return;
    }
  if(classicCombat && classicAction && canBlock && !uiActive) {
    using Direction=TouchMovement::Direction;
    const auto direction=TouchMovement::classicDirection(moveAxis.x,moveAxis.y,directions[size_t(Command::Down)]);
    const bool requested[]={direction==Direction::Forward,direction==Direction::Back,
                            direction==Direction::Left,direction==Direction::Right};
    // Release the old chord before pressing the new one: Gothic releases clear combat actions.
    for(size_t i=0;i<4;++i) if(!requested[i]) setDirection(Command(i),false);
    for(size_t i=0;i<4;++i) if(requested[i]) setDirection(Command(i),true);
    return;
    }
  setDirection(Command::Up,   moveAxis.y < -DirectionThreshold);
  setDirection(Command::Down, moveAxis.y >  DirectionThreshold);
  setDirection(Command::Left, moveAxis.x < -DirectionThreshold);
  setDirection(Command::Right,moveAxis.x >  DirectionThreshold);
  }

int TouchInput::movementRadius() const {
  return std::max(80,std::min(w(),h())/4);
  }

void TouchInput::setDirection(Command value, bool pressed) {
  const auto id = size_t(value);
  if(id>=4 || directions[id]==pressed)
    return;
  directions[id] = pressed;
  directionRepeat[id] = pressed ? Application::tickCount()+350 : 0;
  command(value,pressed);
  }

void TouchInput::setInventoryNavigation(bool enabled) {
  if(inventoryNavigation==enabled) return;
  inventoryNavigation=enabled;
  for(auto& deadline:directionRepeat) deadline=Application::tickCount()+350;
  }

void TouchInput::reset() {
  multiTap.reset();
  tapCaptured=false;
  releaseGesture();
  gestureFirst=-1;
  gestureSecond=-1;
  gestureFired=false;
  if(wheelPointer>=0) {
    const auto action=touches.at(wheelPointer).command;
    wheelPointer=-1;
    wheel(action,WheelPhase::Cancel,Point());
    }
  for(auto& touch:touches)
    if(touch.second.role==Role::Button && touch.second.actionSent)
      command(touch.second.command,false);
  for(size_t i=0;i<4;++i)
    setDirection(Command(i),false);
  for(auto& [id,touch]:touches)
    if(touch.role==Role::Item && onItemTouch)
      onItemTouch(ItemPhase::Cancel,Point());
  touches.clear();
  adjustmentPointer=-1;
  adjustmentDrag.reset();
  moveAxis = PointF();
  lookDelta = Point();
  movePointer = -1;
  lookPointer = -1;
  blockPointer = -1;
  analogMovement = false;
  classicAction = false;
  }

bool TouchInput::tryGesture(int pointer, const Touch& second) {
  if(!gesturesEnabled || uiActive || touches.size()!=1) return false;
  auto& [firstId,first]=*touches.begin();
  if(first.role!=Role::Move && first.role!=Role::Look && first.role!=Role::Button) return false;
  const auto  travel     = first.last-first.anchor;
  const float slop       = tapSlop();
  const bool  sameSide   = (first.anchor.x<w()/2)==(second.anchor.x<w()/2);
  const float separation = std::hypot(float(second.anchor.x-first.anchor.x),float(second.anchor.y-first.anchor.y));
  if(!TwoFingerSwipe::closeEnough(sameSide,separation,float(std::min(w(),h()))*0.55f))
    return false;
  if(!TwoFingerSwipe::canPair(second.pressedAt-first.pressedAt,std::hypot(float(travel.x),float(travel.y)),slop))
    return false;
  gestureFirst=firstId;
  gestureSecond=pointer;
  gestureStarted=second.pressedAt;
  gestureFired=false;
  if(first.role==Role::Button && first.actionSent)
    command(first.command,false);
  first.actionSent=false;
  first.pendingAction=false;
  first.pendingButton=false;
  first.pendingWheel=false;
  blockPointer=-1;
  first.role=Role::Gesture;
  auto touch=second;
  touch.role=Role::Gesture;
  touches[pointer]=touch;
  movePointer=-1;
  lookPointer=-1;
  moveAxis=PointF();
  lookDelta=Point();
  for(size_t i=0;i<4;++i) setDirection(Command(i),false);
  update();
  return true;
  }

void TouchInput::updateGesture() {
  if(gestureFired || gestureFirst<0 || gestureSecond<0) return;
  const auto& first=touches.at(gestureFirst);
  const auto& second=touches.at(gestureSecond);
  const auto a=first.last-first.anchor, b=second.last-second.anchor;
  const float threshold=float(std::max(48,std::min(w(),h())/18));
  const auto elapsed=Application::tickCount()-gestureStarted;
  const int horizontal=TwoFingerSwipe::horizontalDirection(float(a.x),float(a.y),float(b.x),float(b.y),threshold,elapsed);
  if(horizontal!=0) {
    gestureFired=true;
    command(horizontal<0 ? Command::HealthPotion : Command::ManaPotion,true);
    return;
    }
  // Vertical gestures use one side's movement/view meaning; potion swipes may span both sides.
  if((first.anchor.x<w()/2)!=(second.anchor.x<w()/2)) return;
  const int direction=TwoFingerSwipe::direction(float(a.x),float(a.y),float(b.x),float(b.y),threshold,
                                               elapsed);
  if(direction==0) return;
  gestureFired=true;
  if(first.anchor.x>=w()/2) {
    if(direction<0) command(Command::FirstPerson,true);
    else {
      gestureLookBehind=true;
      command(Command::LookBehind,true);
      }
    }
  else command(direction<0 ? Command::SneakOff : Command::SneakOn,true);
  }

void TouchInput::releaseGesture() {
  if(gestureLookBehind) {
    gestureLookBehind=false;
    command(Command::LookBehind,false);
    }
  }

float TouchInput::tapSlop() const {
  return float(std::max(24,std::min(w(),h())/30));
  }

void TouchInput::captureTap(int pointer, const Touch& touch) {
  releaseGesture();
  gestureFirst=-1;
  gestureSecond=-1;
  gestureFired=false;
  tapCaptured=true;
  touches[pointer]=touch;
  for(auto& [id,held]:touches) {
    if(held.role==Role::Button && held.actionSent)
      command(held.command,false);
    held.actionSent=false;
    held.pendingAction=false;
    held.pendingButton=false;
    held.pendingWheel=false;
    held.role=Role::MultiTap;
    }
  blockPointer=-1;
  movePointer=-1;
  lookPointer=-1;
  moveAxis=PointF();
  lookDelta=Point();
  for(size_t i=0;i<4;++i) setDirection(Command(i),false);
  update();
  }

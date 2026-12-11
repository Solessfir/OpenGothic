#pragma once

#include <Tempest/Texture2d>
#include <Tempest/Widget>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "utils/multifingertap.h"
#include "utils/touchadjustment.h"

namespace Tempest { class Painter; }

class TouchInput : public Tempest::Widget {
  public:
    enum class Command : uint8_t {
      Up,
      Down,
      Left,
      Right,
      Accept,
      Back,
      Jump,
      Weapon,
      Inventory,
      LockTarget,
      TapAccept,
      Block,
      SneakOn,
      SneakOff,
      FirstPerson,
      LookBehind,
      QuickSave,
      QuickLoad,
      DeleteSave,
      Keyboard,
      Console,
      HealthPotion,
      ManaPotion,
      Bow,
      Stats,
      Journal,
      StrafeLeft,
      StrafeRight,
      };

    using CommandHandler = std::function<void(Command,bool)>;
    enum class WheelPhase : uint8_t { Begin, Move, Apply, Cancel };
    using WheelHandler = std::function<bool(Command,WheelPhase,Tempest::Point)>;
    using AdjustmentHandler = std::function<void(int)>;
    enum class ItemPhase : uint8_t { Begin, Move, Hold, Tap, Release, Cancel };
    using ItemHandler = std::function<bool(ItemPhase,Tempest::Point)>;

    explicit TouchInput(CommandHandler command, WheelHandler wheel, AdjustmentHandler adjust);

    void            paintEvent(Tempest::PaintEvent& e) override;
    void            resizeEvent(Tempest::SizeEvent& e) override;
    void            mouseDownEvent(Tempest::MouseEvent& e) override;
    void            mouseDragEvent(Tempest::MouseEvent& e) override;
    void            mouseUpEvent(Tempest::MouseEvent& e) override;

    void            setTouchEnabled(bool enabled);
    std::function<void()> onTouchStarted;
    std::function<void(Tempest::Point)> onTap;
    // Touches on inventory cells; Begin returns whether the touch landed on one
    ItemHandler     onItemTouch;
    void            setGesturesEnabled(bool enabled);
    void            setSaveDeleteEnabled(bool enabled);
    void            setMenuKeyboardEnabled(bool enabled);
    void            setAnalogMovement(bool enabled);
    void            setSwimming(bool enabled) { swimming = enabled; }
    void            setClassicAction(bool held);
    void            setDebugOverlay(bool enabled);
    // Opacity 0 draws nothing; the buttons still work
    void            setButtonStyle(bool labels, float opacity);
    void            setMenuOpen(bool open);
    void            setDocumentOpen(bool open);
    void            setButtonsHidden(bool hidden);
    void            setDebugLeftInset(int inset);
    void            setDebugSafeArea(Tempest::Rect area);
    // The buttons stay clear of a camera cutout: the left column lines up with the FPS text at left,
    // and the right side starts at the safe area's edge.
    void            setSafeEdges(int left, int right);
    void            setMenuAdjustment(bool enabled);
    void            setLockPicking(bool enabled);
    void            setTransformed(bool enabled);
    void            setTransformSpell(bool enabled);
    void            setInventoryNavigation(bool enabled);
    void            setDebugContext(bool classicCombat, bool uiActive, bool canLock, bool locked, bool canBlock);
    void            tick();
    Tempest::PointF movementAxis() const;
    Tempest::Point  takeLookDelta();
    bool            isLooking() const;
    void            cancelWheel();
    // The HUD editor: buttons are dragged, tapped to resize and held to hide, the game gets no input meanwhile
    void            setLayoutEditing(bool enabled);
    bool            isLayoutEditing() const { return layoutEditing; }
    void            setLayout(std::string_view layout);
    std::function<void(std::string_view)> onLayoutDone;

  private:
    int debugLeftInset = 0;
    int leftEdge  = 0;
    int rightEdge = 0;
    Tempest::Rect debugSafeArea;

    enum class Role : uint8_t {
      Move,
      Look,
      Adjust,
      Button,
      Gesture,
      MultiTap,
      Item,
      };

    struct Touch {
      Role           role = Role::Look;
      Tempest::Point anchor;
      Tempest::Point last;
      Command        command = Command::Accept;
      uint64_t       pressedAt = 0;
      bool           pendingAction = false;
      bool           pendingButton = false;
      bool           actionSent = false;
      bool           pendingWheel = false;
      bool           wheelMoved = false;
      bool           moved = false;
      bool           held = false;
      };

    void updateMovement(const Tempest::Point& pos);
    void setDirection(Command command, bool pressed);
    void reset();
    void startWheel(int pointer);
    void moveWheel(Touch& touch, Tempest::Point pos);
    void adjustValue(Touch& touch, Tempest::Point pos);
    bool tryGesture(int pointer, const Touch& touch);
    void updateGesture();
    bool gestureActive() const { return gestureFirst>=0 || gestureSecond>=0; }
    void releaseGesture();
    void captureTap(int pointer, const Touch& touch);
    float tapSlop() const;
    int  movementRadius() const;
    struct ButtonShape {
      Tempest::PointF center;
      float           radius = 0;
      };
    ButtonShape buttonShape(size_t index) const;
    float       layoutUnit() const;
    float       leftLimit() const;
    float       rightLimit() const;
    bool buttonShown(size_t index) const;
    int  buttonAt(Tempest::Point pos) const;
    bool buttonPressed(Command command) const;
    bool blockVisible() const;
    void drawControls(Tempest::Painter& p);
    void drawDebug(Tempest::Painter& p);

    static constexpr Command Buttons[] = {Command::Back,Command::Inventory,Command::Jump,Command::Weapon,Command::Accept,Command::Block,
                                          Command::QuickSave,Command::QuickLoad,Command::Bow,Command::HealthPotion,Command::ManaPotion,
                                          Command::Stats,Command::Journal,Command::StrafeLeft,Command::StrafeRight};
    static constexpr int     ButtonSizes[] = {70,85,100,120,140}; // percent, cycled by a tap
    static constexpr int     MinSize = 60;
    static constexpr int     MaxSize = 160;

    struct ButtonPlace {
      float x      = -1; // a fraction of the width and height, negative for the default place
      float y      = -1;
      int   size   = 100;
      bool  hidden = false;
      };

    bool          canHide(size_t index) const;
    static bool   hiddenByDefault(size_t index);
    void          resetPlaces();
    auto          layoutString() const -> std::string;
    Tempest::Rect editorButton(bool done) const;
    void          editDown(Tempest::MouseEvent& e);
    void          editDrag(Tempest::MouseEvent& e);
    void          editUp(Tempest::MouseEvent& e);
    void          editPinch();
    void          drawEditor(Tempest::Painter& p);
    static constexpr float DirectionThreshold = 0.35f;
    static constexpr uint64_t ActionHoldMs = 180;
    static constexpr uint64_t WheelHoldMs = 400;
    static constexpr uint64_t ItemHoldMs = 450;

    CommandHandler command;
    WheelHandler wheel;
    AdjustmentHandler adjustment;
    TouchAdjustment adjustmentDrag;
    int             adjustmentPointer = -1;
    bool            menuAdjustment = false;
    std::unordered_map<int,Touch> touches;
    Tempest::PointF moveAxis;
    Tempest::Point  lookDelta;
    int             movePointer = -1;
    int             lookPointer = -1;
    int             blockPointer = -1;
    int             wheelPointer = -1;
    int             gestureFirst = -1;
    int             gestureSecond = -1;
    uint64_t        gestureStarted = 0;
    bool            gestureFired = false;
    bool            gestureLookBehind = false;
    bool            gesturesEnabled = false;
    MultiFingerTap  multiTap;
    bool            tapCaptured = false;
    bool            saveDeleteEnabled = false;
    bool            menuKeyboardEnabled = false;
    bool            touchEnabled = true;
    bool            analogMovement = false;
    bool            swimming = false;
    bool            debugOverlay = false;
    bool            buttonLabels = true;
    float           buttonOpacity = 1.f;
    bool            menuOpen = false;
    bool            documentOpen = false;
    bool            buttonsHidden = false;
    ButtonPlace     places[std::size(Buttons)];
    bool            layoutEditing = false;
    int             editPointer = -1;
    int             editButton = -1;
    Tempest::Point  editAnchor;
    Tempest::Point  editLast;
    int             pinchPointer = -1;
    Tempest::Point  pinchLast;
    float           pinchDistance = 0;
    int             pinchSize = 0;
    uint64_t        editPressedAt = 0;
    bool            editMoved = false;
    bool            editHeld = false;
    float           snapGuideX = -1.f;
    float           snapGuideY = -1.f;
    std::vector<Tempest::Texture2d> textures;
    bool            classicCombat = true;
    bool            classicAction = false;
    bool            uiActive = false;
    bool            lockPicking = false;
    bool            transformed = false;
    bool            transformSpell = false;
    bool            canLock = false;
    bool            targetLocked = false;
    bool            canBlock = false;
    bool            directions[4] = {};
    bool            inventoryNavigation = false;
    uint64_t        directionRepeat[4] = {};
  };


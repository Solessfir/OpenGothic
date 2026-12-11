#include "camera.h"

#include <Tempest/Application>

#include "world/objects/npc.h"
#include "world/objects/interactive.h"
#include "world/world.h"
#include "game/definitions/cameradefinitions.h"
#include "graphics/mesh/animmath.h"
#include "game/serialize.h"
#include "utils/gthfont.h"
#include "utils/dbgpainter.h"
#include "gothic.h"

#include "utils/string_frm.h"
#include "utils/cameramath.h"

using namespace Tempest;

static float angleMod(float a) {
  a = std::fmod(a,360.f);
  if(a<-180.f)
    a+=360.f;
  if(a>180.f)
    a-=360.f;
  return a;
  }
/*
static Vec3 angleMod(Vec3 a) {
  a.x = angleMod(a.x);
  a.y = angleMod(a.y);
  a.z = angleMod(a.z);
  return a;
  }*/

static zenkit::Quat fromAngles(Vec3 angles) {
  float roll  = float(angles.x*M_PI)/180.f;
  float yaw   = float(angles.y*M_PI)/180.f;
  float pitch = 0.f;

  float cr = std::cos(roll  * 0.5f);
  float sr = std::sin(roll  * 0.5f);
  float cp = std::cos(pitch * 0.5f);
  float sp = std::sin(pitch * 0.5f);
  float cy = std::cos(yaw   * 0.5f);
  float sy = std::sin(yaw   * 0.5f);

  zenkit::Quat q;
  q.w = cr * cp * cy + sr * sp * sy;
  q.x = sr * cp * cy - cr * sp * sy;
  q.y = cr * sp * cy + sr * cp * sy;
  q.z = cr * cp * sy - sr * sp * cy;

  return q;
  }

static Vec3 toAngles(zenkit::Quat q) {
  float roll, pitch, yaw;

  // roll (x-axis rotation)
  float sinr_cosp = 2 * (q.w * q.x + q.y * q.z);
  float cosr_cosp = 1 - 2 * (q.x * q.x + q.y * q.y);
  roll = std::atan2(sinr_cosp, cosr_cosp);

  // pitch (y-axis rotation)
  float sinp = std::sqrt(1 + 2 * (q.w * q.y - q.x * q.z));
  float cosp = std::sqrt(1 - 2 * (q.w * q.y - q.x * q.z));
  pitch = 2.f * std::atan2(sinp, cosp) - float(M_PI / 2.0);

  // yaw (z-axis rotation)
  float siny_cosp = 2 * (q.w * q.z + q.x * q.y);
  float cosy_cosp = 1 - 2 * (q.y * q.y + q.z * q.z);
  yaw = std::atan2(siny_cosp, cosy_cosp);

  return Vec3(roll,yaw,pitch)*float(180.f/M_PI);
  }

const float Camera::minLength = 0.0001f;

Camera::Camera() {
  }

void Camera::reset() {
  reset(Gothic::inst().player());
  }

void Camera::reset(const Npc* pl) {
  const auto& def = cameraDef();
  inter.heightOffset.reset();
  // a new world or a respawn needs every shadow cascade drawn again
  for(auto& h:heldShadow)
    h.valid = false;

  userRange    = (def.best_range - def.min_range)/(def.max_range - def.min_range);
  state.range  = userRange*(def.max_range-def.min_range)+def.min_range;
  state.target = pl ? pl->cameraBone() : Vec3();

  state.spin.x  = 0;
  state.spin.y  = pl ? pl->rotation() : 0;
  state.spin   += Vec3(def.best_elevation,
                       def.best_azimuth,
                       def.best_rot_z);

  tickThirdPerson(-1.f);
  }

void Camera::save(Serialize &s) {
  s.write(state.range, state.spin, state.target);
  s.write(inter.target, inter.rotOffset);
  s.write(origin,angles,veloTrans);
  s.write(userRange);
  }

void Camera::load(Serialize &s, Npc* pl) {
  reset(pl);
  if(s.version()<55)
    return;
  s.read(state.range, state.spin, state.target);
  s.read(inter.target, inter.rotOffset);
  s.read(origin,angles,veloTrans);
  s.read(userRange);
  inter.heightOffset.reset();
#if defined(__ANDROID__)
  inter.range=state.range;
  inter.restoreFraming=true;
#endif
  }

void Camera::changeZoom(int delta) {
  if(fpEnable)
    return;
  if(delta>0)
    userRange-=0.02f; else
    userRange+=0.02f;
  userRange = std::max(0.f,std::min(userRange,1.f));
  }

void Camera::setZoom(float zoom) {
  userRange = std::clamp(zoom,0.f,1.f);
  }

void Camera::setViewport(uint32_t w, uint32_t h) {
  const float fov = Gothic::options().cameraFov;
  proj.perspective(fov, float(w)/float(h), zNear(), zFar());

  // NOTE: usually depth bouds are from 0.95 to 1.0, resilting into ~805675 discrete values
  static float l = 0.951978f, r = 1;
  auto il = reinterpret_cast<uint32_t&>(l);
  auto ir = reinterpret_cast<uint32_t&>(r);
  auto diff = ir-il;
  (void)diff;

  vpWidth   = w;
  vpHeight  = h;
  depthNear = 0;
  }

float Camera::zNear() const {
  static float near = 10.f;
  return near;
  }

float Camera::zFar() const {
  static float far = 100000.0f;
  return far;
  }

void Camera::rotateLeft(uint64_t dt) {
  implMove(KeyEvent::K_Q,dt);
  }

void Camera::rotateRight(uint64_t dt) {
  implMove(KeyEvent::K_E,dt);
  }

void Camera::moveForward(uint64_t dt) {
  implMove(KeyEvent::K_W,dt);
  }

void Camera::moveBack(uint64_t dt) {
  implMove(KeyEvent::K_S,dt);
  }

void Camera::moveLeft(uint64_t dt) {
  implMove(KeyEvent::K_A,dt);
  }

void Camera::moveRight(uint64_t dt) {
  implMove(KeyEvent::K_D,dt);
  }

void Camera::setMode(const Camera::Mode m) {
  if(camMod == m)
    return;
  inter.heightOffset.reset();

  auto isRegular = [](const Camera::Mode m){
    return m==Normal || m==Inventory || m==Melee || m==Ranged || m==Magic;
    };

  const bool reset = !(isRegular(camMod) && isRegular(m));
  const float previousPitch=state.spin.x;
  const Vec3  previousSpin =state.spin;
  // Camera-directed swimming dives by looking down, so the dive must not snap the view back.
  const bool keepWaterPitch = camMod==Swim && m==Dive && Gothic::settingsGetI("GAME","cameraSwimming")!=0;
  // Surfacing blends from the dive view in tickThirdPerson instead of snapping to the swim camera.
  const bool  surfacing     = camMod==Dive && m==Swim;
  const float previousRange = state.range;
  surfaceBlend = false;
  if(camMod==Mode::Cutscene) {
    state.spin   = angles;
    state.target = origin;
    inter.target = origin;
    }

  camMod = m;

  if(camMarvinMod==M_Free || camMarvinMod==M_Freeze)
    return;

  if(camMod == Dialog)
    return; // already handled at dialogmenu

  if(camMod==Camera::FirstPerson) {
    if(auto pl = Gothic::inst().player()) {
      state.spin = Vec3(0, pl->rotation(), 0);
      }
    return;
    }

  const auto& def = cameraDef();

  if(reset) {
    state.range = def.best_range;
    if(def.max_range > def.min_range + 0.01f)
      userRange = (def.best_range - def.min_range)/(def.max_range - def.min_range); else
      userRange = 0;
    state.spin = Vec3(0);
    }

  if(auto pl = Gothic::inst().player()) {
    state.spin = Vec3(0, pl->rotation(), 0);
    }

  auto rotBest = Vec3(def.best_elevation,
                      def.best_azimuth,
                      def.best_rot_z);
  state.spin += rotBest;
  // Drawing or sheathing keeps the view; the distance blends in tickThirdPerson.
  if(!reset) state.spin=previousSpin;
  if(keepWaterPitch) state.spin.x=previousPitch;
  if(surfacing) {
    state.spin.x = previousPitch;
    state.range  = previousRange;
    surfaceBlend = true;
    }
  }

void Camera::setMarvinMode(Camera::MarvinMode nextMod) {
  if(camMarvinMod==nextMod)
    return;
  inter.heightOffset.reset();

  if(nextMod==M_Pinned) {
    const auto pl = Gothic::inst().player();

    auto      offset = origin;
    Matrix4x4 rotMat = pl!=nullptr ? pl->cameraMatrix(false) : Matrix4x4::mkIdentity();
    rotMat.inverse();
    rotMat.project(offset);

    pin.origin = offset;
    pin.spin   = angles;
    }
  else if(nextMod==M_Free) {
    state.spin   = angles;
    state.target = origin;
    inter.target = origin;
    }
  camMarvinMod = nextMod;
  }

bool Camera::isMarvin() const {
  return camMarvinMod!=M_Normal;
  }

bool Camera::isFree() const {
  return camMarvinMod==M_Free;
  }

bool Camera::isInWater() const {
  return inWater;
  }

bool Camera::isCutscene() const {
  return camMod==Camera::Mode::Cutscene;
  }

void Camera::setToggleEnable(bool e) {
  tgEnable = e;
  }

bool Camera::isToggleEnabled() const {
  return tgEnable;
  }

void Camera::setInertiaTargetEnable(bool e) {
  inertiaTarget = e;
  }

bool Camera::isInertiaTargetEnabled() const {
  return inertiaTarget;
  }

void Camera::setFirstPerson(bool fp) {
  if(fpEnable != fp)
    inter.heightOffset.reset();
  fpEnable = fp;
  }

bool Camera::isFirstPerson() const {
  return fpEnable;
  }

void Camera::setLookBack(bool lb) {
  if(lbEnable==lb)
    return;
  lbEnable = lb;
  }

void Camera::toggleDebug() {
  dbg = !dbg;
  }

void Camera::setSpin(const PointF &p) {
  state.spin = /*angleMod*/(Vec3(p.x,p.y,0));
  }

void Camera::setTarget(const Tempest::Vec3& pos) {
  state.target = pos;
  }

void Camera::setAngles(const Tempest::PointF& p) {
  angles = /*angleMod*/(Vec3(p.x,p.y,0));
  }

void Camera::setPosition(const Tempest::Vec3& pos) {
  origin = pos;
  }

void Camera::setDialogDistance(float d) {
  dlgRange = d;
  }

void Camera::onRotateMouse(const PointF& dpos) {
  if(dpos.x!=0.f)
    surfaceBlend = false;
  state.spin.x += dpos.x;
  state.spin.y += dpos.y;
  }

Matrix4x4 Camera::projective() const {
  auto ret = proj;
  if(auto w = Gothic::inst().world())
    w->globalFx()->morph(ret);
  return ret;
  }

Matrix4x4 Camera::viewShadowVsm(const Tempest::Vec3& ldir) const {
  return mkViewShadowVsm(inter.target,ldir);
  }

Matrix4x4 Camera::viewShadowVsmLwc(const Tempest::Vec3& ldir) const {
  return mkViewShadowVsm(inter.target-(origin+shake),ldir);
  }

Matrix4x4 Camera::mkViewShadowVsm(const Vec3& cameraPos, const Vec3& ldir) const {
  float smWidth    = 1024; // ~4 pixels per santimeter
  float smDepth    = 10*5120;

  float smWidthInv = 1.f/smWidth;
  float zScale     = 1.f/smDepth;

  auto up = std::abs(ldir.z)<0.999 ? Vec3(0,0,1) : Vec3(1,0,0);
  auto z  = ldir;
  auto x  = Vec3::normalize(Vec3::crossProduct(z, up));
  auto y  = Vec3::crossProduct(x, z);

  auto view = Matrix4x4 {
           x.x, y.x, z.x, 0,
           x.y, y.y, z.y, 0,
           x.z, y.z, z.z, 0,
             0,   0,   0, 1
         };
  view.transpose();
  {
    Matrix4x4 scale;
    scale.identity();
    scale.scale(smWidthInv, smWidthInv, zScale);
    scale.mul(view);
    view = scale;
  }
  view.translate(-cameraPos);

  {
    Matrix4x4 proj;
    proj.identity();
    proj.translate(0.f, 0.f, 0.5f);
    proj.mul(view);
    view = proj;
  }

  return view;
  }

Matrix4x4 Camera::viewShadow(const Vec3& lightDir, size_t layer) const {
  const auto a = shadowAnchor(lightDir,layer);
  return mkViewShadow(a.target,a.ldir,a.forward,Vec3(),layer);
  }

Matrix4x4 Camera::viewShadowLwc(const Tempest::Vec3& lightDir, size_t layer) const {
  // LWC space is centered on the shaken camera, like viewLwc()
  const Vec3 zero = origin+shake;
  if(coarseFarShadow && layer==1) {
    // Snapped on its own, a coarse step could round to another cell than the world matrix used for drawing
    auto m = viewShadow(lightDir,layer);
    m.translate(zero);
    return m;
    }
  const auto a    = shadowAnchor(lightDir,layer);
  return mkViewShadow(a.target-zero,a.ldir,a.forward,Vec3()-zero,layer);
  }

bool Camera::holdShadow(size_t layer, bool hold, const Vec3& ldir) {
  auto& h = heldShadow[layer];
  // after a teleport, a camera cut or a world change the cascade must cover the new view right away
  const bool cut = !h.valid || (h.anchor.target-inter.target).length()>500.f ||
                   Vec3::dotProduct(h.anchor.forward, shadowForward())<0.9f;
  h.held = hold && !cut;
  if(!h.held) {
    h.anchor = {inter.target, ldir, shadowForward()};
    h.valid  = true;
    }
  return h.held;
  }

Camera::ShadowAnchor Camera::shadowAnchor(const Vec3& ldir, size_t layer) const {
  if(layer<std::size(heldShadow) && heldShadow[layer].held)
    return heldShadow[layer].anchor;
  return {inter.target, ldir, shadowForward()};
  }

// The far cascade is centered a bit ahead of the camera, where most of the view is. The direction comes
// from the camera axes: unprojecting points near the far plane jittered it by float precision, which flipped
// the cascade between two texel steps every frame and made far shadows flicker while standing still.
Vec3 Camera::shadowForward() const {
  const auto rot = viewLwc();
  Vec3 forward = {rot.at(0,2), 0, rot.at(2,2)};
  const float len = forward.length();
  return len>0 ? forward/len : Vec3();
  }

// The cascades stay fixed to the world and move in whole texels, so turning or walking does not resample them
// and shadow edges stand still.
Matrix4x4 Camera::mkViewShadow(const Vec3& cameraPos, const Vec3& lightDir, const Vec3& forward, const Vec3& worldZero, size_t layer) const {
  // The sun moves every frame; any change of the projection resamples every shadow edge, which flickers on
  // walls the sun grazes. It moves about 0.06 degrees per second, so steps of 0.2 degrees come every few seconds.
  const float sunStep = 0.2f*float(M_PI)/180.f;
  const float ldirLen = lightDir.length();
  const float az   = std::round(std::atan2(lightDir.z, lightDir.x)/sunStep)*sunStep;
  const float el   = std::round(std::asin(std::clamp(lightDir.y/std::max(ldirLen,1e-6f), -1.f, 1.f))/sunStep)*sunStep;

  Vec3  ldir = Vec3(std::cos(el)*std::cos(az), std::sin(el), std::cos(el)*std::sin(az));
  float eps  = 0.005f;
  if(std::abs(ldir.y)<eps) {
    float k = (1.f-eps*eps)/std::sqrt(ldir.x*ldir.x + ldir.z*ldir.z);
    ldir.y = (ldir.y<0) ? -eps : eps;
    ldir.x *= k;
    ldir.z *= k;
    }

  const bool  coarse   = coarseFarShadow && layer==1;
  const float smWidth  = (layer==0) ? 2048 : 2*5120;
  const float smDepth  = (layer==0) ? 5120 : 5120*5;
  // the near cascade and cached far cascade stay centered on the player, so turning does not move their border
  const float ahead    = (layer==0 || coarse) ? 0.f : 0.3f;
  const float snapGrid = 256; // every shadow map resolution in use is a multiple of it

  Matrix4x4 view;
  view.identity();
  view.rotate(-90, 1, 0, 0);     // +Y -> -Z
  view.scale(1.f/smWidth, 1.f/smDepth, 1.f/smWidth);
  view.translate(cameraPos);
  view.scale(-1,-1,-1);

  // oblique projection along the sun onto the ground
  view.set(1,0, (ldir.x/std::abs(ldir.y))/smWidth);
  view.set(1,1, (ldir.z/std::abs(ldir.y))/smWidth);

  Vec3 center = cameraPos + forward*(smWidth*ahead);
  Vec3 cam    = cameraPos;
  Vec3 zero   = worldZero;
  view.project(center);
  view.project(cam);
  view.project(zero);

  // keep the world origin on the texel grid
  const float step   = coarse ? 2.f/8.f : 2.f/snapGrid;
  Vec3 shift = zero - center;
  shift.x = std::round(shift.x/step)*step - shift.x;
  shift.y = std::round(shift.y/step)*step - shift.y;
  // the depth range follows the camera in steps of 1/64 of it, relative to the world origin like the texel grid
  float depth = 0.5f - cam.z;
  if(coarse)
    depth = std::round((depth + zero.z)*64.f)/64.f - zero.z;

  Matrix4x4 proj;
  proj.identity();
  proj.translate(shift.x - center.x, shift.y - center.y, depth);
  proj.mul(view);
  return proj;
  }

Camera::ListenerPos Camera::listenerPosition() const {
  auto vp = viewProj();
  vp.inverse();

  ListenerPos pos;
  pos.up    = Vec3(0,1,0);
  pos.front = Vec3(0,0,1);
  pos.pos   = Vec3(0,0,0);
  vp.project(pos.up);
  vp.project(pos.front);
  vp.project(pos.pos);

  pos.up    = Vec3::normalize(pos.up    - pos.pos);
  pos.front = Vec3::normalize(pos.front - pos.pos);
  return pos;
  }

const zenkit::ICamera& Camera::cameraDef() const {
  auto& camd = Gothic::cameraDef();
  if(camMod==Dialog)
    return camd.dialogCam();
  if(lbEnable)
    return camd.backCam();
  if(fpEnable && (camMod==Normal || camMod==Melee))
    return camd.fpCam();
  if(camMod==Normal) {
    return camd.stdCam();
    }
  if(camMod==Inventory)
    return camd.inventoryCam();
  if(camMod==Melee)
    return camd.meleeCam();
  if(camMod==Ranged)
    return camd.rangeCam();
  if(camMod==Magic)
    return camd.mageCam();
  if(camMod==Swim)
    return camd.swimCam();
  if(camMod==Dive)
    return camd.diveCam();
  if(camMod==Fall)
    return camd.fallCam();
  if(camMod==Mobsi) {
    std::string_view tag = "", pos = "";
    if(auto pl = Gothic::inst().player())
      if(auto inter = pl->interactive()) {
        tag = inter->schemeName();
        pos = inter->posSchemeName();
        }
    return camd.mobsiCam(tag,pos);
    }
  if(camMod==Death)
    return camd.deathCam();
  return camd.stdCam();
  }

void Camera::implMove(Tempest::Event::KeyType key, uint64_t dt) {
  float dpos      = float(dt);
  float dRot      = dpos/15.f;
  float k         = float(M_PI/180.0);
  float s         = std::sin(-angles.y*k), c=std::cos(-angles.y*k);
  float sx        = std::sin(angles.x*k);
  float cx        = std::cos(angles.x*k);

  if(key==KeyEvent::K_A) {
    origin.x += dpos*s;
    origin.z += dpos*c;
    }
  if(key==KeyEvent::K_D) {
    origin.x -= dpos*s;
    origin.z -= dpos*c;
    }
  if(key==KeyEvent::K_W) {
    origin.x += dpos*c*cx;
    origin.z -= dpos*s*cx;
    origin.y -= dpos*sx;
    }
  if(key==KeyEvent::K_S) {
    origin.x -= dpos*c*cx;
    origin.z += dpos*s*cx;
    origin.y += dpos*sx;
    }
  if(key==KeyEvent::K_Q)
    state.spin.y += dRot;
  if(key==KeyEvent::K_E)
    state.spin.y -= dRot;
  }

Vec3 Camera::followTarget(Vec3 pos, Vec3 dest, float dtF) {
  auto dp  = (dest-pos);
  auto len = dp.length();

  if(dtF<=0.f) {
    return dest;
    }

  if(len<=minLength) {
    return dest;
    }

  // no idea how it trully meant to work in vanilla game
  if(inertiaTarget) {
    static float mul11 = 8.f;
    static float mul12 = 2.f;

    veloTrans = veloTrans+(dp-veloTrans)*std::min(1.f, mul11*dtF);
    pos += veloTrans*std::min(1.f, mul12*dtF);
    return pos;
    } else {
    static float mul21 = 3.f;

    veloTrans = dp;
    pos += veloTrans*std::min(1.f, mul21*dtF);
    return pos;
    }

  /*
    {
    auto diff = dp*k;
    float speed = diff.length()/dtF;
    static float prevSpeed = 0;

    if(false && speed > 1.f)
      Log::i("speed: ", speed, "delta: ", std::abs(prevSpeed-speed));
    prevSpeed = speed;
    }
  */

  return pos;
  }

Tempest::Vec3 Camera::followTrans(Vec3 pos, Tempest::Vec3 dest, float dtF, float velo) {
  if(dtF<0)
    return dest;

  /*
  static uint64_t time = 0;
  if((dest-pos).length()<1 || velo==0) {
    auto tx = Tempest::Application::tickCount();
    if(velo>0)
      Log::d("time = ", tx-time);
    time = tx;
    }
  */
  static float k = 0.25f;
  return pos + (dest-pos)*std::min(1.f, k*velo*dtF);
  }

Tempest::Vec3 Camera::followRot(Vec3 spin, Tempest::Vec3 dest, float dtF, float velo) {
  if(dtF<0.f)
    return dest;

#if 1
  const zenkit::Quat sx = fromAngles(spin);
  const zenkit::Quat dx = fromAngles(dest);

  const zenkit::Quat s  = slerp(sx, dx, std::min(1.f, dtF*velo));
  return toAngles(s);
#else
  const zenkit::Quat d = fromAngles(dest);
  return toAngles(d);
#endif
  }

void Camera::followAng(Vec3& spin, Vec3 dest, float dtF) {
  const auto& def = cameraDef();
  followAng(spin.x, dest.x, def.velo_rot, dtF);
  followAng(spin.y, dest.y, def.velo_rot, dtF);
  }

void Camera::followAng(float& ang, float dest, float speed, float dtF) {
  float da    = angleMod(dest-ang);
  float shift = da*std::min(1.f, speed*dtF);
  if(std::abs(da)<=0.0001f || dtF<0.f) {
    ang = dest;
    return;
    }
  ang += shift;
  }

void Camera::tick(uint64_t dt) {
  if(Gothic::inst().isPause() || (camMarvinMod==M_Freeze && camMod!=Dialog))
    return;

  if(isCutscene()) {
    return; // handle pass thru water ?
    }

  const float dtF = float(dt)/1000.f;

  {
    const auto& def = cameraDef();
    state.range = def.min_range + (def.max_range-def.min_range)*userRange;
    // Combat cameras are closer in the scripts; keep at least the exploration distance to see more of the fight.
    if(camMod==Melee || camMod==Ranged || camMod==Magic) {
      const auto& normal = Gothic::cameraDef().stdCam();
      state.range = std::max(state.range, normal.min_range + (normal.max_range-normal.min_range)*userRange);
      }
  }

  // normalize angles in -180..180 range, for convinience
  // dst.spin = angleMod(dst.spin);
  // src.spin = angleMod(src.spin);

#if defined(__ANDROID__)
  if(inter.restoreFraming && camMarvinMod==M_Normal) {
    // Resolve the loaded input angles and current gameplay preset before presenting a frame.
    // A saved menu camera position must not visibly fly into the mobile framing after loading.
    if(camMod==Camera::FirstPerson) tickFirstPerson(-1.f);
    else tickThirdPerson(-1.f);
    veloTrans=Vec3();
    inter.restoreFraming=false;
    }
#endif
  auto prev = origin;

  switch (camMarvinMod) {
    case M_Normal: {
      if(camMod==Camera::FirstPerson) {
        tickFirstPerson(dtF);
        }
      else {
        tickThirdPerson(dtF);
        }
      break;
      }
    case M_Freeze: {
      // nope
      break;
      }
    case M_Free: {
      inter.target = origin;
      angles       = followRot(angles, state.spin, dtF, 10.f);
      break;
      }
    case M_Pinned: {
      const auto pl     = Gothic::inst().player();
      const auto rotMat = pl!=nullptr ? pl->cameraMatrix(false) : Matrix4x4::mkIdentity();

      auto offset = pin.origin;
      rotMat.project(offset);
      origin       = offset;
      inter.target = offset;
      angles       = pin.spin;
      break;
      }
    }

  if(auto w = Gothic::inst().world()) {
    Vec3 sh;
    w->globalFx()->shake(sh);
    shake = shake + (sh-shake)*std::min(1.f, dtF*1000.f);
    }

  {
    //NOTE: in vanilla output of velocity is garbage in general, but zero for static camera
    targetVelo = (origin - prev).length()/dtF;
  }

  auto world = Gothic::inst().world();
  if(world!=nullptr) {
    auto  pl     = isFree() ? nullptr : world->player();
    auto& physic = *world->physic();

    if(pl!=nullptr && pl->isSwim()) {
      // The swimmer stays at the surface while the orbit camera can dip below it at any pitch.
      auto to = origin;
      to.y = std::max(origin.y, world->view()->bbox().second.y);
      auto cave = physic.ray(origin, to);
      if(cave.hasCol) {
        to = cave.v;
        }
      // The water surface mesh has gaps under overhangs, so a camera below the swimmer's surface is still
      // underwater when it shares the swimmer's water: no rock and no water surface in between.
      inWater = (cave.hasCol && angles.x < -0.f) || physic.cameraRay(origin, to).waterCol % 2;
      }
    else if(pl!=nullptr && (pl->isInAir() || pl->isJump()) && !pl->isDead()) {
      // NOTE: not quite correct
      inWater = physic.cameraRay(inter.target, origin).waterCol % 2;
      }
    else {
      // NOTE: find a way to avoid persistent tracking
      inWater = inWater ^ (physic.cameraRay(prev, origin).waterCol % 2);
      }
    }
  }

void Camera::tickFirstPerson(float /*dtF*/) {
  inter.heightOffset.reset();
  const auto pl     = Gothic::inst().player();
  const auto rotMat = pl!=nullptr ? pl->cameraMatrix(true) : Matrix4x4::mkIdentity();

  state.spin   = clampRotation(state.spin);
  inter.target = state.target;

  Vec3 offset = {0,0,20};
  rotMat.project(offset);
  origin = offset;
  angles = state.spin;
  }

float Camera::followSpeed() const {
  if(camMarvinMod==M_Normal && (camMod==Normal || camMod==Melee || camMod==Ranged || camMod==Magic)) {
    const float speed=Gothic::settingsGetF("GAME","cameraFollowSpeed");
    return std::isfinite(speed) ? std::clamp(speed,0.25f,4.f) : 2.f;
    }
  return 1.f;
  }

void Camera::tickThirdPerson(float dtF) {
  const auto& def = cameraDef();
  const float followDt=dtF*followSpeed();

  auto mkRotMatrix = [this](Vec3 spin){
    auto view = Camera::mkRotation(spin);
    view.inverse();
    return view;
    };

  auto  targetOffset = Vec3(def.target_offset_x,
                            def.target_offset_y,
                            def.target_offset_z);
  auto  rotOffsetDef = Vec3(def.rot_offset_x,
                            def.rot_offset_y,
                            def.rot_offset_z);
  auto  range        = (camMod==Dialog) ? dlgRange : state.range*100.f;
  auto  target       = state.target;

  if(camMod==Dialog) {
    // TODO: DialogCams.zen
    inter.target    = state.target;
    inter.rotOffset = Vec3(0);
    }

  if(surfaceBlend) {
    const float blend = dtF<=0.f ? 1.f : -std::expm1(-dtF/0.5f);
    state.spin.x += (def.best_elevation-state.spin.x)*blend;
    state.range  += (def.best_range    -state.range )*blend;
    if(std::abs(def.best_elevation-state.spin.x)<0.5f && std::abs(def.best_range-state.range)<0.01f)
      surfaceBlend = false;
    }

  if(camMod!=Dialog) {
    state.spin      = clampRotation(state.spin);
    inter.rotOffset = followRot(inter.rotOffset, rotOffsetDef, followDt, def.velo_rot);
    }

  auto orbitSpin=state.spin;
  const bool gameplay=camMod==Normal || camMod==Melee || camMod==Ranged || camMod==Magic;
  if(gameplay) {
    // Raise the camera along its orbit so the normal look-at points downward toward the player.
    // Keep the offset out of saved input angles to avoid accumulating it on reload.
    const bool combat=camMod==Melee || camMod==Ranged || camMod==Magic;
    const float elevation=Gothic::settingsGetF("GAME",combat ? "cameraCombatElevationOffset" : "cameraElevationOffset");
    const float desiredElevation=std::isfinite(elevation) ? std::clamp(elevation,0.f,30.f) : 0.f;
    // Blend framing changes separately from the faster movement follow and manual camera input.
    const float blend=dtF<=0.f ? 1.f : -std::expm1(-dtF/0.15f);
    inter.elevation+=(desiredElevation-inter.elevation)*blend;
    inter.range+=(state.range-inter.range)*blend;
    orbitSpin.x+=inter.elevation;
    range=inter.range*100.f;
    orbitSpin=clampRotation(orbitSpin);
    }
  else {
    inter.range=state.range;
    inter.elevation=0.f;
    }

  const auto pl         = Gothic::inst().player();
  const auto bs         = pl != nullptr ? pl->bodyStateMasked() : BS_NONE;
  const bool locomotion = bs == BS_STAND || bs == BS_WALK || bs == BS_RUN || bs == BS_SPRINT || bs == BS_SNEAK;
  if(gameplay && camMarvinMod == M_Normal && !fpEnable && pl != nullptr && locomotion && !pl->isInAir() &&
     !pl->isJump() && !pl->isJumpUp() && !pl->isFalling() && !pl->isSlide() && !pl->isSwim() && !pl->isDive() &&
     !pl->isJumpAnim() && !pl->isFlyAnim() &&
     pl->interactive()==nullptr && pl->isAiQueueEmpty() && !pl->world().isCutsceneLock()) {
    const float bodyY  = pl->position().y;
    const float offset = target.y - bodyY;
    const auto  sk     = pl->bBox();
    if(dtF<0.f || !inter.heightOffset || inter.heightPlayer!=pl || inter.heightSkeleton!=sk) {
      inter.heightOffset = offset;
      }
    else {
      inter.heightOffset = CameraMath::stabilizeHeight(*inter.heightOffset, offset, dtF);
      }
    inter.heightPlayer   = pl;
    inter.heightSkeleton = sk;
    // Filter the animated root offset while following the body's terrain height immediately.
    target.y = bodyY + *inter.heightOffset;
    }
  else {
    inter.heightOffset.reset();
    }

  // Inventory has its own composed view; gameplay pitch must not tilt that preset.
  // Keep the input pitch untouched so closing inventory restores the player's view.
  if(camMod==Inventory) orbitSpin.x=def.best_elevation;
  const auto rotOffsetMat = mkRotMatrix(orbitSpin);
  if(camMod!=Dialog) {
    rotOffsetMat.project(targetOffset);
    // vanilla clamps target-offset according to collision
    if(def.collision!=0) {
      targetOffset = calcCameraColision(target, targetOffset);
      }
    // and has leash-like follow for target+offset
    // ignores def.translate
    inter.target = followTarget(inter.target, target + targetOffset, followDt);
    }

  auto dir = Vec3{0,0,1};
  rotOffsetMat.project(dir);

  if(true && def.collision!=0) {
    auto rotation = calcLookAtAngles(inter.target + dir*range, inter.target, inter.rotOffset, state.spin);
    // testd in marvin: collision is calculated from offseted 'target', not from npc
    range = calcCameraColision(inter.target, dir, rotation, range);
    // NOTE: with range < 80, camera gradually moves up in vanilla
    // Camera-directed diving keeps the view direction near the floor, otherwise the swimmer would steer by the flip.
    const bool keepDiveView = camMod==Dive && Gothic::settingsGetI("GAME","cameraSwimming")!=0;
    if(range<80.f && !keepDiveView) {
      range      = 150; // also collision?!
      rotation.x = 80;
      rotation.y = state.spin.y;
      const auto rotOffsetMat = mkRotMatrix(rotation);
      dir = Vec3{0,0,1};
      rotOffsetMat.project(dir);
      }
    }

  if(def.translate!=0) {
    origin = followTrans(origin, inter.target + dir*range, (camMod!=Dialog ? followDt : -1.f), def.velo_trans);
    }

  angles = calcLookAtAngles(origin, inter.target, inter.rotOffset, state.spin);

  static bool dbg = false;
  if(dbg) {
    origin = state.target + targetOffset + dir*range;
    angles = calcLookAtAngles(origin, state.target, inter.rotOffset, state.spin);
    }
  }

float Camera::calcCameraColision(const Tempest::Vec3& target, const Tempest::Vec3& dir, const Tempest::Vec3& angles, float range) const {
  //static float minDist = 20;
  static float padding = 25;
  static int n = 1, nn=1;

  auto world = Gothic::inst().world();
  if(world==nullptr)
    return range;

  const auto origin = target + dir*range;

  Matrix4x4 vinv = projective();
  vinv.mul(mkView(origin,angles));
  vinv.inverse();

  auto& physic = *world->physic();
  auto  dview  = (origin - target);

  raysCasted = 0;
  float distM = range;
  for(int i=-1;i<=n;++i)
    for(int r=-n;r<=n;++r) {
      raysCasted++;
      float u = float(i)/float(nn),v = float(r)/float(nn);
      Tempest::Vec3 r1 = {u,v,depthNear};
      vinv.project(r1);
      auto dr = (r1 - target);
      dr = dr * (range+padding) / (dr.length()+0.00001f);

      auto rc = physic.ray(target, target+dr);
      if(!rc.hasCol)
        continue;

      auto  tr    = (rc.v - target);
      float dist1 = Vec3::dotProduct(dview,tr)/range;

      dist1 = std::max<float>(dist1-padding, 0);
      if(dist1<distM)
        distM = dist1;
      }

  return distM;
  }

Vec3 Camera::calcLookAtAngles(const Tempest::Vec3& origin, const Tempest::Vec3& target, const Vec3& rotOffset, const Vec3& defSpin) const {
  auto  sXZ   = (target - origin);

  float lenXZ = Vec2(sXZ.x,sXZ.z).length();
  float y0    = std::atan2(sXZ.z, sXZ.x)*180.f/float(M_PI);
  float x0    = std::atan2(sXZ.y, lenXZ)*180.f/float(M_PI);

  if(lenXZ < 4.f)
    y0 = defSpin.y;

  return Vec3(-x0,y0,0) - rotOffset;
  }

Vec3 Camera::calcCameraColision(const Tempest::Vec3& from, const Tempest::Vec3& dir) const {
  static float padding = 25;

  auto world = Gothic::inst().world();
  if(world==nullptr)
    return dir;

  const auto& physic = *world->physic();
  const auto  len    = dir.length() + padding;
  const auto  nrm    = Vec3::normalize(dir);

  auto rc = physic.ray(from, from+nrm*len);
  if(!rc.hasCol)
    return dir;

  return nrm*std::max(len*rc.hitFraction-padding, 0.f);
  }

Vec3 Camera::clampRotation(Tempest::Vec3 spin) {
  //NOTE: min elevation is zero for nomal camera. assume that it's ignored by vanilla
  float       maxElev = +85;
  float       minElev = -60;

  const auto pl = Gothic::inst().player();
  if(pl==nullptr)
    return spin;

  const auto plSpin = (Vec3{0,  pl->rotation(), 0});
  // Equivalent yaw angles must stay near the character before applying pitch limits.
  // Clamping an unwrapped yaw can turn a small boundary crossing into a half-turn.
  spin.y = CameraMath::yawNear(spin.y,plSpin.y);
  spin = spin - plSpin;

  spin.x = std::clamp(spin.x, minElev, maxElev);
  return (spin + plSpin);
  }

Matrix4x4 Camera::mkView(const Vec3& pos, const Vec3& spin) const {
  auto view = Matrix4x4::mkIdentity();
  view.scale(-1,-1,-1);

  view.mul(mkRotation(spin));
  view.translate(-pos);

  return view;
  }

Matrix4x4 Camera::mkRotation(const Vec3& spin) const {
  auto view = Matrix4x4::mkIdentity();
  view.rotateOX(spin.x);
  view.rotateOY(spin.y);
  view.rotateOZ(spin.z);
  view.rotateOY(90); // X forward
  return view;
  }

void Camera::debugDraw(DbgPainter& p) {
  if(!dbg)
    return;

  p.setPen(Color(0,1,0));
  p.drawLine(state.target, inter.target);
  p.drawLine(inter.target, origin);

  if(auto pl = Gothic::inst().player()) {
    float a  = pl->rotationRad()+float(M_PI*0.5);
    float c  = std::cos(a), s = std::sin(a);
    auto  ln = Vec3(c,0,s)*25.f;
    p.drawLine(inter.target-ln, inter.target+ln);
    }

  auto& fnt = Resources::font(1.0);
  int   y   = 300+fnt.pixelSize();

  string_frm buf("RaysCasted: ",raysCasted);
  p.drawText(8,y,buf); y += fnt.pixelSize();

  buf = string_frm("PlayerPos : ",state.target.x, ' ', state.target.y, ' ', state.target.z);
  p.drawText(8,y,buf); y += fnt.pixelSize();

  buf = string_frm("targetVelo : ",targetVelo);
  p.drawText(8,y,buf); y += fnt.pixelSize()*4;

  buf = string_frm("Range To Player : ", (inter.target-origin).length());
  p.drawText(8,y,buf); y += fnt.pixelSize();

  buf = string_frm("Azimuth : ", angleMod(angles.y-state.spin.y));
  p.drawText(8,y,buf); y += fnt.pixelSize();
  buf = string_frm("Elevation : ", inter.rotOffset.x+angles.x);
  p.drawText(8,y,buf); y += fnt.pixelSize();
  }

float Camera::azimuth() const {
  return angleMod(state.spin.y-angles.y);
  }

PointF Camera::spin() const {
  return PointF(state.spin.x,state.spin.y);
  }

Vec3 Camera::destTarget() const {
  return state.target;
  }

Matrix4x4 Camera::viewProj() const {
  Matrix4x4 ret=projective();
  ret.mul(view());
  return ret;
  }

Matrix4x4 Camera::view() const {
  return mkView(origin+shake, angles);
  }

Matrix4x4 Camera::viewLwc() const {
  return mkView(Vec3(0), angles);
  }

Matrix4x4 Camera::viewProjLwc() const {
  Matrix4x4 ret=projective();
  ret.mul(viewLwc());
  return ret;
  }

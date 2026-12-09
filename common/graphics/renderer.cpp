#include "renderer.h"

#include <Tempest/Application>
#include <Tempest/Color>
#include <Tempest/Fence>
#include <Tempest/Log>
#include <Tempest/StorageImage>
#include <cassert>
#include <cstring>
#include <limits>

#include "ui/inventorymenu.h"
#include "ui/videowidget.h"
#include "camera.h"
#include "commandline.h"
#include "gothic.h"
#include "world/objects/npc.h"
#include "physics/dynamicworld.h"
#include "utils/string_frm.h"

#include <AreaTex.h>
#include <SearchTex.h>

using namespace Tempest;

static const bool skyPathTrace = false;

static uint32_t nextPot(uint32_t x) {
  x--;
  x |= x >> 1;
  x |= x >> 2;
  x |= x >> 4;
  x |= x >> 8;
  x |= x >> 16;
  x++;
  return x;
  }

static float smoothstep(float edge0, float edge1, float x) {
  float t = std::min(std::max((x - edge0) / (edge1 - edge0), 0.f), 1.f);
  return t * t * (3.f - 2.f * t);
  };

static float linearstep(float edge0, float edge1, float x) {
  float t = std::min(std::max((x - edge0) / (edge1 - edge0), 0.f), 1.f);
  return t;
  };

static Size tileCount(Size sz, int s) {
  sz.w = (sz.w+s-1)/s;
  sz.h = (sz.h+s-1)/s;
  return sz;
  }

Renderer::Renderer() {
  auto& device = Resources::device();
  // Slot-mode Adreno spends far more time drawing the two shadow cascades, most of it in the far one,
  // so it alternates them (near every 2nd frame, far every 4th). Bindless Adreno 740+ uses mega-buffers
  // and matches Xclipse on depth passes, so it updates shadows every frame.
  shadowTurns.alternate = !Shaders::options().doBindless &&
                          std::string_view(device.properties().name).find("Adreno")!=std::string_view::npos;
#if defined(__ANDROID__)
  farStatic.enabled = true;
#endif

  static const TextureFormat sfrm[] = {
    TextureFormat::Depth16,
    TextureFormat::Depth24x8,
    TextureFormat::Depth32F,
    };

  for(auto& i:sfrm) {
    if(device.properties().hasDepthFormat(i) && device.properties().hasSamplerFormat(i)) {
      shadowFormat = i;
      break;
      }
    }

  static const TextureFormat zfrm[] = {
    TextureFormat::Depth32F,
    TextureFormat::Depth24x8,
    TextureFormat::Depth16,
    };
  for(auto& i:zfrm) {
    if(device.properties().hasDepthFormat(i) && device.properties().hasSamplerFormat(i)){
      zBufferFormat = i;
      break;
      }
    }

  // crappy rasbery-pi like hardware
  if(!device.properties().hasStorageFormat(sky.lutRGBAFormat))
    sky.lutRGBAFormat = Tempest::TextureFormat::RGBA8;
  if(!device.properties().hasStorageFormat(sky.lutRGBFormat))
    sky.lutRGBFormat = Tempest::TextureFormat::RGBA8;

  Log::i("GPU = ",device.properties().name);
  Log::i("Depth format = ", Tempest::formatName(zBufferFormat), " Shadow format = ", Tempest::formatName(shadowFormat));

  Gothic::inst().onSettingsChanged.bind(this,&Renderer::setupSettings);
  Gothic::inst().toggleGi  .bind(this, &Renderer::toggleGi);
  Gothic::inst().toggleVsm .bind(this, &Renderer::toggleVsm);
  Gothic::inst().toggleRtsm.bind(this, &Renderer::toggleRtsm);
  Gothic::inst().toggleShadowDebug.bind(this, &Renderer::toggleShadowDebug);

  Gothic::inst().togglePathtrace.bind(this, &Renderer::togglePathtrace);

  settings.giMethod         = Shaders::options().doGi;
  if(Shaders::options().doSoftwareShadow)
    settings.shadowMethod = ShadowMethod::SoftwareRayTracing;
  else if(Shaders::options().doVirtualShadow)
    settings.shadowMethod = ShadowMethod::VirtualShadowMap;
  settings.swrEnabled       = Shaders::options().swRenderingPreset>0;
  settings.swrtEnabled      = Shaders::options().doSoftwareRT;

  sky.sampler = Tempest::Sampler::bilinear();
  sky.sampler.vClamp = ClampMode::ClampToEdge;

  sky.cloudsLut     = device.image2d   (sky.lutRGBAFormat,  2,  1);
  sky.transLut      = device.attachment(sky.lutRGBFormat, 256, 64);
  sky.multiScatLut  = device.attachment(sky.lutRGBFormat,  32, 32);
#if defined(__ANDROID__)
  // Xclipse filters RGBA32F as nearest, which draws the sky in bands; half floats are precise enough for it
  const auto viewLutFormat = Tempest::TextureFormat::RGBA16F;
#else
  const auto viewLutFormat = Tempest::TextureFormat::RGBA32F;
#endif
  sky.viewLut       = device.attachment(viewLutFormat, 128, 64);
  sky.viewCldLut    = device.attachment(viewLutFormat, 512, 256);
  sky.irradianceLut = device.image2d(TextureFormat::RGBA32F, 3,2);

  setupSettings();
  }

Renderer::~Renderer() {
  Gothic::inst().onSettingsChanged.ubind(this,&Renderer::setupSettings);
  }

void Renderer::setupSettings() {
  const int shadowResolution = Gothic::settingsGetI("ENGINE", "shadowMapResolution");
  switch(shadowResolution) {
    case 0:
    case 256:
    case 512:
    case 1024:
    case 1536:
    case 2048:
      settings.shadowResolution = uint32_t(shadowResolution);
      break;
    default:
      // Missing, malformed and unsupported values retain the original shadow quality.
      settings.shadowResolution = 2048;
      break;
    }
  settings.zEnvMappingEnabled = Gothic::settingsGetI("ENGINE","zEnvMappingEnabled")!=0;
  settings.zCloudShadowScale  = Gothic::settingsGetI("ENGINE","zCloudShadowScale") !=0;
  settings.ssaoHalfResolution = Gothic::settingsGetI("ENGINE","ssaoHalfResolution")!=0;
#if defined(__ANDROID__)
  // full-resolution fog costs a lot on phones and looks the same
  settings.fogHalfResolution  = true;
#else
  settings.fogHalfResolution  = Gothic::settingsGetI("ENGINE","fogHalfResolution")==1;
#endif
  const float fadeDistance = Gothic::settingsGetF("ENGINE","cameraObstructionFadeDistance");
  settings.cameraObstructionDistance = Gothic::settingsGetI("ENGINE","cameraObstructionFade")!=0 && std::isfinite(fadeDistance)
                                      ? std::clamp(fadeDistance,50.f,500.f) : 0.f;
  settings.zFogRadial         = Gothic::settingsGetI("RENDERER_D3D","zFogRadial")!=0;
#if !defined(__ANDROID__)
  settings.sunShafts          = settings.zFogRadial;
  settings.softShadows        = true;
#endif
  {
    // wind
    settings.zWindEnabled = Gothic::settingsGetI("ENGINE","zWindEnabled")!=0;

    const float period  = Gothic::settingsGetF("ENGINE","zWindCycleTime");
    const float periodV = Gothic::settingsGetF("ENGINE","zWindCycleTimeVar");
    settings.windPeriod = uint64_t((period+periodV)*1000.f);
    if(settings.windPeriod<=0) {
      settings.windPeriod   = 1;
      settings.zWindEnabled = false;
      }
  }

  settings.zVidBrightness     = Gothic::settingsGetF("VIDEO","zVidBrightness");
  settings.zVidContrast       = Gothic::settingsGetF("VIDEO","zVidContrast");
  settings.zVidGamma          = Gothic::settingsGetF("VIDEO","zVidGamma");

  settings.sunSize            = Gothic::settingsGetF("SKY_OUTDOOR","zSunSize");
  settings.moonSize           = Gothic::settingsGetF("SKY_OUTDOOR","zMoonSize");
  if(settings.sunSize<=1)
    settings.sunSize = 200;
  if(settings.moonSize<=1)
    settings.moonSize = 400;

  settings.vidResIndex = Gothic::settingsGetF("INTERNAL","vidResIndex");
  settings.renderScale = settings.vidResIndex==0 ? 1.f : (settings.vidResIndex==1 ? 0.75f : 0.5f);
#if defined(__ANDROID__)
  settings.renderScale = float(std::clamp(Gothic::settingsGetI("ENGINE","renderScale"),50,100))/100.f;
  settings.vidResIndex = settings.renderScale==1.f ? 0 : 1;
#endif
  if(CommandLine::inst().renderScale()>0) {
    settings.renderScale = float(CommandLine::inst().renderScale())/100.f;
    settings.vidResIndex = settings.renderScale==1.f ? 0 : 1;
    }
  // Anti-aliasing: 0 off, 1-2 SMAA presets, 3 TAA, 4 FSR, 5 DLSS. The temporal ones need the motion vectors the
  // material shaders were built with. TAA cannot upscale, so it gives way to FSR below full resolution;
  // FSR and DLSS at full resolution are their native anti-aliasing (DLSS: DLAA).
  const int32_t aaArg    = CommandLine::inst().aaPreset();
  const int32_t aaChoice = Gothic::settingsGetI("ENGINE","antiAliasing");
  settings.aaPreset    = uint32_t(std::clamp(aaArg>=0 ? aaArg : std::min(aaChoice, 2), 0, int32_t(AaPreset::PRESETS_COUNT)-1));
  settings.aaEnabled   = (settings.aaPreset>0) && (settings.vidResIndex==0) && !shaders.motionVectors;
  settings.taaEnabled  = shaders.motionVectors && settings.vidResIndex==0 && aaChoice<4;
  settings.fsrEnabled  = shaders.motionVectors && !settings.taaEnabled;
  settings.dlss        = aaChoice==5;

  const int32_t rtShadowsArg = CommandLine::inst().rtShadows();
  const bool    rtShadowsOn  = rtShadowsArg>=0 ? rtShadowsArg>0 : Gothic::settingsGetI("ENGINE","rtShadows")!=0;
  settings.rtShadows = settings.softShadows && rtShadowsOn && Shaders::options().doRayQuery &&
                       Resources::device().properties().descriptors.nonUniformIndexing &&
                       settings.shadowMethod==ShadowMethod::ShadowMap && settings.shadowResolution>0;

  switch(settings.shadowMethod) {
    case ShadowMethod::None:
      shadow.directLightPso = &shaders.directLight;
      lights.directLightPso = &shaders.lights;
      break;
    case ShadowMethod::ShadowMap:
      if(settings.shadowResolution==0)
        shadow.directLightPso = &shaders.directLight;
      else if(settings.rtShadows)
        shadow.directLightPso = &shaders.directLightMask;
      else if(Shaders::options().doRayQuery)
        shadow.directLightPso = settings.softShadows ? &shaders.directLightMaskRq : &shaders.directLightRq;
      else
        shadow.directLightPso = settings.softShadows ? &shaders.directLightMask : &shaders.directLightSh;
      lights.directLightPso = Shaders::options().doRayQuery ? &shaders.lightsRq : &shaders.lights;
      break;
    case ShadowMethod::VirtualShadowMap:
      shadow.directLightPso = &shaders.vsmDirectLight;
      lights.directLightPso = &shaders.lightsVsm;
      break;
    case ShadowMethod::SoftwareRayTracing:
      shadow.directLightPso = &shaders.rtsmDirectLight;
      lights.directLightPso = Shaders::options().doRayQuery ? &shaders.lightsRq : &shaders.lights;
      break;
    }

  // the menu option, unless -gi or the debug toggle picked a method
  if(!CommandLine::inst().hasGiArg() && !settings.giToggled)
    settings.giMethod = Gothic::settingsGetI("ENGINE","globalIllumination")!=0 ? GiMethod::Ddgi : GiMethod::None;

  const auto gi = settings.giMethod;
  if(gi==GiMethod::Probes && Shaders::isGi1Supported() && Shaders::options().doRtScene) {
    settings.giMethod = GiMethod::Probes;
    }
  else if(gi==GiMethod::IrrC && Shaders::isGi2Supported() && Shaders::options().doRtScene) {
    settings.giMethod = GiMethod::IrrC;
    }
  else if(gi==GiMethod::Ddgi && Shaders::isGi1Supported() && Shaders::options().doRtScene) {
    settings.giMethod = GiMethod::Ddgi;
    }
  else {
    settings.giMethod = GiMethod::None;
    }

  if(settings.pathTraceEnabled && !Shaders::options().doRtScene)
    settings.pathTraceEnabled = false;

  resetSkyFog();
  resetShadowmap();
  logSettings();
  }

void Renderer::logSettings() const {
  const auto& props = Resources::device().properties();
  const int32_t dlssArg = CommandLine::inst().dlss();
  const bool ssaoHalf = settings.zCloudShadowScale && settings.ssaoHalfResolution && props.hasStorageFormat(TextureFormat::RG32F);
  Log::i("Graphics: GPU=",Resources::device().properties().name," scale=",settings.renderScale,
         " scene=",gbufDiffuse.w(),"x",gbufDiffuse.h(),
         " shadows=",settings.shadowResolution," SMAA=",settings.aaEnabled," TAA=",settings.taaEnabled,
         " temporal upscaler=",settings.fsrEnabled," DLSS requested=",dlssArg>=0 ? dlssArg>0 : settings.dlss," GI=",uint32_t(settings.giMethod),
         " RT shadows=",settings.rtShadows," soft shadows=",settings.softShadows,
         " SSAO=",settings.zCloudShadowScale," SSAO half=",ssaoHalf," fog half=",settings.fogHalfResolution);
  }

ShadowMethod Renderer::shadowMethod() const {
  return settings.shadowMethod;
  }

GiMethod Renderer::giMethod() const {
  return settings.giMethod;
  }

void Renderer::setShadowMethod(ShadowMethod method) {
  if(settings.shadowMethod==method)
    return;
  if(method==ShadowMethod::VirtualShadowMap && !Shaders::isVsmSupported())
    return;
  if(method==ShadowMethod::SoftwareRayTracing && !Shaders::isRtsmSupported())
    return;

  Resources::device().waitIdle();
  settings.shadowMethod = method;
  setupSettings();
  }

void Renderer::setGiMethod(GiMethod method) {
  if(settings.giMethod==method)
    return;

  Resources::device().waitIdle();
  settings.giMethod = method;
  setupSettings();
  }

void Renderer::toggleGi() {
  auto& device = Resources::device();
  if(!Shaders::options().doRtScene)
    return;

  settings.giToggled = true;
  if(settings.giMethod==GiMethod::None && Shaders::options().doGi!=GiMethod::None)
    settings.giMethod = Shaders::options().doGi;
  else if(settings.giMethod==GiMethod::None && Shaders::isGi1Supported())
    settings.giMethod = GiMethod::Probes; // default for now
  else
    settings.giMethod = GiMethod::None;

  device.waitIdle();
  setupSettings();
  }

void Renderer::toggleVsm() {
  setShadowMethod(settings.shadowMethod==ShadowMethod::VirtualShadowMap ? ShadowMethod::ShadowMap : ShadowMethod::VirtualShadowMap);
  }

void Renderer::toggleShadowDebug() {
  settings.shadowDebug = !settings.shadowDebug;
  Log::i("Shadow cascade debug: ", settings.shadowDebug ? "on" : "off");
  }

void Renderer::toggleRtsm() {
  setShadowMethod(settings.shadowMethod==ShadowMethod::SoftwareRayTracing ? ShadowMethod::ShadowMap : ShadowMethod::SoftwareRayTracing);
  }

void Renderer::togglePathtrace() {
  settings.pathTraceEnabled = !settings.pathTraceEnabled;
  pt.numFrames = 0;
  setupSettings();
  }

void Renderer::onWorldChanged() {
  sky.lutIsInitialized = false;
  farStatic.valid      = false;
  resetSkyFog();
  }

void Renderer::setHudCallback(HudStage stage, HudCallback callback) {
  hudCallbacks[stage] = std::move(callback);
  }

void Renderer::updateCamera(const WorldView& wview, const Camera& camera) {
  ddgi.camPos = camera.originLwc();
  proj        = camera.projective();
  viewProj    = camera.viewProj();
  viewProjLwc = camera.viewProjLwc();

  for(size_t i=0; i<Resources::ShadowLayers; ++i)
    shadowMatrix[i] = camera.viewShadow(wview.mainLight().dir(),i);
  shadowMatrixVsm = camera.viewShadowVsm(wview.mainLight().dir());

  auto zNear = camera.zNear();
  auto zFar  = camera.zFar();
  clipInfo.x = zNear*zFar;
  clipInfo.y = zNear-zFar;
  clipInfo.z = zFar;
  }

bool Renderer::requiresRtScene() const {
  if(!Shaders::options().doRtScene)
    return false;

  if(settings.giMethod!=GiMethod::None || settings.pathTraceEnabled)
    return true;
  if(settings.shadowMethod==ShadowMethod::ShadowMap || lights.directLightPso==&shaders.lightsRq)
    return true;
  return false;
  }

bool Renderer::requiresLightsTree() const {
  if(!Shaders::isLightsTreeSupported())
    return false;
  if(settings.giMethod==GiMethod::IrrC || settings.pathTraceEnabled)
    return true;
  return false;
  }

StorageImage& Renderer::usesImage3d(Tempest::StorageImage& ret, Tempest::TextureFormat frm, uint32_t w, uint32_t h, uint32_t d, bool mips) {
  if(ret.format()==frm && uint32_t(ret.w())==w && uint32_t(ret.h())==h && uint32_t(ret.d())==d && bool(ret.mipCount()>1)==mips)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().image3d(frm, w, h, d, mips);
  return ret;
  }

StorageImage& Renderer::usesImage2d(Tempest::StorageImage& ret, Tempest::TextureFormat frm, uint32_t w, uint32_t h, bool mips) {
  if(ret.format()==frm && uint32_t(ret.w())==w && uint32_t(ret.h())==h && ret.d()==1 && bool(ret.mipCount()>1)==mips)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().image2d(frm, w, h, mips);
  return ret;
  }

StorageImage& Renderer::usesImage2d(Tempest::StorageImage& ret, Tempest::TextureFormat frm, Tempest::Size size, bool mips) {
  if(ret.format()==frm && ret.size()==size && ret.d()==1 && (ret.mipCount()>1)==mips)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().image2d(frm, size, mips);
  return ret;
  }

ZBuffer& Renderer::usesZBuffer(Tempest::ZBuffer& ret, Tempest::TextureFormat frm, uint32_t w, uint32_t h) {
  if(textureCast<Texture2d&>(ret).format()==frm && uint32_t(ret.w())==w && uint32_t(ret.h())==h)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().zbuffer(frm, w, h);
  return ret;
  }

Attachment& Renderer::usesAttachment(Tempest::Attachment& ret, Tempest::TextureFormat frm, Tempest::Size size) {
  if(textureCast<Texture2d&>(ret).format()==frm && ret.size()==size)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().attachment(frm, size);
  return ret;
  }

Attachment& Renderer::usesAttachment(Tempest::Attachment& ret, Tempest::TextureFormat frm, uint32_t w, uint32_t h) {
  if(textureCast<Texture2d&>(ret).format()==frm && uint32_t(ret.w())==w && uint32_t(ret.h())==h)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().attachment(frm, w, h);
  return ret;
  }

StorageBuffer& Renderer::usesSsbo(Tempest::StorageBuffer& ret, size_t size) {
  if(ret.byteSize()==size)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().ssbo(Uninitialized, size);
  return ret;
  }

StorageBuffer& Renderer::usesSsboInit(Tempest::StorageBuffer& ret, size_t size) {
  if(ret.byteSize()==size)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().ssbo(nullptr, size);
  return ret;
  }

StorageBuffer& Renderer::usesScratch(Tempest::StorageBuffer& ret, size_t size) {
  if(ret.byteSize()>=size)
    return ret;
  Resources::recycle(std::move(ret));
  ret = Resources::device().ssbo(Uninitialized, size);
  return ret;
  }

void Renderer::prepareUniforms(WorldView& wview, const Camera& camera) {
  const Texture2d* sh[Resources::ShadowLayers] = {};
  for(size_t i=0; i<Resources::ShadowLayers; ++i)
    if(!shadowMap[i].isEmpty()) {
      sh[i] = &textureCast<const Texture2d&>(shadowMap[i]);
      }
  wview.setShadowMaps(sh);
  wview.setVirtualShadowMap(settings.shadowMethod==ShadowMethod::VirtualShadowMap, vsm.pageData, vsm.pageTbl, vsm.pageHiZ, vsm.pageList);

  wview.setHiZ(textureCast<const Texture2d&>(hiz.hiZ));
  wview.setGbuffer(textureCast<const Texture2d&>(gbufDiffuse), textureCast<const Texture2d&>(gbufNormal));
  wview.setSceneImages(textureCast<const Texture2d&>(sceneOpaque), textureCast<const Texture2d&>(sceneDepth), zbuffer);
  wview.setSkyIrradiance(textureCast<const Texture2d&>(sky.irradianceLut));
  wview.setWindEnabled(settings.zWindEnabled, settings.windPeriod);
  wview.setTemporalJitter(settings.taaEnabled || settings.fsrEnabled, upscale.jitterPhases);
  // the upscalers rebuild detail at the display resolution, so textures are sampled as sharp as there (AMD and NVIDIA guidance)
  wview.setMipBias(settings.fsrEnabled ? std::log2(settings.renderScale) - 1.f : 0.f);
  wview.setShadowDebug(settings.shadowDebug);
  Vec4 fadeTarget = {};
  const auto player = Gothic::inst().player();
  if(player!=nullptr && !camera.isFirstPerson() && !camera.isCutscene() && !camera.isFree()) {
    auto center = player->centerPosition();
    camera.view().project(center);
    // Keep a 90 cm faded core, followed by a 90 cm soft edge.
    fadeTarget = Vec4(center.x, center.y, center.z, 180.f);
    }
  wview.setCameraObstructionFade(settings.pathTraceEnabled ? 0.f : settings.cameraObstructionDistance, fadeTarget);

  // Caustics light the bottom around the camera: of the water it is in, or of the water right below it
  float waterLevel = SceneGlobals::NoWater;
  float waterWaves = 0;
  if(auto world = Gothic::inst().world()) {
    const auto eye   = camera.originLwc();
    const auto water = world->physic()->waterRay(eye, 2000.f);
    if(water.hasCol && (camera.isInWater() || water.wdepth<=eye.y)) {
      waterLevel = water.wdepth;
      waterWaves = water.waveAmplitude;
      }
    }
  wview.setWaterLevel(waterLevel, waterWaves);
  }

void Renderer::resetViewport(Tempest::Size res, Tempest::Size fullRes) {
  auto& device = Resources::device();
  device.waitIdle();

  const uint32_t w = uint32_t(res.w);
  const uint32_t h = uint32_t(res.h);

  sceneLinear = device.attachment(TextureFormat::R11G11B10UF,w,h);

  zbuffer = device.zbuffer(zBufferFormat,w,h);
  if(res!=fullRes)
    zbufferUi = device.zbuffer(zBufferFormat, fullRes); else
    zbufferUi = ZBuffer();

  uint32_t pw = nextPot(w);
  uint32_t ph = nextPot(h);

  uint32_t hw = pw;
  uint32_t hh = ph;
  while(hw>64 || hh>64) {
    hw = std::max(1u, (hw+1)/2u);
    hh = std::max(1u, (hh+1)/2u);
    }

  hiz.hiZ       = device.image2d(TextureFormat::R16,  hw, hh, true);
  hiz.counter   = device.ssbo(nullptr, sizeof(uint32_t));

  sceneOpaque   = device.attachment(TextureFormat::R11G11B10UF,w,h);
  sceneDepth    = device.attachment(TextureFormat::R32F,       w,h);

  gbufDiffuse   = device.attachment(TextureFormat::RGBA8,w,h);
  gbufNormal    = device.attachment(TextureFormat::R32U, w,h);
  if(shaders.motionVectors)
    gbufVelocity = device.attachment(TextureFormat::RG16, w,h);

  ssao     = decltype(ssao)();
  epipolar = decltype(epipolar)();
  vsm      = decltype(vsm)();
  rtsm     = decltype(rtsm)();

  // volumetric sky
  sky.occlusionLut = StorageImage();

  // software renderer
  swr.outputImage = StorageImage();

  // swrt
  swrt.outputImage = StorageImage();

  resetSkyFog();
  }

void Renderer::resetShadowmap() {
  auto& device = Resources::device();

  const bool forceSm1 = (settings.giMethod==GiMethod::Probes || settings.giMethod==GiMethod::IrrC || settings.giMethod==GiMethod::Ddgi ||
                         settings.pathTraceEnabled || sky.quality==PathTrace);
  bool used[Resources::ShadowLayers] = {};
  for(int i=0; i<Resources::ShadowLayers; ++i) {
    used[i] = true;
    if(!(i==1 && forceSm1)) {
      if(settings.shadowMethod==ShadowMethod::None || settings.shadowMethod==ShadowMethod::VirtualShadowMap)
        used[i] = false; //TODO: support vsm in gi code
      if(settings.shadowMethod==ShadowMethod::SoftwareRayTracing && !(sky.quality!=None && i==1))
        used[i] = false; //TODO: support vsm in gi code
      }
    }

  // With shadows off the forward and fog shaders still sample a cleared map, which reads as lit.
  // At 1x1 the shadow views are disabled, so their visibility passes are skipped too.
  const uint32_t size = settings.shadowResolution>0 ? settings.shadowResolution : 1;

  // Every settings change lands here, e.g. on each step of a dragged volume slider.
  bool changed = false;
  for(int i=0; i<Resources::ShadowLayers; ++i) {
    if(used[i]==shadowMap[i].isEmpty() || (used[i] && uint32_t(shadowMap[i].w())!=size))
      changed = true;
    }
  if(!changed)
    return;

  for(auto& d:shadowTurns.drawn)
    d = false;
  Log::i("Shadow map resolution = ", settings.shadowResolution);

  for(int i=0; i<Resources::ShadowLayers; ++i)
    Resources::recycle(std::move(shadowMap[i]));
  Resources::recycle(std::move(farStatic.depth));
  farStatic.valid = false;
  for(int i=0; i<Resources::ShadowLayers; ++i) {
    if(used[i])
      shadowMap[i] = device.zbuffer(shadowFormat, size, size);
    }
  if(farStatic.enabled && used[1] && settings.shadowResolution>0)
    farStatic.depth = device.zbuffer(shadowFormat, size, size);
  }

void Renderer::resetSkyFog() {
  auto& device = Resources::device();

  {
    auto q = Quality::VolumetricLQ;
    if(!settings.zFogRadial || settings.shadowMethod==ShadowMethod::None || settings.shadowResolution==0 || shaders.fog3dHQ.isEmpty()) {
      q = Quality::VolumetricLQ;
      } else {
      q = Quality::VolumetricHQ;
      // q = Quality::Epipolar;
      }

    if(skyPathTrace)
      q = PathTrace;

    const bool halfResolution = settings.fogHalfResolution && q!=PathTrace;
    if(sky.quality==q && sky.fogHalfResolution==halfResolution) {
      return;
      }

    sky.quality = q;
    sky.fogHalfResolution = halfResolution;
  }

  Resources::recycle(std::move(sky.fogLut3D));
  Resources::recycle(std::move(sky.fogLut3DMs));

  sky.lutIsInitialized = false;

  // Reduce only the angular sampling of the lighting volume and keep all depth steps.
  const uint32_t divisor = sky.fogHalfResolution ? 2 : 1;
  switch(sky.quality) {
    case None:
    case VolumetricLQ:
      sky.fogLut3D   = device.image3d(sky.lutRGBAFormat, 160/divisor, 90/divisor, 64);
      break;
    case VolumetricHQ:
      // Fog lighting and occlusion are decoupled.
      sky.fogLut3D   = device.image3d(sky.lutRGBFormat,  128/divisor, 64/divisor, 32);
      sky.fogLut3DMs = device.image3d(sky.lutRGBAFormat, 128/divisor, 64/divisor, 32);
      break;
    case Epipolar:
      sky.fogLut3D   = device.image3d(sky.lutRGBFormat,  128/divisor, 64/divisor, 32);
      sky.fogLut3DMs = device.image3d(sky.lutRGBAFormat, 128/divisor, 64/divisor, 32);
      break;
    case PathTrace:
      break;
    }
  if(sky.quality!=PathTrace)
    Log::i("Fog lighting volume = ", sky.fogLut3D.w(), "x", sky.fogLut3D.h(), "x", sky.fogLut3D.d());
  }

void Renderer::prepareSky(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  auto& scene   = wview.sceneGlobals();

  cmd.setDebugMarker("Sky LUT");
  if(!sky.lutIsInitialized) {
    sky.lutIsInitialized = true;

    cmd.setFramebuffer({});
    cmd.setBinding(0, sky.cloudsLut);
    cmd.setBinding(5, *wview.sky().cloudsDay()  .lay[0], Sampler::trillinear());
    cmd.setBinding(6, *wview.sky().cloudsDay()  .lay[1], Sampler::trillinear());
    cmd.setBinding(7, *wview.sky().cloudsNight().lay[0], Sampler::trillinear());
    cmd.setBinding(8, *wview.sky().cloudsNight().lay[1], Sampler::trillinear());
    cmd.setPipeline(shaders.cloudsLut);
    cmd.dispatchThreads(size_t(sky.cloudsLut.w()), size_t(sky.cloudsLut.h()));

    auto sz = Vec2(float(sky.transLut.w()), float(sky.transLut.h()));
    cmd.setFramebuffer({{sky.transLut, Tempest::Discard, Tempest::Preserve}});
    cmd.setBinding(5, *wview.sky().cloudsDay()  .lay[0], Sampler::trillinear());
    cmd.setBinding(6, *wview.sky().cloudsDay()  .lay[1], Sampler::trillinear());
    cmd.setBinding(7, *wview.sky().cloudsNight().lay[0], Sampler::trillinear());
    cmd.setBinding(8, *wview.sky().cloudsNight().lay[1], Sampler::trillinear());
    cmd.setPushData(&sz, sizeof(sz));
    cmd.setPipeline(shaders.skyTransmittance);
    cmd.draw(nullptr, 0, 3);

    sz = Vec2(float(sky.multiScatLut.w()), float(sky.multiScatLut.h()));
    cmd.setFramebuffer({{sky.multiScatLut, Tempest::Discard, Tempest::Preserve}});
    cmd.setBinding(0, sky.transLut, sky.sampler);
    cmd.setPushData(&sz, sizeof(sz));
    cmd.setPipeline(shaders.skyMultiScattering);
    cmd.draw(nullptr, 0, 3);
    }

  auto sz = Vec2(float(sky.viewLut.w()), float(sky.viewLut.h()));
  cmd.setFramebuffer({{sky.viewLut, Tempest::Discard, Tempest::Preserve}});
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, sky.transLut,     sky.sampler);
  cmd.setBinding(2, sky.multiScatLut, sky.sampler);
  cmd.setBinding(3, sky.cloudsLut,    Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setPushData(&sz, sizeof(sz));
  cmd.setPipeline(shaders.skyViewLut);
  cmd.draw(nullptr, 0, 3);

  sz = Vec2(float(sky.viewCldLut.w()), float(sky.viewCldLut.h()));
  cmd.setFramebuffer({{sky.viewCldLut, Tempest::Discard, Tempest::Preserve}});
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, sky.viewLut, sky.sampler);
  cmd.setBinding(2, *wview.sky().cloudsDay()  .lay[0], Sampler::trillinear());
  cmd.setBinding(3, *wview.sky().cloudsDay()  .lay[1], Sampler::trillinear());
  cmd.setBinding(4, *wview.sky().cloudsNight().lay[0], Sampler::trillinear());
  cmd.setBinding(5, *wview.sky().cloudsNight().lay[1], Sampler::trillinear());
  cmd.setPushData(&sz, sizeof(sz));
  cmd.setPipeline(shaders.skyViewCldLut);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::draw(Attachment& output, Encoder<CommandBuffer>& cmd, uint8_t fId,
                    VectorImage::Mesh& uiLayer, VectorImage::Mesh& numOverlay,
                    InventoryMenu& inventory, VideoWidget& video, float hdrPeakNits) {
  // Compose the existing SDR UI at paper white, not at the display's peak brightness.
  const float paperWhite = std::min(200.f, hdrPeakNits);
  hdrPeakRatio = hdrPeakNits>0 ? hdrPeakNits/paperWhite : 0.f;
  auto& result = hdrPeakNits>0 ? usesAttachment(hdrComposite, TextureFormat::RGBA16F, output.size()) : output;
  auto wview  = Gothic::inst().worldView();
  auto camera = Gothic::inst().camera();

  if(!video.isActive() && wview!=nullptr && camera!=nullptr) {
    const auto world     = Gothic::inst().world();
    const auto gameTime  = world!=nullptr ? world->time() : gtime(8,0);
    const auto tickCount = world!=nullptr ? world->tickCount() : uint64_t();
    draw(result, cmd, fId, *wview, *camera, gameTime, tickCount);
    cmd.setFramebuffer({{result, Tempest::Preserve, Tempest::Preserve}});
    } else {
    cmd.setFramebuffer({{result, Vec4(), Tempest::Preserve}});
    }
  cmd.setDebugMarker("UI");
  uiLayer.draw(cmd);

  if(inventory.isOpen()!=InventoryMenu::State::Closed) {
    auto& zb = (zbufferUi.isEmpty() ? zbuffer : zbufferUi);
    cmd.setFramebuffer({{result, Tempest::Preserve, Tempest::Preserve}},{zb, 1.f, Tempest::Preserve});
    cmd.setDebugMarker("Inventory");
    inventory.draw(cmd);

    cmd.setFramebuffer({{result, Tempest::Preserve, Tempest::Preserve}});
    }
  // Inventory counters, and the FPS counter outside the inventory
  cmd.setDebugMarker("Overlay");
  if(!video.isActive())
    numOverlay.draw(cmd);
  if(hdrPeakNits>0) {
    cmd.setDebugMarker("HDR output");
    cmd.setFramebuffer({{output, Tempest::Discard, Tempest::Preserve}});
    cmd.setBinding(0, hdrComposite, Sampler::nearest(ClampMode::ClampToEdge));
    cmd.setPushData(Vec2(paperWhite, hdrPeakNits));
    cmd.setPipeline(shaders.hdrOutput);
    cmd.draw(nullptr, 0, 3);
    }
  // Save thumbnails and other offscreen draws remain SDR.
  hdrPeakRatio = 0;
  }

void Renderer::dbgDraw(Tempest::Painter& p) {
  static bool dbg = false;
  if(!dbg)
    return;

  std::vector<const Texture2d*> tex;
  //tex.push_back(&textureCast(swr.outputImage));
  //tex.push_back(&textureCast(hiz.hiZ));
  //tex.push_back(&textureCast(hiz.smProj));
  //tex.push_back(&textureCast(hiz.hiZSm1));
  //tex.push_back(&textureCast(shadowMap[1]));
  //tex.push_back(&textureCast<const Texture2d&>(shadowMap[0]));
  //tex.push_back(&textureCast<const Texture2d&>(vsm.pageData));
  //tex.push_back(&textureCast<const Texture2d&>(swrt.outputImage));
  tex.push_back(&textureCast<const Texture2d&>(surf.irrImage));

  static int size = 400;
  int left = 10;
  for(auto& t:tex) {
    p.setBrush(Brush(*t,Painter::NoBlend,ClampMode::ClampToBorder));
    auto sz = Size(p.brush().w(),p.brush().h());
    if(sz.isEmpty())
      continue;
    while(sz.w<size && sz.h<size) {
      sz.w *= 2;
      sz.h *= 2;
      }
    while(sz.w>size*2 || sz.h>size*2) {
      sz.w = (sz.w+1)/2;
      sz.h = (sz.h+1)/2;
      }
    p.drawRect(left,50,sz.w,sz.h,
               0,0,p.brush().w(),p.brush().h());
    left += (sz.w+10);
    }
  }

void Renderer::draw(Attachment& result, Encoder<CommandBuffer>& cmd, uint8_t fId,
                    WorldView& wview, Camera& camera, gtime gameTime, uint64_t tickCount) {
  shaders.waitCompiler();
  // The first frames of a world compile the pipelines of its materials. A short wait, so leaving the game
  // right after loading is not mistaken for a crash.
  if(++worldFrames==120)
    shaders.confirmBindless();

  const auto res = internalResolution(result.size());
  if(res!=zbuffer.size()) {
    resetViewport(res, result.size());
    }
  upscale.jitterPhases = settings.fsrEnabled ? Fsr2::jitterPhases(res.w, result.w()) : 8;

  if(requiresRtScene())
    wview.updateRtScene();
  wview.updateLights(gameTime);

  if(requiresLightsTree())
    prepareLightsBvh(cmd, wview);

  camera.setCoarseFarShadow(!farStatic.depth.isEmpty());
  {
    static constexpr uint8_t turns[] = {0, 1, 0, Resources::ShadowLayers};
    const bool ready = shadowTurns.drawn[0] && shadowTurns.drawn[1];
    for(uint8_t i=0; i<Resources::ShadowLayers; ++i)
      shadowTurns.skip[i] = camera.holdShadow(i, shadowTurns.alternate && ready && i!=turns[shadowTurns.next], wview.mainLight().dir());
    shadowTurns.next = uint8_t((shadowTurns.next+1)%std::size(turns));
  }
  updateCamera(wview, camera);

  static bool updFr = true;
  if(updFr){
    if(wview.mainLight().dir().y>Camera::minShadowY) {
      frustrum[SceneGlobals::V_Shadow0].make(shadowMatrix[0],shadowMap[0].w(),shadowMap[0].h());
      frustrum[SceneGlobals::V_Shadow1].make(shadowMatrix[1],shadowMap[1].w(),shadowMap[1].h());
      } else {
      frustrum[SceneGlobals::V_Shadow0].clear();
      frustrum[SceneGlobals::V_Shadow1].clear();
      }
    frustrum[SceneGlobals::V_Main].make(viewProj,zbuffer.w(),zbuffer.h());
    frustrum[SceneGlobals::V_HiZ] = frustrum[SceneGlobals::V_Main];
    frustrum[SceneGlobals::V_Vsm] = frustrum[SceneGlobals::V_Shadow1]; //TODO: remove
    wview.updateFrustrum(frustrum);
    }

  prepareUniforms(wview, camera);
  wview.preFrameUpdate(camera, tickCount, fId);
  wview.prepareGlobals(cmd,fId);

  if(settings.pathTraceEnabled) {
    drawPathtrace(cmd, wview, fId);
    cmd.setDebugMarker("Tonemapping");
    drawTonemapping(result, cmd, wview);
    wview.postFrameupdate();
    return;
    }

  wview.visibilityPass(cmd, 0);
  prepareSky(cmd, wview);

  drawHiZ (cmd, wview);
  buildHiZ(cmd);

  wview.visibilityPass(cmd, 1);
  drawGBuffer(cmd, fId, wview);

  prepareCharacterCapsules(fId, camera);
  drawShadowMap(cmd, fId, wview);
  prepareEpipolar(cmd, wview);

  drawVsm(cmd, wview);
  drawSwr(cmd, wview);
  drawRtsm(cmd, wview);
  drawRtsmOmni(cmd, wview);

  drawSwRT(cmd, wview);

  prepareIrradiance(cmd, wview);
  prepareExposure(cmd, wview);
  prepareSSAO(cmd, wview);
  prepareShadowMask(cmd, wview);
  prepareFog (cmd, wview);
  prepareGi  (cmd, wview);
  prepareSurfels(cmd, wview);
  checkHoles(cmd, wview, fId);

  cmd.setFramebuffer({{sceneLinear, Tempest::Discard, Tempest::Preserve}}, {zbuffer, Tempest::Readonly});
  drawShadowResolve(cmd, wview);
  drawAmbient(cmd, wview);
  drawLights(cmd, wview);
  drawSky(cmd, wview);
  drawLightTreeDbg(sceneLinear, cmd, wview);

  if(const auto& hud = hudCallbacks[size_t(HudStage::BeforeWater)]) {
    cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}}, {zbuffer, Tempest::Preserve, Tempest::Preserve});
    hud(cmd);
    }

  stashSceneAux(cmd);

  drawGWater(cmd, wview);

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}}, {zbuffer, Tempest::Preserve, Tempest::Preserve});
  cmd.setDebugMarker("Sun&Moon");
  drawSunMoon(cmd, wview);
  cmd.setDebugMarker("Translucent");
  wview.drawTranslucent(cmd, fId);

  //drawHashDbg(sceneLinear, cmd, wview);
  drawProbesDbg(cmd, wview);
  drawProbesHitDbg(cmd);
  drawSurfelsDbg(cmd, wview);
  drawVsmDbg(cmd, wview);
  drawSwrDbg(cmd, wview);
  drawRtsmDbg(cmd, wview);
  drawRayQueryDbg(cmd, wview);
  if(const auto& hud = hudCallbacks[size_t(HudStage::AfterWater)]) {
    cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}}, {zbuffer, Tempest::Preserve, Tempest::Preserve});
    hud(cmd);
    }

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}});
  drawReflections(cmd, wview, camera.isInWater());
  if(const auto& hud = hudCallbacks[size_t(HudStage::AfterReflections)])
    hud(cmd);
  cmd.setDebugMarker("Fog");
  drawFog(cmd, wview);
  drawUnderwater(cmd, wview, camera);
  drawTaa(cmd, wview);
  drawFsr2(cmd, fId, wview, camera, result.size());

  if(settings.aaEnabled) {
    cmd.setDebugMarker("Tonemapping & SMAA");
    drawSMAA(result, cmd, wview);
    } else {
    cmd.setDebugMarker("Tonemapping");
    drawTonemapping(result, cmd, wview);
    }

  drawDbgCounters(cmd);
  //drawRayQueryDbg(cmd, wview);
  //drawHashDbg(result, cmd, wview);

  wview.postFrameupdate();
  }

void Renderer::drawTonemapping(Attachment& result, Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  struct Push {
    float brightness = 0;
    float contrast   = 1;
    float gamma      = 1.f/2.2f;
    float mul        = 1;
    float hdrPeak    = 0;
    float padding[3] = {};
    };

  Push p;
  p.hdrPeak = hdrPeakRatio;
  p.brightness = (settings.zVidBrightness - 0.5f)*0.1f;
  p.contrast   = std::max(1.5f - settings.zVidContrast, 0.01f);
  p.gamma      = p.gamma/std::max(2.0f*settings.zVidGamma,  0.01f);

  static float mul = 0.f;
  if(mul>0)
    p.mul = mul;

  const bool upscaled = upscale.output!=nullptr;
  auto& pso = (settings.vidResIndex==0 || upscaled) ? shaders.tonemapping : shaders.tonemappingUpscale;
  cmd.setFramebuffer({ {result, Tempest::Discard, Tempest::Preserve} });
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  // This Lanczos implementation pairs adjacent weights using bilinear sampling.
  // Keep nearest sampling at native resolution.
  const auto sampler = (settings.vidResIndex==0 || upscaled) ? Sampler::nearest(ClampMode::ClampToEdge) :
                                                             Sampler::bilinear(ClampMode::ClampToEdge);
  if(upscaled)
    cmd.setBinding(1, *upscale.output, sampler); else
  if(settings.taaEnabled && taa.valid)
    cmd.setBinding(1, taa.output, sampler); else
    cmd.setBinding(1, sceneLinear, sampler);
  cmd.setPushData(p);
  cmd.setPipeline(pso);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawTaa(Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  if(!settings.taaEnabled) {
    taa.valid = false;
    return;
    }
  const bool resized = taa.history[0].size()!=sceneLinear.size();
  for(auto& h:taa.history)
    usesImage2d(h, TextureFormat::RGBA16F, sceneLinear.size());
  usesImage2d(taa.output, TextureFormat::RGBA16F, sceneLinear.size());

  const uint8_t prev = taa.current;
  taa.current = uint8_t(1-taa.current);

  struct Push { uint32_t resetHistory; } push;
  push.resetHistory = (!taa.valid || resized) ? 1 : 0;

  cmd.setDebugMarker("TAA");
  cmd.setFramebuffer({});
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, taa.history[taa.current]);
  cmd.setBinding(2, sceneLinear,        Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setBinding(3, taa.history[prev],  Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(4, zbuffer,            Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setBinding(5, gbufVelocity,       Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setPushData(push);
  cmd.setPipeline(shaders.taa);
  cmd.dispatchThreads(sceneLinear.size());

  cmd.setBinding(0, taa.output);
  cmd.setBinding(1, taa.history[taa.current], Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setPipeline(shaders.taaSharpen);
  cmd.dispatchThreads(sceneLinear.size());
  taa.valid = true;
  }

void Renderer::drawFsr2(Encoder<CommandBuffer>& cmd, uint8_t fId, const WorldView& wview, const Camera& camera, Size display) {
  if(!settings.fsrEnabled) {
    upscale.output = nullptr;
    return;
    }
  auto&          scene = wview.sceneGlobals();
  const uint64_t now   = Application::tickCount();
  const Vec2     j     = scene.jitter();

  Fsr2::Inputs in;
  in.color       = &sceneLinear;
  in.depth       = &zbuffer;
  in.velocity    = &gbufVelocity;
  in.display     = display;
  in.jitter      = Vec2(j.x*float(sceneLinear.w())*0.5f, j.y*float(sceneLinear.h())*0.5f);
  in.zNear       = camera.zNear();
  in.zFar        = camera.zFar();
  in.cotHalfFovY = std::abs(camera.projective().at(1,1));
  in.frameTimeMs = upscale.lastTick==0 ? 16.f : float(now-upscale.lastTick);
  in.reset       = upscale.output==nullptr;
  upscale.lastTick = now;

  const int32_t dlssArg = CommandLine::inst().dlss();
  if(dlssArg>=0 ? dlssArg>0 : settings.dlss) {
    Dlss::Inputs di;
    di.color       = in.color;
    di.depth       = in.depth;
    di.velocity    = in.velocity;
    di.display     = in.display;
    di.jitter      = in.jitter;
    di.frameTimeMs = in.frameTimeMs;
    di.reset       = in.reset;
    if(auto out = upscale.dlss.draw(cmd, scene, di)) {
      // the same contrast adaptive sharpening as TAA, FSR2 has its own
      auto& sharp = usesImage2d(upscale.sharpened, TextureFormat::RGBA16F, display);
      cmd.setDebugMarker("DLSS-sharpen");
      cmd.setFramebuffer({});
      cmd.setBinding(0, sharp);
      cmd.setBinding(1, *out, Sampler::nearest(ClampMode::ClampToEdge));
      cmd.setPipeline(shaders.taaSharpen);
      cmd.dispatchThreads(display);
      upscale.output = &sharp;
      return;
      }
    }
  upscale.output = &upscale.fsr2.draw(cmd, fId, scene, in);
  }

void Renderer::drawSMAA(Tempest::Attachment& result, Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  if(smaa.area.isEmpty()) {
    auto& device = Resources::device();
    Pixmap area(AREATEX_WIDTH, AREATEX_HEIGHT, TextureFormat::RG8);
    std::memcpy(area.data(), areaTexBytes, AREATEX_SIZE);
    smaa.area = device.texture(area, false);

    Pixmap search(SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, TextureFormat::R8);
    std::memcpy(search.data(), searchTexBytes, SEARCHTEX_SIZE);
    smaa.search = device.texture(search, false);
    }

  // SMAA works on the tonemapped image, its thresholds expect display-encoded values
  const auto size    = sceneLinear.size();
  auto&      color   = usesAttachment(smaa.color,   hdrPeakRatio>0 ? TextureFormat::RGBA16F : TextureFormat::RGBA8, size);
  auto&      edges   = usesAttachment(smaa.edges,   TextureFormat::RG8,   size);
  auto&      weights = usesAttachment(smaa.weights, TextureFormat::RGBA8, size);
  const Vec4 metrics = Vec4(1.f/float(size.w), 1.f/float(size.h), float(size.w), float(size.h));

  drawTonemapping(color, cmd, wview);

  // the edge pass discards pixels without edges
  cmd.setFramebuffer({{edges, Vec4(), Tempest::Preserve}});
  cmd.setBinding(0, color, Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setPushData(metrics);
  cmd.setPipeline(shaders.smaaEdges[settings.aaPreset]);
  cmd.draw(nullptr, 0, 3);

  cmd.setFramebuffer({{weights, Tempest::Discard, Tempest::Preserve}});
  cmd.setBinding(0, edges,       Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(1, smaa.area,   Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(2, smaa.search, Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setPushData(metrics);
  cmd.setPipeline(shaders.smaaWeights[settings.aaPreset]);
  cmd.draw(nullptr, 0, 3);

  cmd.setFramebuffer({{result, Tempest::Discard, Tempest::Preserve}});
  cmd.setBinding(0, color,   Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(1, weights, Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setPushData(metrics);
  cmd.setPipeline(shaders.smaaBlend);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawFog(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  auto& scene = wview.sceneGlobals();

  switch(sky.quality) {
    case None:
    case VolumetricLQ: {
      cmd.setBinding(0, sky.fogLut3D, Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(1, sky.fogLut3D, Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(2, zbuffer, Sampler::nearest()); // NOTE: wanna here depthFetch from gles2
      cmd.setBinding(3, scene.uboGlobal[SceneGlobals::V_Main]);
      cmd.setPipeline(shaders.fog);
      break;
      }
    case VolumetricHQ: {
      cmd.setBinding(0, sky.fogLut3D,   Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(1, sky.fogLut3DMs, Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(2, zbuffer,        Sampler::nearest());
      cmd.setBinding(3, scene.uboGlobal[SceneGlobals::V_Main]);
      cmd.setBinding(4, sky.occlusionLut);
      if(settings.giMethod==GiMethod::Ddgi && settings.zCloudShadowScale && !ddgi.fog.isEmpty()) {
        cmd.setBinding(5, ddgi.fog, Sampler::bilinear(ClampMode::ClampToEdge));
        cmd.setPipeline(shaders.fog3dHQGi);
        } else {
        cmd.setPipeline(shaders.fog3dHQ);
        }
      break;
      }
    case Epipolar: {
      //cmd.setBinding(0, sky.fogLut3D,   Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
      cmd.setBinding(1, zbuffer,        Sampler::nearest());
      cmd.setBinding(2, vsm.fogDbg,     Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(3, epipolar.epipoles);
      cmd.setBinding(4, sky.fogLut3DMs, Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setPipeline(shaders.vsmFog);
      break;
      }
    case PathTrace:
      return;
    }
  cmd.draw(nullptr, 0, 3);

  if(sky.quality==VolumetricHQ && sky.sunShaftsActive) {
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, sky.sunShafts, Sampler::bilinear(ClampMode::ClampToEdge));
    cmd.setPipeline(shaders.sunShafts);
    cmd.draw(nullptr, 0, 3);
    }
  }

void Renderer::drawSunMoon(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  drawSunMoon(cmd, wview, false);
  drawSunMoon(cmd, wview, true);
  }

void Renderer::drawSunMoon(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview, bool isSun) {
  auto& scene = wview.sceneGlobals();
  auto& sun   = wview.sky().sunLight();
  auto  m     = scene.viewProject();
  auto  d     = sun.dir();

  if(!isSun) {
    // fixed pos for now
    d = Vec3::normalize({-1,1,0});
    }

  auto  dx = d;
  float w  = 0;
  m.project(dx.x, dx.y, dx.z, w);

  if(dx.z<=0)
    return;

  struct Push {
    Tempest::Vec2      pos;
    Tempest::Vec2      size;
    Tempest::Vec3      sunDir;
    float              GSunIntensity = 0;
    Tempest::Matrix4x4 viewProjectInv;
    uint32_t           isSun = 0;
    } push;
  push.pos     = Vec2(dx.x,dx.y)/dx.z;
  push.size.x  = 2.f/float(zbuffer.w());
  push.size.y  = 2.f/float(zbuffer.h());

  const float GSunIntensity  = wview.sky().sunIntensity();
  const float GMoonIntensity = wview.sky().moonIntensity();

  const float scale          = internalResolutionScale();
  const float sunSize        = settings.sunSize  * scale;
  const float moonSize       = settings.moonSize * scale;
  const float intencity      = isSun ? 0.07f : 0.4f;

  push.size          *= isSun ? sunSize : (moonSize*0.25f);
  push.GSunIntensity  = isSun ? (GSunIntensity*intencity) : (GMoonIntensity*intencity);
  push.isSun          = isSun ? 1 : 0;
  push.sunDir         = d;
  push.viewProjectInv = scene.viewProjectLwcInv();

  // HACK
  if(isSun) {
    float day = sun.dir().y;
    float stp = linearstep(-0.07f, 0.03f, day);
    push.GSunIntensity *= stp*stp*4.f;
    } else {
    push.GSunIntensity *= wview.sky().isNight();
    }
  // push.GSunIntensity *= exposure;

  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, isSun ? wview.sky().sunImage() : wview.sky().moonImage());
  cmd.setBinding(2, sky.transLut, sky.sampler);
  cmd.setPushData(push);
  cmd.setPipeline(shaders.sun);
  cmd.draw(nullptr, 0, 6);
  }

void Renderer::drawSwRT(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  if(!settings.swrtEnabled)
    return;

  const auto& scene     = wview.sceneGlobals();
  const auto& bvh       = wview.landscape().bvh();
  const auto  originLwc = scene.originLwc;

  if(swrt.outputImage.size()!=zbuffer.size()) {
    Resources::recycle(std::move(swrt.outputImage));
    auto& device = Resources::device();
    // swrt.outputImage = device.image2d(TextureFormat::R32U, zbuffer.size());
    swrt.outputImage = device.image2d(TextureFormat::RGBA8, zbuffer.size());
    }

  cmd.setFramebuffer({});
  cmd.setDebugMarker("Raytracing");
  //cmd.setPipeline(shaders.swRaytracing8);
  cmd.setPipeline(shaders.swRaytracing);
  cmd.setPushData(&originLwc, sizeof(originLwc));
  cmd.setBinding(0, swrt.outputImage);
  cmd.setBinding(1, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(2, gbufDiffuse);
  cmd.setBinding(3, gbufNormal);
  cmd.setBinding(4, zbuffer);
  cmd.setBinding(5, bvh);

  cmd.dispatchThreads(swrt.outputImage.size());
  }

void Renderer::stashSceneAux(Encoder<CommandBuffer>& cmd) {
  auto& device = Resources::device();
  if(!device.properties().hasSamplerFormat(zBufferFormat))
    return;
  cmd.setFramebuffer({{sceneOpaque, Tempest::Discard, Tempest::Preserve}, {sceneDepth, Tempest::Discard, Tempest::Preserve}});
  cmd.setDebugMarker("Stash scene");
  cmd.setBinding(0, sceneLinear,Sampler::nearest());
  cmd.setBinding(1, zbuffer,    Sampler::nearest());
  cmd.setPipeline(shaders.stash);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawVsmDbg(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  static bool enable = false;
  if(!enable || settings.shadowMethod!=ShadowMethod::VirtualShadowMap)
    return;

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}});
  cmd.setDebugMarker("VSM-dbg");
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
  cmd.setBinding(2, gbufNormal,  Sampler::nearest());
  cmd.setBinding(3, zbuffer,     Sampler::nearest());
  cmd.setBinding(4, vsm.pageTbl);
  cmd.setBinding(6, vsm.pageData);
  cmd.setBinding(8, wview.sceneGlobals().vsmDbg);
  cmd.setPushData(&settings.vsmMipBias, sizeof(settings.vsmMipBias));
  cmd.setPipeline(shaders.vsmDbg);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawDbgCounters(Encoder<CommandBuffer>& cmd) {
  static bool enable = true;
  if(!enable)
    return;

  const bool showSurfels = settings.giMethod == GiMethod::IrrC && settings.zCloudShadowScale;
  const bool showVsm     = settings.shadowMethod == ShadowMethod::VirtualShadowMap;
  if(!showSurfels && !showVsm)
    return;

  shaders.waitCompiler();

  auto drawNumber = [&cmd](Vec2 origin, uint32_t wordOffset) {
    struct Push {
      Vec2     origin;
      uint32_t wordOffset;
      } push = {origin, wordOffset};
    cmd.setPushData(push);
    cmd.draw(nullptr, 0, 3);
    };

  const auto sz = sceneLinear.size();
  cmd.setDebugMarker("Debug counters");
  cmd.setScissor(0, 0, std::min(showVsm && showSurfels ? 200 : 100, sz.w), std::min(showVsm ? 212 : 132, sz.h));
  cmd.setPipeline(shaders.drawDbgNumber);
  if(showVsm) {
    cmd.setBinding(0, vsm.pageList);
    // VsmHeader has 16 mip counts and 16 ivec4 bounds before pageOmniCount.
    drawNumber({100, 100}, 0);             // pageCount
    drawNumber({100, 150}, 4 + 16 + 16*4); // pageOmniCount
    drawNumber({100, 200}, 1);             // meshletCount
    }
  if(showSurfels) {
    cmd.setBinding(0, surf.surfels);
    const float x = showVsm ? 200.5f : 100.5f;
    // The ambient shader used integer fragment coordinates.
    drawNumber({x, 100.5f}, 0); // SurfHeader::count
    drawNumber({x, 120.5f}, 3); // SurfHeader::added
    }
  cmd.setScissor(0, 0, sz.w, sz.h);
  }

void Renderer::drawSwrDbg(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  static bool enable = true;
  if(!enable || !settings.swrEnabled)
    return;

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}});
  cmd.setDebugMarker("SWR-dbg");
  cmd.setBinding(0, swr.outputImage);
  cmd.setBinding(1, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(2, gbufDiffuse, Sampler::nearest());
  cmd.setBinding(3, gbufNormal,  Sampler::nearest());
  cmd.setBinding(4, zbuffer,     Sampler::nearest());
  cmd.setPipeline(shaders.swRenderingDbg);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawRtsmDbg(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  static bool enable = false;
  if(!enable || settings.shadowMethod!=ShadowMethod::SoftwareRayTracing)
    return;

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}});
  cmd.setDebugMarker("RTSM-dbg");
#if 1
  cmd.setBinding(0, rtsm.dbg32);
#else
  cmd.setBinding(0, rtsm.primBins);
  cmd.setBinding(1, rtsm.posList);
  cmd.setBinding(2, rtsm.pages);
#endif
  cmd.setPipeline(shaders.rtsmDbg);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawHashDbg(Attachment& result, Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  static bool enable = true;
  if(!enable)
    return;

  auto& scene = wview.sceneGlobals();

  struct Push {
    Vec3 originLwc;
    } push;
  push.originLwc = scene.originLwc;

  cmd.setDebugMarker("Hash-dbg");
  cmd.setPushData(push);
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(2, gbufNormal);
  cmd.setBinding(3, zbuffer);

  cmd.setFramebuffer({{result, Tempest::Preserve, Tempest::Preserve}});
  cmd.setPipeline(shaders.hashDbg);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawLightTreeDbg(Attachment& result, Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  static bool enable = false;
  if(!enable)
    return;

  auto& scene = wview.sceneGlobals();

  struct Push {
    Vec3 originLwc;
    } push;
  push.originLwc = scene.originLwc;

  cmd.setDebugMarker("LightTree-dbg");
  cmd.setPushData(push);
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, gbufNormal);
  cmd.setBinding(2, zbuffer);
  cmd.setBinding(3, lightsTree.bvh);

  cmd.setFramebuffer({{result, Tempest::Preserve, Tempest::Preserve}});
  cmd.setPipeline(shaders.lightsTreeDbg);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawHiZ(Encoder<CommandBuffer>& cmd, WorldView& view) {
  cmd.setDebugMarker("HiZ-occluders");
  cmd.setFramebuffer({}, {zbuffer, 1.f, Tempest::Preserve});
  view.drawHiZ(cmd);
  }

void Renderer::buildHiZ(Tempest::Encoder<Tempest::CommandBuffer>& cmd) {
  assert(hiz.hiZ.w()<=128 && hiz.hiZ.h()<=128); // shader limitation

  cmd.setDebugMarker("HiZ-mip");
  cmd.setFramebuffer({});
  cmd.setBinding(0, zbuffer, Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setBinding(1, hiz.hiZ);
  cmd.setPipeline(shaders.hiZPot);
  cmd.dispatch(size_t(hiz.hiZ.w()), size_t(hiz.hiZ.h()));

  const uint32_t maxBind = 8, mip = hiz.hiZ.mipCount();
  const auto     wgSz = shaders.hiZMip.workGroupSize();
  const int      wgW  = std::max(std::max(hiz.hiZ.w()/2, 1) / wgSz.x, 1);
  const int      wgH  = std::max(std::max(hiz.hiZ.h()/2, 1) / wgSz.y, 1);
  struct Push {
    uint32_t numGroups;
    uint32_t mip;
    } push = {};
  push.numGroups = uint32_t(wgW * wgH);
  push.mip       = mip;

  cmd.setBinding(0, hiz.counter);
  for(uint32_t i=0; i<maxBind; ++i)
    cmd.setBinding(1+i, hiz.hiZ, Sampler::nearest(), std::min(i, mip-1));
  cmd.setPushData(push);
  cmd.setPipeline(shaders.hiZMip);
  //cmd.dispatchThreads(std::max(uint32_t(hiz.hiZ.w())/2u, 1u), std::max(uint32_t(hiz.hiZ.h())/2u, 1u));
  cmd.dispatch(size_t(wgW), size_t(wgH));
  }

void Renderer::drawVsm(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  if(settings.shadowMethod!=ShadowMethod::VirtualShadowMap)
    return;

  static bool omniLights = true;
  const bool doVirtualFog = sky.quality!=VolumetricLQ && sky.quality!=PathTrace;

  auto& scene      = wview.sceneGlobals();
  auto& sceneUbo   = scene.uboGlobal[SceneGlobals::V_Main];
  auto& lightsSsbo = wview.lights().lightsSsbo();

  auto& vsmDbg   = usesImage2d(vsm.vsmDbg,   TextureFormat::R32U, zbuffer.size());
  auto& pageTbl  = usesImage3d(vsm.pageTbl,  TextureFormat::R32U, 32, 32, 16);
  auto& pageHiZ  = usesImage3d(vsm.pageHiZ,  TextureFormat::R32U, 32, 32, 16);
  auto& pageData = usesZBuffer(vsm.pageData, shadowFormat,        8192, 8192);

  auto  pageCount   = uint32_t(vsm.pageData.w()/VSM_PAGE_SIZE) * uint32_t(vsm.pageData.h()/VSM_PAGE_SIZE);
  auto& pageList    = usesSsbo(vsm.pageList,    shaders.vsmClear.sizeofBuffer(0, pageCount));
  auto& pageListTmp = usesSsbo(vsm.pageListTmp, shaders.vsmAllocPages.sizeofBuffer(3, pageCount));

  const uint32_t lightsTotal  = omniLights ? uint32_t(wview.lights().size()) : 0;
  const size_t   numOmniPages = lightsTotal*6;
  auto& pageTblOmni   = usesSsbo(vsm.pageTblOmni,   shaders.vsmClearOmni.sizeofBuffer(0, numOmniPages));
  auto& visibleLights = usesSsbo(vsm.visibleLights, shaders.vsmClearOmni.sizeofBuffer(1, lightsTotal ));

  wview.setVirtualShadowMap(true, pageData, pageTbl, pageHiZ, pageList);

  cmd.setFramebuffer({});
  cmd.setDebugMarker("VSM-pages");
  cmd.setBinding(0, pageList);
  cmd.setBinding(1, pageTbl);
  cmd.setBinding(2, pageHiZ);
  cmd.setPipeline(shaders.vsmClear);
  cmd.dispatchThreads(size_t(pageTbl.w()), size_t(pageTbl.h()), size_t(pageTbl.d()));

  if(omniLights) {
    cmd.setBinding(0, pageTblOmni);
    cmd.setBinding(1, visibleLights);
    cmd.setPipeline(shaders.vsmClearOmni);
    cmd.dispatchThreads(numOmniPages);

    struct Push { float znear; uint32_t lightsTotal; } push = {};
    push.znear       = scene.znear;
    push.lightsTotal = lightsTotal;
    cmd.setBinding(0, sceneUbo);
    cmd.setBinding(1, lightsSsbo);
    cmd.setBinding(2, visibleLights);
    cmd.setBinding(3, *scene.hiZ);
    cmd.setPushData(push);
    cmd.setPipeline(shaders.vsmCullLights);
    cmd.dispatchThreads(wview.lights().size());
    }

  {
    cmd.setBinding(0, sceneUbo);
    cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
    cmd.setBinding(2, gbufNormal,  Sampler::nearest());
    cmd.setBinding(3, zbuffer,     Sampler::nearest());
    cmd.setBinding(4, pageTbl);
    cmd.setBinding(5, pageHiZ);
    cmd.setPushData(settings.vsmMipBias);
    cmd.setPipeline(shaders.vsmMarkPages);
    cmd.dispatchThreads(zbuffer.size());
    }

  if(omniLights) {
    struct Push { Vec3 originLwc; float znear; float vsmMipBias; } push = {};
    push.originLwc  = scene.originLwc;
    push.znear      = scene.znear;
    push.vsmMipBias = settings.vsmMipBias;
    cmd.setBinding(0, sceneUbo);
    cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
    cmd.setBinding(2, gbufNormal,  Sampler::nearest());
    cmd.setBinding(3, zbuffer,     Sampler::nearest());
    cmd.setBinding(4, lightsSsbo);
    cmd.setBinding(5, visibleLights);
    cmd.setBinding(6, pageTblOmni);
    cmd.setBinding(7, vsmDbg);
    cmd.setPushData(&push, sizeof(push));
    cmd.setPipeline(shaders.vsmMarkOmniPages);
    cmd.dispatchThreads(zbuffer.size());

    cmd.setBinding(0, pageTblOmni);
    cmd.setPushData(&lightsTotal, sizeof(lightsTotal));
    cmd.setPipeline(shaders.vsmPostprocessOmni);
    cmd.dispatchThreads(wview.lights().size());
    }

  // sky&fog
  if(doVirtualFog) {
    cmd.setDebugMarker("VSM-pages-epipolar");
    cmd.setBinding(0, epipolar.epTrace);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, epipolar.epipoles);
    cmd.setBinding(3, pageTbl);
    cmd.setBinding(4, pageHiZ);
    cmd.setPipeline(shaders.vsmFogPages);
    cmd.dispatchThreads(epipolar.epTrace.size());
    }

  cmd.setDebugMarker("VSM-pages-alloc");
  if(true) {
    // clump
    cmd.setBinding(0, pageList);
    cmd.setBinding(1, pageTbl);
    cmd.setPipeline(shaders.vsmClumpPages);
    cmd.dispatchThreads(size_t(pageTbl.w()), size_t(pageTbl.h()), size_t(pageTbl.d()));
    }

  cmd.setBinding(0, pageList);
  cmd.setBinding(1, pageTbl);
  cmd.setBinding(2, pageTblOmni);
  cmd.setBinding(3, pageListTmp);
  cmd.setBinding(4, scene.vsmDbg);
  // list
  cmd.setPipeline(shaders.vsmListPages);
  if(omniLights)
    cmd.dispatch(size_t(pageTbl.d() + 1)); else
    cmd.dispatch(size_t(pageTbl.d()));

  cmd.setPipeline(shaders.vsmAllocPages);
  cmd.dispatch(1);

  // hor-merge
  cmd.setPipeline(shaders.vsmMergePages);
  cmd.dispatch(1);

  cmd.setDebugMarker("VSM-visibility");
  wview.visibilityVsm(cmd);

  cmd.setDebugMarker("VSM-rendering");
  cmd.setFramebuffer({}, {pageData, 0.f, Tempest::Preserve});
  wview.drawVsm(cmd);
  }

void Renderer::drawRtsm(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  if(settings.shadowMethod!=ShadowMethod::SoftwareRayTracing)
    return;

  const int RTSM_BIN_SIZE   = 32;
  const int RTSM_SMALL_TILE = 32;
  const int RTSM_LARGE_TILE = 128;

  const auto& shaders      = Shaders::inst();
  const auto& scene        = wview.sceneGlobals();
  const auto& clusters     = wview.clusters();
  const auto& drawCmd      = wview.drawCommands();
  const auto& buckets      = wview.drawBuckets();
  const auto& instanceSsbo = wview.instanceSsbo();
  const auto& sceneUbo     = scene.uboGlobal[SceneGlobals::V_Vsm];

  const auto largeTiles  = tileCount(scene.zbuffer->size(), RTSM_LARGE_TILE);
  const auto smallTiles  = tileCount(scene.zbuffer->size(), RTSM_SMALL_TILE);
  const auto binTiles    = tileCount(scene.zbuffer->size(), RTSM_BIN_SIZE);
  const auto maxMeshlets = drawCmd.maxMeshlets();

  // alloc resources
  auto& posList     = usesScratch(rtsm.posList,     64*1024*1024); // arbitrary
  auto& outputImage = usesImage2d(rtsm.outputImage, TextureFormat::R8, zbuffer.size());
  auto& pages       = usesImage3d(rtsm.pages,       TextureFormat::R32U, 32, 32, 16);
  auto& meshTiles   = usesImage2d(rtsm.meshTiles,   TextureFormat::RG32U, smallTiles);
  auto& primTiles   = usesImage2d(rtsm.primTiles,   TextureFormat::RG32U, binTiles);
  auto& visList     = usesSsbo   (rtsm.visList,     shaders.rtsmClear.sizeofBuffer(1, maxMeshlets));

  auto& dbg32       = usesImage2d(rtsm.dbg32, TextureFormat::R32U, tileCount(zbuffer.size(), 32));
  auto& dbg16       = usesImage2d(rtsm.dbg16, TextureFormat::R32U, tileCount(zbuffer.size(), 16));

  cmd.setDebugMarker("RTSM-rendering");
  cmd.setFramebuffer({});

  // clear
  {
    cmd.setBinding(0, pages);
    cmd.setBinding(1, visList);
    cmd.setBinding(2, posList);

    cmd.setPipeline(shaders.rtsmClear);
    cmd.dispatchThreads(size_t(pages.w()), size_t(pages.h()), size_t(pages.d()));
  }

  // global cull
  {
    struct Push { uint32_t meshletCount; } push = {};
    push.meshletCount = uint32_t(clusters.size());
    cmd.setPushData(push);

    if(sky.quality==VolumetricHQ) {
      cmd.setBinding(0, epipolar.epTrace);
      cmd.setBinding(1, sceneUbo);
      cmd.setBinding(2, epipolar.epipoles);
      cmd.setBinding(3, pages);
      cmd.setPipeline(shaders.rtsmFogPages);
      cmd.dispatchThreads(epipolar.epTrace.size());
      }

    cmd.setBinding(0, outputImage);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufDiffuse);
    cmd.setBinding(3, gbufNormal);
    cmd.setBinding(4, zbuffer);
    cmd.setBinding(5, clusters.ssbo());
    cmd.setBinding(6, visList);
    cmd.setBinding(7, pages);

    cmd.setPipeline(shaders.rtsmPages);
    cmd.dispatchThreads(scene.zbuffer->size());

    cmd.setBinding(0, pages);
    cmd.setPipeline(shaders.rtsmHiZ);
    cmd.dispatch(1);

    cmd.setBinding(7, posList);
    cmd.setPipeline(shaders.rtsmCulling);
    cmd.dispatchThreads(push.meshletCount);
  }

  // position
  {
    struct Push { Vec3 originLwc; } push = {};
    push.originLwc = scene.originLwc;

    cmd.setPushData(push);
    cmd.setBinding(0, posList);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, visList);

    cmd.setBinding(5,  clusters.ssbo());
    cmd.setBinding(6,  instanceSsbo);
    cmd.setBinding(7,  buckets.ssbo());
    cmd.setBinding(8,  buckets.ibo());
    cmd.setBinding(9,  buckets.vbo());
    cmd.setBinding(10, buckets.morphId());
    cmd.setBinding(11, buckets.morph());

    cmd.setPipeline(shaders.rtsmPosition);
    cmd.dispatchIndirect(visList,0);
  }

  // binning
  {
    cmd.setBinding(0, outputImage);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, posList);
    cmd.setBinding(5, meshTiles);
    cmd.setBinding(6, primTiles);
    cmd.setBinding(9, dbg32);

    // meshlets
    cmd.setPipeline(shaders.rtsmMeshletCull);
    cmd.dispatch(largeTiles);

    // primitives
    cmd.setPipeline(shaders.rtsmPrimCull);
    cmd.dispatch(smallTiles);
  }

  // raster
  {
    cmd.setBinding(0, outputImage);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, posList);
    cmd.setBinding(5, meshTiles);
    cmd.setBinding(6, primTiles);
    cmd.setBinding(7, buckets.textures());
    cmd.setBinding(8, Sampler::trillinear());
    cmd.setBinding(9, dbg16);

    cmd.setPipeline(shaders.rtsmRaster);
    cmd.dispatchThreads(outputImage.size());
  }
  }

void Renderer::drawRtsmOmni(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  if(settings.shadowMethod!=ShadowMethod::SoftwareRayTracing)
    return;

  static bool omniLights = true;
  if(!omniLights)
    return;

  //const uint32_t RTSM_SMALL_TILE = 32;
  const uint32_t RTSM_LIGHT_TILE = 64;

  const auto& shaders      = Shaders::inst();
  const auto& scene        = wview.sceneGlobals();
  const auto& sceneUbo     = scene.uboGlobal[SceneGlobals::V_Main];
  const auto& clusters     = wview.clusters();
  const auto& drawCmd      = wview.drawCommands();
  const auto& buckets      = wview.drawBuckets();
  const auto& instanceSsbo = wview.instanceSsbo();
  const auto& lightsSsbo   = wview.lights().lightsSsbo();
  const auto  maxMeshlets  = drawCmd.maxMeshlets();
  const auto  lightsTotal  = uint32_t(wview.lights().size());

  // alloc resources, for omni-lights
  auto& posList        = usesScratch(rtsm.posList,        64*1024*1024); // arbitrary
  auto& outputImageClr = usesImage2d(rtsm.outputImageClr, TextureFormat::R11G11B10UF, zbuffer.size());
  auto& lightTiles     = usesImage2d(rtsm.lightTiles,     TextureFormat::RG32U, tileCount(scene.zbuffer->size(), RTSM_LIGHT_TILE));
  auto& lightBins      = usesImage2d(rtsm.lightBins,      TextureFormat::RG32U, lightsTotal, 1u);
  auto& primTilesOmni  = usesImage2d(rtsm.primTilesOmni,  TextureFormat::R32U, tileCount(zbuffer.size(), RTSM_LIGHT_TILE));
  auto& drawTasks      = usesSsbo   (rtsm.drawTasks,      4*sizeof(uint32_t));
  auto& visList        = usesSsbo   (rtsm.visList,        shaders.rtsmClearOmni.sizeofBuffer(1, maxMeshlets));
  auto& visibleLights  = usesSsbo   (rtsm.visibleLights,  shaders.rtsmClearOmni.sizeofBuffer(2, lightsTotal));

  auto& dbg64          = usesImage2d(rtsm.dbg64, TextureFormat::R32U, tileCount(zbuffer.size(), 64));
  auto& dbg16          = usesImage2d(rtsm.dbg16, TextureFormat::R32U, tileCount(zbuffer.size(), 16));

  cmd.setDebugMarker("RTSM-rendering-omni");
  cmd.setFramebuffer({});
  // clear
  {
    struct Push { uint32_t meshletCount; } push = {};
    push.meshletCount = uint32_t(clusters.size());

    cmd.setPushData(push);
    cmd.setBinding(0, posList);
    cmd.setBinding(1, visList);
    cmd.setBinding(2, visibleLights);
    cmd.setPipeline(shaders.rtsmClearOmni);
    cmd.dispatchThreads(1);
  }

  // cull lights
  {
    struct Push { float znear; uint32_t lightsTotal; } push = {};
    push.znear       = scene.znear;
    push.lightsTotal = lightsTotal;

    cmd.setPushData(push);
    cmd.setBinding(0, sceneUbo);
    cmd.setBinding(1, lightsSsbo);
    cmd.setBinding(2, visibleLights);
    cmd.setBinding(3, visList);
    cmd.setBinding(4, hiz.hiZ);
    cmd.setBinding(5, clusters.ssbo());
    cmd.setBinding(6, posList);

    cmd.setPipeline(shaders.rtsmCullLights);
    cmd.dispatchThreads(lightsTotal);
  }

  // lights
  {
    struct Push { Vec3 originLwc; float znear; } push = {};
    push.originLwc = scene.originLwc;
    push.znear     = scene.znear;

    cmd.setPushData(push);
    cmd.setBinding(0, lightTiles);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, posList);
    cmd.setBinding(5, lightsSsbo);
    cmd.setBinding(6, visibleLights);
    //
    cmd.setBinding(9, rtsm.dbg64);

    cmd.setPipeline(shaders.rtsmLightsOmni);
    cmd.dispatch(lightTiles.size());

    cmd.setPipeline(shaders.rtsmBboxesOmni);
    cmd.dispatchThreads(zbuffer.size());

    cmd.setPipeline(shaders.rtsmCompactOmni);
    cmd.dispatch(lightTiles.size());

    cmd.setPipeline(shaders.rtsmCompactLights);
    cmd.dispatchThreads(lightsTotal);
  }

  // meshlet culling
  {
    struct Push { float znear; uint32_t meshletCount; } push = {};
    push.znear        = scene.znear;
    push.meshletCount = uint32_t(clusters.size());

    cmd.setPushData(push);
    cmd.setBinding(0, posList);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, rtsm.visList);
    cmd.setBinding(3, lightsSsbo);
    cmd.setBinding(4, visibleLights);
    cmd.setBinding(5, clusters.ssbo());

    cmd.setPipeline(shaders.rtsmCullingOmni);
    cmd.dispatchThreads(push.meshletCount);
  }

  // position
  {
    struct Push { Vec3 originLwc; } push = {};
    push.originLwc = scene.originLwc;

    cmd.setPushData(push);
    cmd.setBinding(0, posList);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, visList);
    //
    cmd.setBinding(5,  clusters.ssbo());
    cmd.setBinding(6,  instanceSsbo);
    cmd.setBinding(7,  buckets.ssbo());
    cmd.setBinding(8,  buckets.ibo());
    cmd.setBinding(9,  buckets.vbo());
    cmd.setBinding(10, buckets.morphId());
    cmd.setBinding(11, buckets.morph());

    cmd.setPipeline(shaders.rtsmPositionOmni);
    cmd.dispatchIndirect(visList, 0);
  }

  // per-light meshlets, primitives
  {
    struct Push { Vec3 originLwc; float znear; } push = {};
    push.originLwc = scene.originLwc;
    push.znear     = scene.znear;

    cmd.setBinding(0, sceneUbo);
    cmd.setBinding(1, lightsSsbo);
    cmd.setBinding(2, visibleLights);
    cmd.setBinding(3, lightBins);
    cmd.setBinding(4, clusters.ssbo());
    cmd.setBinding(5, posList);

    cmd.setPipeline(shaders.rtsmMeshletOmni);
    cmd.dispatchIndirect(visibleLights, 0);

    cmd.setPipeline(shaders.rtsmBackfaceOmni);
    cmd.dispatchIndirect(visibleLights, 0);
  }

  // in tile primitives
  {
    struct Push { Vec3 originLwc; float znear; } push = {};
    push.originLwc = scene.originLwc;
    push.znear     = scene.znear;
    cmd.setPushData(push);
    cmd.setBinding(0, lightTiles);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, posList);
    cmd.setBinding(5, lightsSsbo);
    cmd.setBinding(6, lightBins);
    cmd.setBinding(7, primTilesOmni);
    cmd.setBinding(8, drawTasks);
    cmd.setBinding(9, dbg64);

    cmd.setPipeline(shaders.rtsmTaskOmni);
    cmd.dispatch(1);

    cmd.setPipeline(shaders.rtsmPrimOmni);
    cmd.dispatchIndirect(drawTasks, 0);
  }

  // raster
  {
    struct Push { Vec3 originLwc; } push = {};
    push.originLwc = scene.originLwc;

    cmd.setPushData(push);
    cmd.setBinding(0, outputImageClr);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, posList);
    cmd.setBinding(5, lightsSsbo);
    cmd.setBinding(6, primTilesOmni);
    cmd.setBinding(7, buckets.textures());
    cmd.setBinding(8, Sampler::trillinear());
    cmd.setBinding(9, dbg16);

    cmd.setPipeline(shaders.rtsmRasterOmni);
    cmd.dispatchThreads(outputImageClr.size());
  }

  //TODO: swrt ?
  if(0) {
    // raster (ref)
    struct Push { Vec3 originLwc; } push = {};
    push.originLwc  = scene.originLwc;
    cmd.setPushData(push);
    cmd.setBinding(0, outputImageClr);
    cmd.setBinding(1, sceneUbo);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, posList);
    cmd.setBinding(5, lightsSsbo);
    cmd.setBinding(6, visibleLights);
    cmd.setBinding(7, lightBins);
    cmd.setBinding(9, dbg16);

    cmd.setPipeline(shaders.rtsmRenderingOmni);
    cmd.dispatchThreads(outputImageClr.size());
    }
  }

void Renderer::drawSwr(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  if(!settings.swrEnabled)
    return;

  const auto& scene        = wview.sceneGlobals();
  const auto& clusters     = wview.clusters();
  const auto& buckets      = wview.drawBuckets();
  const auto& instanceSsbo = wview.instanceSsbo();

  auto& outputImage = usesImage2d(swr.outputImage, TextureFormat::R32U, zbuffer.size());

  cmd.setFramebuffer({});
  cmd.setDebugMarker("SW-rendering");

  struct Push { uint32_t firstMeshlet; uint32_t meshletCount; float znear; } push = {};
  push.firstMeshlet = 0;
  push.meshletCount = uint32_t(clusters.size());
  push.znear        = scene.znear;

  cmd.setBinding(0, outputImage);
  cmd.setBinding(1, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(2, *scene.gbufNormals);
  cmd.setBinding(3, *scene.zbuffer);
  cmd.setBinding(4, clusters.ssbo());
  cmd.setBinding(5, buckets.ibo());
  cmd.setBinding(6, buckets.vbo());
  cmd.setBinding(7, buckets.textures());
  cmd.setBinding(8, Sampler::bilinear());

  auto* pso = &Shaders::inst().swRendering;
  switch(Shaders::options().swRenderingPreset) {
    case 1: {
      cmd.setPushData(&push, sizeof(push));
      cmd.setPipeline(*pso);
      //cmd.dispatch(10);
      cmd.dispatch(clusters.size());
      break;
      }
    case 2: {
      IVec2  tileSize = IVec2(128);
      int    tileX    = (outputImage.w()+tileSize.x-1)/tileSize.x;
      int    tileY    = (outputImage.h()+tileSize.y-1)/tileSize.y;
      cmd.setPushData(&push, sizeof(push));
      cmd.setPipeline(*pso);
      cmd.dispatch(size_t(tileX), size_t(tileY)); //outputImage.size());
      break;
      }
    case 3: {
      cmd.setBinding(9,  *scene.lights);
      cmd.setBinding(10, instanceSsbo);
      cmd.setPushData(&push, sizeof(push));
      cmd.setPipeline(*pso);
      cmd.dispatchThreads(outputImage.size());
      break;
      }
    }
  }

void Renderer::drawGBuffer(Encoder<CommandBuffer>& cmd, uint8_t fId, WorldView& view) {
  cmd.setDebugMarker("GBuffer");
  if(shaders.motionVectors) {
    // zero velocity marks pixels without geometry
    cmd.setFramebuffer({{gbufDiffuse,  Tempest::Vec4(), Tempest::Preserve},
                        {gbufNormal,   Tempest::Vec4(), Tempest::Preserve},
                        {gbufVelocity, Tempest::Vec4(), Tempest::Preserve}},
                       {zbuffer, Tempest::Preserve, Tempest::Preserve});
    } else {
    cmd.setFramebuffer({{gbufDiffuse, Tempest::Vec4(), Tempest::Preserve},
                        {gbufNormal,  Tempest::Vec4(), Tempest::Preserve}},
                       {zbuffer, Tempest::Preserve, Tempest::Preserve});
    }
  view.drawGBuffer(cmd,fId);
  }

void Renderer::drawGWater(Encoder<CommandBuffer>& cmd, WorldView& view) {
  static bool water = true;
  if(!water)
    return;

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve},
                      {gbufDiffuse, Vec4(0,0,0,0),     Tempest::Preserve},
                      {gbufNormal,  Vec4(0,0,0,0),     Tempest::Preserve}},
                     {zbuffer, Tempest::Preserve, Tempest::Preserve});
  // cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}},
  //                    {zbuffer, Tempest::Preserve, Tempest::Preserve});
  cmd.setDebugMarker("GWater");
  view.drawWater(cmd);
  }

void Renderer::drawReflections(Encoder<CommandBuffer>& cmd, const WorldView& wview, bool underWater) {
  // Ray tracing finds what the screen can not show: off screen from below, hidden behind lily pads from above
  const bool rayTraced = (underWater || settings.zEnvMappingEnabled) && requiresRtScene() && !shaders.waterReflectionRq.isEmpty();
  auto&      pso       = rayTraced ? shaders.waterReflectionRq :
                         settings.zEnvMappingEnabled ? shaders.waterReflectionSSR : shaders.waterReflection;
  auto&      scene     = wview.sceneGlobals();

  cmd.setDebugMarker("Reflections");
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, sceneOpaque, Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(2, gbufDiffuse, Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setBinding(3, gbufNormal,  Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setBinding(4, zbuffer,     Sampler::nearest (ClampMode::ClampToEdge));
  cmd.setBinding(5, sceneDepth,  Sampler::nearest (ClampMode::ClampToEdge));
  if(rayTraced) {
    cmd.setBinding(6, scene.rtScene.tlas);
    cmd.setBinding(7, Sampler::bilinear());
    cmd.setBinding(8, scene.rtScene.tex);
    cmd.setBinding(9, scene.rtScene.vbo);
    cmd.setBinding(10,scene.rtScene.ibo);
    cmd.setBinding(11,scene.rtScene.rtDesc);
    }
  cmd.setBinding(12, sky.viewCldLut, sky.sampler);
  cmd.setBinding(13, sky.irradianceLut);
  cmd.setPipeline(pso);
  if(Shaders::options().doMeshShading) {
    cmd.dispatchMeshThreads(gbufDiffuse.size());
    } else {
    cmd.draw(nullptr, 0, 3);
    }
  }

void Renderer::drawUnderwater(Encoder<CommandBuffer>& cmd, const WorldView& wview, const Camera& camera) {
  const auto eye = camera.originLwc();
  auto inverse = camera.viewProj();
  inverse.inverse();
  float minY = eye.y;
  for(float x : {-1.f,1.f}) {
    for(float y : {-1.f,1.f}) {
      Vec3 near(x,y,0.f);
      inverse.project(near);
      minY = std::min(minY,near.y);
      }
    }
  // Wave crests reach up to 30 cm above the still level, the passes below decide per pixel
  const auto water = Gothic::inst().world()->physic()->waterRay(eye,eye.y-minY+30.f);
  if(!water.hasCol && !camera.isInWater())
    return;

  cmd.setDebugMarker("Underwater");
  const float waterY = water.hasCol ? water.wdepth : std::numeric_limits<float>::max();
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, zbuffer);
  cmd.setBinding(2, gbufDiffuse);
  cmd.setBinding(3, sky.irradianceLut);

  cmd.setPipeline(shaders.underwaterT);
  cmd.setPushData(waterY);
  cmd.draw(nullptr, 0, 3);
  cmd.setPipeline(shaders.underwaterS);
  cmd.setPushData(waterY);
  cmd.draw(nullptr, 0, 3);

  // Seen from inside the water the image is soft and wobbles. With the camera in the surface, the pass decides per pixel
  auto& blurred = usesAttachment(underwater.blurred, TextureFormat::R11G11B10UF, uint32_t(sceneLinear.w()+3)/4, uint32_t(sceneLinear.h()+3)/4);
  cmd.setFramebuffer({{blurred, Tempest::Discard, Tempest::Preserve}});
  cmd.setBinding(0, sceneLinear, Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setPipeline(shaders.underwaterDown);
  cmd.draw(nullptr, 0, 3);

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}});
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, blurred, Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setPushData(waterY);
  cmd.setPipeline(shaders.underwaterDistort);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawShadowMap(Encoder<CommandBuffer>& cmd, uint8_t fId, WorldView& view) {
  for(uint8_t i=0; i<Resources::ShadowLayers; ++i) {
    if(shadowMap[i].isEmpty() || shadowTurns.skip[i])
      continue;
    const bool sunUp = view.mainLight().dir().y > Camera::minShadowY;
    const bool draw  = sunUp && settings.shadowResolution>0;
    if(i==1 && draw && !farStatic.depth.isEmpty()) {
      // The rotation part follows only the rounded sun direction, so it repeats exactly. The translation of the
      // snapped cascade still carries float noise from the camera position; a texel is 2/512 of clip space.
      // Movers, items and shown or hidden objects change the static set without moving the cascade
      bool same = farStatic.valid && farStatic.revision==view.staticRevision();
      for(int c=0; c<4 && same; ++c)
        for(int r=0; r<4 && same; ++r) {
          const float a = farStatic.matrix.at(c,r), b = shadowMatrix[1].at(c,r);
          same = (c==3) ? std::abs(a-b)<1e-4f : a==b;
          }
      if(!same) {
        cmd.setDebugMarker("ShadowMap #1 static");
        view.prepareShadow(cmd, i, DrawCommands::StaticTypes);
        cmd.setFramebuffer({}, {farStatic.depth, 0.f, Tempest::Preserve});
        view.drawShadow(cmd,fId,i,DrawCommands::StaticTypes);
        farStatic.matrix   = shadowMatrix[1];
        farStatic.revision = view.staticRevision();
        farStatic.valid    = true;
        }
      cmd.setDebugMarker(string_frm("ShadowMap #",i));
      view.prepareShadow(cmd, i, uint8_t(~DrawCommands::StaticTypes));
      // every texel is written by the copy
      cmd.setFramebuffer({}, {shadowMap[i], Tempest::Discard, Tempest::Preserve});
      cmd.setBinding(0, farStatic.depth, Sampler::nearest());
      cmd.setPipeline(shaders.copyDepth);
      cmd.draw(nullptr, 0, 3);
      view.drawShadow(cmd,fId,i,uint8_t(~DrawCommands::StaticTypes));
      shadowTurns.drawn[i] = true;
      continue;
      }
    cmd.setDebugMarker(string_frm("ShadowMap #",i));
    if(draw)
      view.prepareShadow(cmd, i);
    cmd.setFramebuffer({}, {shadowMap[i], 0.f, Tempest::Preserve});
    if(draw)
      view.drawShadow(cmd,fId,i);
    shadowTurns.drawn[i] = sunUp;
    }
  }

void Renderer::drawShadowResolve(Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  static bool light = true;
  if(!light)
    return;

  auto& scene = wview.sceneGlobals();
  cmd.setDebugMarker(settings.shadowMethod==ShadowMethod::VirtualShadowMap ? "DirectSunLight-VSM" : "DirectSunLight");

  auto originLwc = scene.originLwc;
  cmd.setPushData(&originLwc, sizeof(originLwc));
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
  cmd.setBinding(2, gbufNormal,  Sampler::nearest());
  cmd.setBinding(3, zbuffer,     Sampler::nearest());
  if(shadow.directLightPso==&shaders.vsmDirectLight) {
    cmd.setBinding(4, vsm.pageTbl);
    cmd.setBinding(6, vsm.pageData);
    cmd.setBinding(8, scene.vsmDbg);
    }
  else if(shadow.directLightPso==&shaders.directLightRq || shadow.directLightPso==&shaders.directLightMaskRq) {
    if(shadow.directLightPso==&shaders.directLightMaskRq) {
      cmd.setBinding(4, shadow.mask, Sampler::nearest());
      } else {
      for(size_t r=0; r<Resources::ShadowLayers; ++r) {
        if(shadowMap[r].isEmpty())
          continue;
        cmd.setBinding(4+r, shadowMap[r], Resources::shadowSampler());
        }
      }
    cmd.setBinding(6, scene.rtScene.tlas);
    cmd.setBinding(7, Sampler::bilinear());
    cmd.setBinding(8, scene.rtScene.tex);
    cmd.setBinding(9, scene.rtScene.vbo);
    cmd.setBinding(10,scene.rtScene.ibo);
    cmd.setBinding(11,scene.rtScene.rtDesc);
    }
  else if(shadow.directLightPso==&shaders.rtsmDirectLight) {
    cmd.setBinding(4, rtsm.outputImage);
    cmd.setBinding(5, rtsm.outputImageClr.isEmpty() ? Resources::fallbackBlack() : textureCast<Texture2d&>(rtsm.outputImageClr));
    }
  else if(shadow.directLightPso==&shaders.directLightMask) {
    cmd.setBinding(4, shadow.mask, Sampler::nearest());
    }
  else if(shadow.directLightPso==&shaders.directLightSh) {
    for(size_t r=0; r<Resources::ShadowLayers; ++r) {
      if(shadowMap[r].isEmpty())
        continue;
      cmd.setBinding(4+r, shadowMap[r], Resources::shadowSampler());
      }
    }

  cmd.setPipeline(*shadow.directLightPso);
  if(settings.shadowMethod==ShadowMethod::VirtualShadowMap) {
    cmd.setPushData(settings.vsmMipBias);
    cmd.setPipeline(*shadow.directLightPso);
    }
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::prepareCharacterCapsules(uint8_t fId, const Camera& camera) {
  // must match shader/lighting/character_capsules.glsl
  struct Group {
    Vec4     sphere;
    uint32_t first = 0, count = 0, padding0 = 0, padding1 = 0;
    };
  struct Header {
    uint32_t count = 0, padding[3] = {};
    Group    groups[64];
    };
  constexpr size_t   MaxGroups   = 64;
  constexpr size_t   MaxCapsules = 2048;
  constexpr float    Reach       = 3000; // cm from the camera, torch light rarely reaches further
  constexpr uint32_t Size        = sizeof(Header) + MaxCapsules*2*sizeof(Vec4);

  Header hdr;
  capsules.bones.clear();
  if(auto world = Gothic::inst().world(); world!=nullptr && (lights.directLightPso==&shaders.lightsRq || settings.rtShadows)) {
    const Vec3 cam = camera.originLwc();
    for(uint32_t i=0; i<world->npcCount() && hdr.count<MaxGroups; ++i) {
      const Npc* npc = world->npcById(i);
      if(npc==nullptr || (npc->position()-cam).length()>Reach)
        continue;
      const size_t first = capsules.bones.size();
      npc->shadowCapsules(capsules.bones);
      const size_t count = (capsules.bones.size()-first)/2;
      if(count==0 || capsules.bones.size()/2>MaxCapsules) {
        capsules.bones.resize(first);
        continue;
        }
      Vec3 lo = Vec3(capsules.bones[first].x, capsules.bones[first].y, capsules.bones[first].z), hi = lo;
      float maxR = 0;
      for(size_t c=first; c<capsules.bones.size(); ++c) {
        const auto& p = capsules.bones[c];
        lo = Vec3(std::min(lo.x,p.x), std::min(lo.y,p.y), std::min(lo.z,p.z));
        hi = Vec3(std::max(hi.x,p.x), std::max(hi.y,p.y), std::max(hi.z,p.z));
        maxR = std::max(maxR, p.w);
        }
      const Vec3 center = (lo+hi)*0.5f;
      auto& g  = hdr.groups[hdr.count++];
      g.sphere = Vec4(center.x, center.y, center.z, (hi-center).length() + maxR);
      g.first  = uint32_t(first/2);
      g.count  = uint32_t(count);
      }
    }

  capsules.data.resize(Size);
  std::memcpy(capsules.data.data(), &hdr, sizeof(hdr));
  std::memcpy(capsules.data.data()+sizeof(hdr), capsules.bones.data(), capsules.bones.size()*sizeof(Vec4));
  auto& buf = capsules.buf[fId];
  if(buf.byteSize()!=Size)
    buf = Resources::device().ssbo(BufferHeap::Upload, capsules.data.data(), Size); else
    buf.update(capsules.data.data(), 0, sizeof(hdr) + capsules.bones.size()*sizeof(Vec4));
  capsules.current = &buf;
  }

void Renderer::drawLights(Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  static bool light = true;
  if(!light)
    return;

  if(settings.shadowMethod==ShadowMethod::SoftwareRayTracing && !rtsm.outputImageClr.isEmpty())
    return;

  auto& scene   = wview.sceneGlobals();
  cmd.setDebugMarker("Point lights");

  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
  cmd.setBinding(2, gbufNormal,  Sampler::nearest());
  cmd.setBinding(3, zbuffer,     Sampler::nearest());
  cmd.setBinding(4, wview.lights().lightsSsbo());
  if(lights.directLightPso==&shaders.lightsVsm) {
    cmd.setBinding(5, vsm.pageTblOmni);
    cmd.setBinding(6, vsm.pageData);
    }
  if(lights.directLightPso==&shaders.lightsRq) {
    cmd.setBinding(12, *capsules.current);
    cmd.setBinding(6, scene.rtScene.tlas);
    cmd.setBinding(7, Sampler::bilinear());
    cmd.setBinding(8, scene.rtScene.tex);
    cmd.setBinding(9, scene.rtScene.vbo);
    cmd.setBinding(10,scene.rtScene.ibo);
    cmd.setBinding(11,scene.rtScene.rtDesc);
    }

  auto  originLwc = scene.originLwc;
  auto& ibo       = Resources::cubeIbo();
  cmd.setPushData(&originLwc, sizeof(originLwc));
  cmd.setPipeline(*lights.directLightPso);
  cmd.draw(nullptr,ibo, 0,ibo.size(), 0,wview.lights().size());
  }

void Renderer::drawSky(Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  auto& scene = wview.sceneGlobals();

  cmd.setDebugMarker("Sky");
  if(sky.quality==PathTrace) {
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, sky.transLut,     sky.sampler);
    cmd.setBinding(2, sky.multiScatLut, sky.sampler);
    cmd.setBinding(3, sky.cloudsLut,    Sampler::bilinear(ClampMode::ClampToEdge));
    cmd.setBinding(4, zbuffer, Sampler::nearest());
    cmd.setBinding(5, shadowMap[1], Resources::shadowSampler());
    cmd.setPipeline(shaders.skyPathTrace);
    cmd.draw(nullptr, 0, 3);
    return;
    }

  auto& skyShader = sky.quality==VolumetricLQ ? shaders.sky : shaders.skySep;
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, sky.transLut,     sky.sampler);
  cmd.setBinding(2, sky.multiScatLut, sky.sampler);
  cmd.setBinding(3, sky.viewLut,      sky.sampler);
  cmd.setBinding(4, sky.fogLut3D,     Sampler::bilinear(ClampMode::ClampToEdge));
  if(sky.quality!=VolumetricLQ)
    cmd.setBinding(5, sky.fogLut3DMs, Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(6, *wview.sky().cloudsDay()  .lay[0], Sampler::trillinear());
  cmd.setBinding(7, *wview.sky().cloudsDay()  .lay[1], Sampler::trillinear());
  cmd.setBinding(8, *wview.sky().cloudsNight().lay[0], Sampler::trillinear());
  cmd.setBinding(9, *wview.sky().cloudsNight().lay[1], Sampler::trillinear());
  cmd.setPipeline(skyShader);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::prepareSSAO(Encoder<CommandBuffer>& cmd, WorldView& wview) {
  if(!settings.zCloudShadowScale)
    return;
  // ssao
  struct PushSsao {
    Matrix4x4 proj;
    Matrix4x4 projInv;
    } push;
  push.proj    = proj;
  push.projInv = proj;
  push.projInv.inverse();

  auto& device = Resources::device();
  const bool halfResolution = settings.ssaoHalfResolution && device.properties().hasStorageFormat(TextureFormat::RG32F);
  const auto aoSize = halfResolution ? Size((zbuffer.w()+1)/2, (zbuffer.h()+1)/2) : zbuffer.size();
  const auto aoFormat = halfResolution ? TextureFormat::RG32F : ssao.aoFormat;
  if(ssao.ssaoBuf.size()!=aoSize || ssao.ssaoBuf.format()!=aoFormat || ssao.ssaoBlur.size()!=zbuffer.size()) {
    Resources::recycle(std::move(ssao.ssaoBuf));
    Resources::recycle(std::move(ssao.ssaoBlur));
    ssao.ssaoBuf  = device.image2d(aoFormat, aoSize);
    ssao.ssaoBlur = device.image2d(ssao.aoFormat, zbuffer.size());
    }

  cmd.setFramebuffer({});
  cmd.setDebugMarker("SSAO");

  cmd.setBinding(0, ssao.ssaoBuf);
  cmd.setBinding(1, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(2, gbufDiffuse, Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setBinding(3, gbufNormal,  Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setBinding(4, zbuffer,     Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setPushData(&push, sizeof(push));
  cmd.setPipeline(halfResolution ? shaders.ssaoHalf : shaders.ssao);
  cmd.dispatchThreads(ssao.ssaoBuf.size());

  cmd.setDebugMarker(halfResolution ? "SSAO upsample" : "SSAO blur");
  cmd.setBinding(0, ssao.ssaoBlur);
  cmd.setBinding(1, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  if(halfResolution)
    cmd.setBinding(2, ssao.ssaoBuf, Sampler::nearest(ClampMode::ClampToEdge));
  else
    cmd.setBinding(2, ssao.ssaoBuf);
  cmd.setBinding(3, zbuffer, Sampler::nearest(ClampMode::ClampToEdge));
  cmd.setPipeline(halfResolution ? shaders.ssaoUpsample : shaders.ssaoBlur);
  cmd.dispatchThreads(ssao.ssaoBlur.size());
  }

void Renderer::prepareShadowMask(Encoder<CommandBuffer>& cmd, WorldView& wview) {
  if(shadow.directLightPso!=&shaders.directLightMask && shadow.directLightPso!=&shaders.directLightMaskRq)
    return;
  auto& scene = wview.sceneGlobals();
  auto& mask  = usesImage2d(shadow.mask,    TextureFormat::RGBA16F, zbuffer.size());
  auto& tmp   = usesImage2d(shadow.maskTmp, TextureFormat::RGBA16F, zbuffer.size());

  if(settings.rtShadows) {
    cmd.setDebugMarker("Shadow-mask-RT");
    cmd.setFramebuffer({});
    auto originLwc = scene.originLwc;
    cmd.setPushData(&originLwc, sizeof(originLwc));
    cmd.setBinding(0,  scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1,  mask);
    cmd.setBinding(2,  gbufNormal, Sampler::nearest());
    cmd.setBinding(3,  zbuffer,    Sampler::nearest());
    cmd.setBinding(12, *capsules.current);
    cmd.setBinding(4,  shadowMap[0], Resources::shadowSampler());
    cmd.setBinding(5,  shadowMap[1], Resources::shadowSampler());
    cmd.setBinding(6,  scene.rtScene.tlas);
    cmd.setBinding(7,  Sampler::bilinear());
    cmd.setBinding(8,  scene.rtScene.tex);
    cmd.setBinding(9,  scene.rtScene.vbo);
    cmd.setBinding(10, scene.rtScene.ibo);
    cmd.setBinding(11, scene.rtScene.rtDesc);
    cmd.setPipeline(shaders.shadowMaskRt);
    cmd.dispatchThreads(mask.size());

    cmd.setDebugMarker("Shadow-blur");
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, tmp);
    cmd.setBinding(2, mask, Sampler::nearest());
    cmd.setPipeline(shaders.shadowBlurHRt);
    cmd.dispatchThreads(tmp.size());

    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, mask);
    cmd.setBinding(2, tmp, Sampler::nearest());
    cmd.setPipeline(shaders.shadowBlurVRt);
    cmd.dispatchThreads(mask.size());
    return;
    }
  auto& pen   = usesImage2d(shadow.penumbra, TextureFormat::RGBA16F, uint32_t(zbuffer.w()+1)/2, uint32_t(zbuffer.h()+1)/2);

  cmd.setDebugMarker("Shadow-mask");
  cmd.setFramebuffer({});
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, pen);
  cmd.setBinding(2, gbufNormal, Sampler::nearest());
  cmd.setBinding(3, zbuffer,    Sampler::nearest());
  cmd.setBinding(4, shadowMap[0], Resources::shadowSampler());
  cmd.setBinding(5, shadowMap[1], Resources::shadowSampler());
  cmd.setPipeline(shaders.shadowPenumbra);
  cmd.dispatchThreads(pen.size());

  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, mask);
  cmd.setBinding(2, gbufNormal, Sampler::nearest());
  cmd.setBinding(3, zbuffer,    Sampler::nearest());
  cmd.setBinding(4, shadowMap[0], Resources::shadowSampler());
  cmd.setBinding(5, shadowMap[1], Resources::shadowSampler());
  cmd.setBinding(6, pen, Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setPipeline(shaders.shadowMask);
  cmd.dispatchThreads(mask.size());

  cmd.setDebugMarker("Shadow-blur");
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, tmp);
  cmd.setBinding(2, mask, Sampler::nearest());
  cmd.setPipeline(shaders.shadowBlurH);
  cmd.dispatchThreads(tmp.size());

  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, mask);
  cmd.setBinding(2, tmp, Sampler::nearest());
  cmd.setPipeline(shaders.shadowBlurV);
  cmd.dispatchThreads(mask.size());
  }

void Renderer::prepareFog(Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  auto& scene  = wview.sceneGlobals();
  auto& device = Resources::device();

  if(sky.quality!=PathTrace) {
    cmd.setDebugMarker("Fog-lighting-volume");
    auto& shader = sky.quality==VolumetricLQ ? shaders.fogViewLut3d : shaders.fogViewLutSep;
    cmd.setFramebuffer({});
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, sky.transLut,     sky.sampler);
    cmd.setBinding(2, sky.multiScatLut, sky.sampler);
    cmd.setBinding(3, sky.cloudsLut,    Sampler::bilinear(ClampMode::ClampToEdge));
    cmd.setBinding(4, sky.fogLut3D,     Sampler::bilinear(ClampMode::ClampToEdge));
    if(sky.quality==VolumetricHQ || sky.quality==Epipolar)
      cmd.setBinding(5, sky.fogLut3DMs);
    cmd.setPipeline(shader);
    cmd.dispatchThreads(uint32_t(sky.fogLut3D.w()), uint32_t(sky.fogLut3D.h()));
    }

  if(settings.shadowMethod==ShadowMethod::VirtualShadowMap && !settings.pathTraceEnabled && (sky.quality==VolumetricHQ || sky.quality==Epipolar)) {
    cmd.setFramebuffer({});
    cmd.setDebugMarker("VSM-epipolar-fog");
    cmd.setBinding(0, epipolar.epTrace);
    cmd.setBinding(1, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(2, epipolar.epipoles);
    cmd.setBinding(3, vsm.pageTbl);
    cmd.setBinding(4, vsm.pageData);
    cmd.setPipeline(shaders.vsmFogShadow);
    cmd.dispatchThreads(epipolar.epTrace.size());
    }

  switch(sky.quality) {
    case None:
    case VolumetricLQ:
      break;
    case VolumetricHQ: {
      cmd.setDebugMarker("Fog-sunshaft-occlusion");
      const bool epipolarOcclusion = settings.shadowMethod==ShadowMethod::VirtualShadowMap && !settings.pathTraceEnabled;
      // 32 shadow map taps per pixel; the fog pass scales its lookup to the occlusion size
      auto occlusionSize = zbuffer.size();
      if(sky.fogHalfResolution && !epipolarOcclusion)
        occlusionSize = Size((occlusionSize.w+1)/2, (occlusionSize.h+1)/2);
      auto& occlusionLut = usesImage2d(sky.occlusionLut, TextureFormat::R32U, occlusionSize);
      if(epipolarOcclusion) {
        cmd.setFramebuffer({});
        cmd.setBinding(0, occlusionLut);
        cmd.setBinding(1, epipolar.epTrace);
        cmd.setBinding(2, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
        cmd.setBinding(3, epipolar.epipoles);
        cmd.setBinding(4, zbuffer);
        cmd.setPipeline(shaders.fogEpipolarOcclusion);
        cmd.dispatchThreads(zbuffer.size());
        } else {
        cmd.setFramebuffer({});
        cmd.setBinding(2, zbuffer, Sampler::nearest());
        cmd.setBinding(3, scene.uboGlobal[SceneGlobals::V_Main]);
        cmd.setBinding(4, occlusionLut);
        cmd.setBinding(5, shadowMap[1], Resources::shadowSampler());
        cmd.setPipeline(shaders.fogOcclusion);
        cmd.dispatchThreads(occlusionLut.size());
        }
      break;
      }
    case Epipolar:{
      // experimental
      if(vsm.fogDbg.isEmpty())
        vsm.fogDbg = device.image2d(sky.lutRGBFormat, 1024, 2*1024);
      cmd.setFramebuffer({});
      cmd.setDebugMarker("VSM-trace");
      cmd.setBinding(0, vsm.fogDbg);
      cmd.setBinding(1, epipolar.epTrace);
      cmd.setBinding(2, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
      cmd.setBinding(3, epipolar.epipoles);
      cmd.setBinding(4, zbuffer);
      cmd.setBinding(5, sky.transLut,   sky.sampler);
      cmd.setBinding(6, sky.cloudsLut,  Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setBinding(7, sky.fogLut3DMs, Sampler::bilinear(ClampMode::ClampToEdge));
      cmd.setPipeline(shaders.vsmFogTrace);
      cmd.dispatchThreads(epipolar.epTrace.size());
      break;
      }
    case PathTrace: {
      break;
      }
    }

  // the rays fade within a third of the screen from the sun, so a sun far off screen adds nothing
  sky.sunShaftsActive = false;
  if(sky.quality==VolumetricHQ && settings.sunShafts && !shaders.sunShafts.isEmpty()) {
    const Vec3 sun = wview.mainLight().dir();
    Vec4 clip = Vec4(sun.x, sun.y, sun.z, 0);
    viewProj.project(clip);
    sky.sunShaftsActive = sun.y>0 && clip.w>0 && std::abs(clip.x/clip.w)<1.7f && std::abs(clip.y/clip.w)<1.7f;
    }
  if(sky.sunShaftsActive) {
    auto& shafts = usesImage2d(sky.sunShafts, TextureFormat::R16, uint32_t(zbuffer.w()+3)/4, uint32_t(zbuffer.h()+3)/4);
    cmd.setDebugMarker("Sun-shafts");
    cmd.setFramebuffer({});
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, shafts);
    cmd.setBinding(2, zbuffer, Sampler::nearest(ClampMode::ClampToEdge));
    cmd.setPipeline(shaders.sunShaftsTrace);
    cmd.dispatchThreads(shafts.size());
    }
  }

void Renderer::prepareEpipolar(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  const bool doVolumetricFog = sky.quality!=VolumetricLQ && sky.quality!=PathTrace;
  if(!doVolumetricFog ||
     (settings.shadowMethod!=ShadowMethod::VirtualShadowMap && settings.shadowMethod!=ShadowMethod::SoftwareRayTracing)) {
    return;
    }

  auto& scene  = wview.sceneGlobals();

  auto& epTrace      = usesImage2d(epipolar.epTrace,  TextureFormat::R16,  1024, 2*1024);
  auto& epipoles     = usesSsbo   (epipolar.epipoles, shaders.fogEpipolarVsm.sizeofBuffer(3, size_t(epipolar.epTrace.h())));
  auto& occlusionLut = usesImage2d(sky.occlusionLut, TextureFormat::R32U, zbuffer.size());

  cmd.setDebugMarker("Fog-epipolar");
  cmd.setFramebuffer({});
  cmd.setBinding(0, occlusionLut);
  cmd.setBinding(1, epTrace);
  cmd.setBinding(2, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(3, epipoles);
  cmd.setBinding(4, zbuffer);
  if(settings.shadowMethod==ShadowMethod::VirtualShadowMap)
    cmd.setPipeline(shaders.fogEpipolarVsm);
  else if(settings.shadowMethod==ShadowMethod::SoftwareRayTracing)
    cmd.setPipeline(shaders.fogEpipolarVsm);
  cmd.dispatch(uint32_t(epTrace.h()));
  }

void Renderer::prepareLightsBvh(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  if(!Shaders::isLightsTreeSupported())
    return;

  struct Push {
    uint32_t numLightsPot;
    uint32_t numLights;
    } push = {};
  const uint32_t numLights = uint32_t(wview.lights().size());
  push.numLightsPot = nextPot(numLights);
  push.numLights    = numLights;

  auto& lightsSsbo = wview.lights().lightsSsbo();
  auto& bvhMorton  = usesSsbo(lightsTree.bvhMorton,   shaders.lightsBvh.sizeofBuffer(1, push.numLightsPot));
  auto& bvhAlux    = usesSsbo(lightsTree.bvhAlux,     shaders.lightsBvh.sizeofBuffer(2, numLights * 2));
  auto& ctrl       = usesSsboInit(lightsTree.bvhCtrl, shaders.lightsBvh.sizeofBuffer(3, (numLights + 31 )/32));

  const bool ltree = settings.pathTraceEnabled;
  const bool lbvh  = (settings.giMethod==GiMethod::IrrC);

  cmd.setDebugMarker("LightsTree");
  cmd.setFramebuffer({});
  cmd.setPushData(push);
  cmd.setBinding(0, lightsSsbo);
  cmd.setBinding(1, bvhMorton);
  cmd.setBinding(2, bvhAlux);
  cmd.setBinding(3, ctrl);

  cmd.setPipeline(shaders.lightsMorton);
  cmd.dispatch(1); // single pass, for simplicity

  if(ltree) {
    auto& tree = usesSsbo(lightsTree.tree, shaders.lightsTree.sizeofBuffer(4, numLights * 2));
    cmd.setBinding(4, tree);
    cmd.setPipeline(shaders.lightsTopology);
    cmd.dispatchThreads(numLights);

    cmd.setPipeline(shaders.lightsTree);
    cmd.dispatchThreads(numLights);
    }

  if(lbvh) {
    auto& bvh = usesSsbo(lightsTree.bvh, shaders.lightsBvh.sizeofBuffer(4, numLights * 2));
    cmd.setBinding(4, bvh);
    cmd.setPipeline(shaders.lightsTopology);
    cmd.dispatchThreads(numLights);

    cmd.setPipeline(shaders.lightsBvh);
    cmd.dispatchThreads(numLights);
    }
  }

void Renderer::prepareSurfels(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview) {
  static bool enable = true;
  if(!enable)
    return;

  if(settings.giMethod!=GiMethod::IrrC || !settings.zCloudShadowScale)
    return;

  const uint32_t maxSurfels = surf.maxSurfels;
  const int32_t  TileSize   = 96;
  const int32_t  LargeTile  = 128;
  const auto     binCount   = tileCount(zbuffer.size(), TileSize);

  auto& scene    = wview.sceneGlobals();
  auto& irrImage = usesImage2d (surf.irrImage, TextureFormat::RGBA16F, zbuffer.size());
  auto& surfels  = usesSsboInit(surf.surfels,  shaders.surfAlloc.sizeofBuffer(4, maxSurfels));

  auto& surfCnts = usesImage2d(surf.surfCnts, TextureFormat::R32U, binCount);
  auto& surfBins = usesImage2d(surf.surfBins, TextureFormat::R32U, binCount);
  auto& surfList = usesSsbo   (surf.surfList, 16*maxSurfels*sizeof(uint32_t));

  struct Push {
    Vec3     originLwc;
    uint32_t tileSize;
    uint32_t pass;
    } push = {};
  push.originLwc = scene.originLwc;
  push.tileSize  = uint32_t(TileSize);
  push.pass      = 0;

  cmd.setDebugMarker("Surfels");

  if(surf.gbuffFree.isEmpty()) {
    auto& gbuffFree = usesSsbo(surf.gbuffFree, shaders.surfFList.sizeofBuffer(0, maxSurfels));
    cmd.setPushData(surf.gbufTilesX);
    cmd.setBinding(0, gbuffFree);
    cmd.setPipeline(shaders.surfFList);
    cmd.dispatchThreads(maxSurfels);
    }

  // prev-frame
  {
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, zbuffer);
    cmd.setBinding(2, surfels);

    cmd.setPipeline(shaders.surfUpdate);
    cmd.dispatchThreads(maxSurfels);

    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, hiz.hiZ);
    cmd.setBinding(2, zbuffer);
    cmd.setBinding(3, surfels);
    cmd.setBinding(4, surf.gbuffFree);
    cmd.setPushData(scene.znear);

    cmd.setPipeline(shaders.surfCulling);
    cmd.dispatchThreads(maxSurfels);

    cmd.setPipeline(shaders.surfCompact);
    cmd.dispatch(1);
  }

  static bool rays = true;
  if(rays) {
    surfelsTrace(cmd, wview, surfels, false);
    }

  static bool apply = true;
  if(apply) {
    surfelsBinning(cmd, wview, TileSize, false);
    surfelsApply(cmd, wview, TileSize, false);
    }

  // current-frame
  static bool alloc = true;
  if(alloc) {
    cmd.setPushData(push);
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, irrImage);
    cmd.setBinding(2, gbufNormal);
    cmd.setBinding(3, zbuffer);
    cmd.setBinding(4, surfels);
    cmd.setBinding(5, surf.gbuffFree);

    const auto tc = tileCount(zbuffer.size(), LargeTile);
    cmd.setPipeline(shaders.surfAlloc);
    cmd.dispatch(tc);
    }

  static bool gc = true;
  if(gc) {
    surfelsBinning(cmd, wview, TileSize, false);

    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(3, surfels);
    //
    cmd.setBinding(6, surfCnts);
    cmd.setBinding(7, surfBins);
    cmd.setBinding(8, surfList);

    //cmd.setPushData(push);
    //cmd.setPipeline(shaders.surfBinSort); // assist with stable GC
    //cmd.dispatch(surfBins.size());

    cmd.setPushData(push);
    cmd.setPipeline(shaders.surfDecimate);
    cmd.dispatchThreads(maxSurfels);
    }

  if(rays) {
    surfelsTrace(cmd, wview, surfels, true);
    }

  if(apply) {
    surfelsBinning(cmd, wview, TileSize, true);
    surfelsApply(cmd, wview, TileSize, true);
    }
  }

void Renderer::surfelsApply(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview, int32_t tileSize, bool postPass) {
  auto& scene = wview.sceneGlobals();

  auto& irrImage  = surf.irrImage;
  auto& surfels   = surf.surfels;
  auto& surfCnts  = surf.surfCnts;
  auto& surfBins  = surf.surfBins;
  auto& surfList  = surf.surfList;

  // auto& irrImage2 = usesAttachment(surf.irrImage2, TextureFormat::RGBA16F, zbuffer.size());
  // (void)irrImage2;

  struct Push {
    Vec3     originLwc;
    uint32_t tileSize;
    uint32_t pass;
    } push = {};
  push.originLwc = scene.originLwc;
  push.tileSize  = uint32_t(tileSize);
  push.pass      = postPass ? 1 : 0;

  cmd.setPushData(push);
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, irrImage);
  cmd.setBinding(2, gbufNormal);
  cmd.setBinding(3, zbuffer);
  cmd.setBinding(4, surfels);
  //
  cmd.setBinding(6, surfCnts);
  cmd.setBinding(7, surfBins);
  cmd.setBinding(8, surfList);

  cmd.setPipeline(shaders.surfApply);
  cmd.dispatchThreads(zbuffer.size());
  }

void Renderer::surfelsBinning(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview, int32_t tileSize, bool postPass) {
  const  uint32_t maxSurfels = surf.maxSurfels;

  auto& scene       = wview.sceneGlobals();
  auto& surfels     = surf.surfels;
  auto& binCtrl     = usesSsboInit(surf.surfBinsCtrl, sizeof(uint32_t));
  auto& surfCnts    = surf.surfCnts;
  auto& surfBins    = surf.surfBins;
  auto& surfList    = surf.surfList;

  struct Push {
    int32_t tileSize;
    int32_t allocPass;
    int32_t postPass;
    } push = {};
  push.tileSize = tileSize;
  push.postPass = postPass ? 1 : 0;

  cmd.setPushData(push);
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, binCtrl);
  cmd.setBinding(2, surfels);
  cmd.setBinding(3, surfCnts);
  cmd.setBinding(4, surfBins);
  cmd.setBinding(5, surfList);

  cmd.setPipeline(shaders.surfBinClear);
  cmd.dispatchThreads(surfBins.size());

  push.allocPass = 0;
  cmd.setPushData(push);
  cmd.setPipeline(shaders.surfBinPass);
  cmd.dispatchThreads(maxSurfels); //TODO: indirect

  cmd.setPipeline(shaders.surfBinAlloc);
  cmd.dispatchThreads(surfBins.size());

  push.allocPass = 1;
  cmd.setPushData(push);
  cmd.setPipeline(shaders.surfBinPass);
  cmd.dispatchThreads(maxSurfels);
  }

void Renderer::surfelsTrace(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview, StorageBuffer& surfels, bool postPass) {
  static int giMethod = 0;

  auto& scene = wview.sceneGlobals();

  const Tempest::ComputePipeline* pso = &shaders.surfRaycast;
  if(giMethod==1)
    pso = &shaders.surfPathtrace;

  const uint32_t gbufX = surf.gbufTilesX * uint32_t(surf.gbufTile.x);
  const uint32_t gbufY = surf.gbufTilesY * uint32_t(surf.gbufTile.y);

  auto& gbuffDiff = usesImage2d(surf.gbuffDiff, TextureFormat::RGBA8, gbufX, gbufY);
  auto& gbuffNorm = usesImage2d(surf.gbuffNorm, TextureFormat::RGBA8, gbufX, gbufY);
  auto& gbuffHitT = usesImage2d(surf.gbuffHitT, TextureFormat::R16,   gbufX, gbufY);

  const uint32_t pass = postPass ? 1 : 0;
  cmd.setPushData(pass);
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, surfels);
  cmd.setBinding(2, sky.viewCldLut, sky.sampler);
  cmd.setBinding(3, gbuffDiff);
  cmd.setBinding(4, gbuffNorm);
  cmd.setBinding(5, gbuffHitT);
  cmd.setBinding(6, scene.rtScene.tlas);
  cmd.setBinding(7, Sampler::trillinear());
  cmd.setBinding(8, scene.rtScene.tex);
  cmd.setBinding(9, scene.rtScene.vbo);
  cmd.setBinding(10,scene.rtScene.ibo);
  cmd.setBinding(11,scene.rtScene.rtDesc);
  cmd.setBinding(12,shadowMap[1]);
  cmd.setBinding(13,lightsTree.bvh);

  cmd.setPipeline(*pso);
  const uint32_t offset = postPass ? sizeof(uint32_t) : 0;
  if(!(giMethod==0 && postPass==false)) {
    cmd.dispatchIndirect(surfels, offset);
    // cmd.dispatchThreads(maxSurfels);
    }

  if(giMethod==0) {
    cmd.setPipeline(shaders.surLighting);
    cmd.dispatchIndirect(surfels, offset);
    }
  }

void Renderer::prepareIrradiance(Encoder<CommandBuffer>& cmd, WorldView& wview) {
  auto& scene = wview.sceneGlobals();

  cmd.setDebugMarker("Irradiance");
  cmd.setFramebuffer({});
  cmd.setBinding(0, sky.irradianceLut);
  cmd.setBinding(1, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(2, sky.viewCldLut, sky.sampler);
  cmd.setPipeline(shaders.irradiance);
  cmd.dispatch(1);
  }

void Renderer::prepareGi(Encoder<CommandBuffer>& cmd, WorldView& wview) {
  if(settings.giMethod==GiMethod::Ddgi && settings.zCloudShadowScale) {
    prepareDdgi(cmd, wview);
    return;
    }
  if(settings.giMethod!=GiMethod::Probes || !settings.zCloudShadowScale) {
    return;
    }

  const bool fisrtFrame = gi.voteTable.isEmpty();

  auto& hashTable          = usesSsbo(gi.hashTable, 2'097'152*sizeof(uint32_t)); // 8MB
  auto& voteTable          = usesSsbo(gi.voteTable, gi.hashTable.byteSize());
  auto& probes             = usesSsbo(gi.probes,    gi.maxProbes*32 + 64);       // probes and header
  auto& freeList           = usesSsbo(gi.freeList,  gi.maxProbes*sizeof(uint32_t) + sizeof(int32_t));
  auto& probesGBuffDiff    = usesImage2d(gi.probesGBuffDiff,    TextureFormat::RGBA8, gi.atlasDim*16, gi.atlasDim*16); // 16x16 tile
  auto& probesGBuffNorm    = usesImage2d(gi.probesGBuffNorm,    TextureFormat::RGBA8, gi.atlasDim*16, gi.atlasDim*16);
  auto& probesGBuffRayT    = usesImage2d(gi.probesGBuffRayT,    TextureFormat::R16,   gi.atlasDim*16, gi.atlasDim*16);
  auto& probesLighting     = usesImage2d(gi.probesLighting,     TextureFormat::R11G11B10UF, gi.atlasDim*3, gi.atlasDim*2);
  auto& probesLightingPrev = usesImage2d(gi.probesLightingPrev, TextureFormat::R11G11B10UF, uint32_t(gi.probesLighting.w()), uint32_t(gi.probesLighting.h()));

  const auto&  scene   = wview.sceneGlobals();
  const size_t maxHash = hashTable.byteSize()/sizeof(uint32_t);

  cmd.setFramebuffer({});
  if(fisrtFrame) {
    cmd.setDebugMarker("GI-Init");
    cmd.setBinding(0, voteTable);
    cmd.setBinding(1, hashTable);
    cmd.setBinding(2, probes);
    cmd.setBinding(3, freeList);
    cmd.setPipeline(shaders.probeInit);
    cmd.dispatch(1);
    cmd.setPipeline(shaders.probeClearHash);
    cmd.dispatchThreads(maxHash);

    cmd.setBinding(0, probesLighting);
    cmd.setBinding(1, Resources::fallbackBlack());
    cmd.setPipeline(shaders.copyImg);
    cmd.dispatchThreads(probesLighting.size());
    }

  static bool alloc = true;
  cmd.setDebugMarker("GI-Alloc");
  cmd.setBinding(0, voteTable);
  cmd.setBinding(1, hashTable);
  cmd.setBinding(2, probes);
  cmd.setBinding(3, freeList);
  cmd.setPipeline(shaders.probeClear);
  cmd.dispatchThreads(maxHash);

  if(alloc) {
    cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
    cmd.setBinding(2, gbufNormal,  Sampler::nearest());
    cmd.setBinding(3, zbuffer,     Sampler::nearest());
    cmd.setBinding(4, voteTable);
    cmd.setBinding(5, hashTable);
    cmd.setBinding(6, probes);
    cmd.setBinding(7, freeList);
    cmd.setPipeline(shaders.probeVote);
    cmd.dispatchThreads(sceneDepth.size());

    cmd.setBinding(0, voteTable);
    cmd.setBinding(1, hashTable);
    cmd.setBinding(2, probes);
    cmd.setBinding(3, freeList);
    cmd.setPipeline(shaders.probePrune);
    cmd.dispatchThreads(gi.maxProbes);

    cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
    cmd.setBinding(2, gbufNormal,  Sampler::nearest());
    cmd.setBinding(3, zbuffer,     Sampler::nearest());
    cmd.setBinding(4, voteTable);
    cmd.setBinding(5, hashTable);
    cmd.setBinding(6, probes);
    cmd.setBinding(7, freeList);
    cmd.setPipeline(shaders.probeAlocation);
    cmd.dispatchThreads(sceneDepth.size());
    }

  cmd.setDebugMarker("GI-Trace");
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, probesGBuffDiff);
  cmd.setBinding(2, probesGBuffNorm);
  cmd.setBinding(3, probesGBuffRayT);
  cmd.setBinding(4, hashTable);
  cmd.setBinding(5, probes);
  cmd.setBinding(6, scene.rtScene.tlas);
  cmd.setBinding(7, Sampler::bilinear());
  cmd.setBinding(8, scene.rtScene.tex);
  cmd.setBinding(9, scene.rtScene.vbo);
  cmd.setBinding(10,scene.rtScene.ibo);
  cmd.setBinding(11,scene.rtScene.rtDesc);
  cmd.setPipeline(shaders.probeTrace);
  cmd.dispatch(1024); // TODO: dispath indirect?

  cmd.setDebugMarker("GI-HashMap");
  cmd.setBinding(0, voteTable);
  cmd.setBinding(1, hashTable);
  cmd.setBinding(2, probes);
  cmd.setBinding(3, freeList);
  cmd.setPipeline(shaders.probeClearHash);
  cmd.dispatchThreads(maxHash);
  cmd.setPipeline(shaders.probeMakeHash);
  cmd.dispatchThreads(gi.maxProbes);

  cmd.setDebugMarker("GI-Lighting");
  cmd.setBinding(0, probesLightingPrev);
  cmd.setBinding(1, probesLighting);
  cmd.setPipeline(shaders.copyImg);
  cmd.dispatchThreads(probesLighting.size());

  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, probesLighting);
  cmd.setBinding(2, probesGBuffDiff, Sampler::nearest());
  cmd.setBinding(3, probesGBuffNorm, Sampler::nearest());
  cmd.setBinding(4, probesGBuffRayT, Sampler::nearest());
  cmd.setBinding(5, sky.viewCldLut,  sky.sampler);
  cmd.setBinding(6, shadowMap[1],    Sampler::bilinear());
  cmd.setBinding(7, probesLightingPrev, Sampler::nearest());
  cmd.setBinding(8, hashTable);
  cmd.setBinding(9, probes);
  cmd.setPipeline(shaders.probeLighting);
  cmd.dispatch(1024);
  }

void Renderer::prepareDdgi(Encoder<CommandBuffer>& cmd, WorldView& wview) {
  // must match lighting/ddgi/ddgi_common.glsl
  const IVec3    dims     = {32,16,32};
  const uint32_t cascades = 3;
  const uint32_t count    = uint32_t(dims.x*dims.y*dims.z)*cascades;
  const uint32_t tiles   = 128;
  const float    spacing = 250;

  auto& device = Resources::device();
  auto& rays   = usesImage2d(ddgi.rays,       TextureFormat::RGBA16F, 64*tiles, count/tiles);
  auto& irr    = usesImage2d(ddgi.irradiance, TextureFormat::RGBA16F, tiles*8,  (count/tiles)*8);
  auto& dist   = usesImage2d(ddgi.distance,   TextureFormat::RGBA16F, tiles*16, (count/tiles)*16);
  auto& half   = usesImage2d(ddgi.half,       TextureFormat::RGBA16F, uint32_t(zbuffer.w()+1)/2, uint32_t(zbuffer.h()+1)/2);
  if(ddgi.probes.byteSize()!=count*sizeof(uint32_t)*8)
    ddgi.probes = device.ssbo(nullptr, count*sizeof(uint32_t)*8);

  for(uint32_t c=0; c<cascades; ++c) {
    const float s = spacing*float(1u<<(2*c));
    ddgi.push.origin[c][0] = int(std::floor(ddgi.camPos.x/s)) - dims.x/2;
    ddgi.push.origin[c][1] = int(std::floor(ddgi.camPos.y/s)) - dims.y/2;
    ddgi.push.origin[c][2] = int(std::floor(ddgi.camPos.z/s)) - dims.z/2;
    }
  ddgi.push.frame++;

  // A time skip (sleeping, the console) moves the sun at once; the slow blend would keep the old light for
  // many seconds, which the new exposure blows out. The scene uniforms see the new sun a frame later, so
  // the probes are refreshed in the three frames after the jump; push.reset counts them down from 3.
  const Vec3 sunDir = wview.mainLight().dir();
  if(Vec3::dotProduct(sunDir, ddgi.sunDir) < std::cos(5.f*float(M_PI)/180.f))
    ddgi.resetFrames = 4;
  ddgi.sunDir     = sunDir;
  ddgi.push.reset = ddgi.resetFrames<4 ? ddgi.resetFrames : 0;
  if(ddgi.resetFrames>0)
    --ddgi.resetFrames;

  auto& scene = wview.sceneGlobals();
  cmd.setFramebuffer({});

  // point lights that reach the grid; hits up to a few meters outside of it still get torch light
  auto& lightList = usesSsbo(ddgi.lightList, 256*sizeof(uint32_t));
  struct LightsPush {
    Vec3     gridMin;
    uint32_t numLights = 0;
    Vec3     gridMax;
    } lp;
  const float margin = 1000;
  lp.gridMin   = Vec3(float(ddgi.push.origin[0][0]), float(ddgi.push.origin[0][1]), float(ddgi.push.origin[0][2]))*spacing - Vec3(margin);
  lp.gridMax   = lp.gridMin + Vec3(float(dims.x), float(dims.y), float(dims.z))*spacing + Vec3(2*margin);
  lp.numLights = uint32_t(wview.lights().size());
  cmd.setDebugMarker("GI-Probes-Lights");
  cmd.setBinding(0, wview.lights().lightsSsbo());
  cmd.setBinding(1, lightList);
  cmd.setPushData(lp);
  cmd.setPipeline(shaders.ddgiLightsClear);
  cmd.dispatch(1);
  cmd.setPipeline(shaders.ddgiLights);
  cmd.dispatchThreads(std::max<uint32_t>(lp.numLights, 1));

  auto& schedule = usesSsbo(ddgi.schedule, (4+count)*sizeof(uint32_t));
  cmd.setDebugMarker("GI-Probes-Schedule");
  cmd.setBinding(0, ddgi.probes);
  cmd.setBinding(1, schedule);
  cmd.setPushData(ddgi.push);
  cmd.setPipeline(shaders.ddgiScheduleClear);
  cmd.dispatch(1);
  cmd.setPipeline(shaders.ddgiSchedule);
  cmd.dispatchThreads(count);

  cmd.setDebugMarker("GI-Probes-Trace");
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, rays);
  cmd.setBinding(2, ddgi.probes);
  cmd.setBinding(3, sky.viewCldLut, sky.sampler);
  cmd.setBinding(4, shadowMap[1],   Sampler::bilinear());
  cmd.setBinding(5, irr,            Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(6, scene.rtScene.tlas);
  cmd.setBinding(7, Sampler::bilinear());
  cmd.setBinding(8, scene.rtScene.tex);
  cmd.setBinding(9, scene.rtScene.vbo);
  cmd.setBinding(10,scene.rtScene.ibo);
  cmd.setBinding(11,scene.rtScene.rtDesc);
  cmd.setBinding(12,dist,           Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(13,wview.lights().lightsSsbo());
  cmd.setBinding(14,lightList);
  cmd.setBinding(15,schedule);
  cmd.setPushData(ddgi.push);
  cmd.setPipeline(shaders.ddgiTrace);
  cmd.dispatchIndirect(schedule, 0);

  // distance first: the irradiance pass marks the probes as up to date
  cmd.setDebugMarker("GI-Probes-Blend");
  cmd.setBinding(0, rays, Sampler::nearest());
  cmd.setBinding(1, dist);
  cmd.setBinding(2, ddgi.probes);
  cmd.setBinding(3, schedule);
  cmd.setPushData(ddgi.push);
  cmd.setPipeline(shaders.ddgiBlendDist);
  cmd.dispatchIndirect(schedule, 0);

  cmd.setBinding(0, rays, Sampler::nearest());
  cmd.setBinding(1, irr);
  cmd.setBinding(2, ddgi.probes);
  cmd.setBinding(3, schedule);
  cmd.setPushData(ddgi.push);
  cmd.setPipeline(shaders.ddgiBlendIrr);
  cmd.dispatchIndirect(schedule, 0);

  cmd.setDebugMarker("GI-Probes-Apply");
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, half);
  cmd.setBinding(2, gbufNormal, Sampler::nearest());
  cmd.setBinding(3, zbuffer,    Sampler::nearest());
  cmd.setBinding(4, sky.irradianceLut);
  cmd.setBinding(5, irr,        Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(6, dist,       Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(7, ddgi.probes);
  cmd.setPushData(ddgi.push);
  cmd.setPipeline(shaders.ddgiApply);
  cmd.dispatchThreads(half.size());

  if(sky.quality==VolumetricHQ) {
    if(ddgi.fog.isEmpty())
      ddgi.fog = device.image3d(TextureFormat::RGBA16F, 64, 32, 32);
    cmd.setDebugMarker("GI-Probes-Fog");
    cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
    cmd.setBinding(1, ddgi.fog);
    cmd.setBinding(2, sky.irradianceLut);
    cmd.setBinding(3, irr,  Sampler::bilinear(ClampMode::ClampToEdge));
    cmd.setBinding(4, dist, Sampler::bilinear(ClampMode::ClampToEdge));
    cmd.setBinding(5, ddgi.probes);
    cmd.setPushData(ddgi.push);
    cmd.setPipeline(shaders.ddgiFog);
    cmd.dispatchThreads(uint32_t(ddgi.fog.w()), uint32_t(ddgi.fog.h()), uint32_t(ddgi.fog.d()));
    }
  }

void Renderer::prepareExposure(Encoder<CommandBuffer>& cmd, WorldView& wview) {
  auto& scene = wview.sceneGlobals();

  auto sunDir = wview.sky().sunLight().dir();
  struct Push {
    float baseL        = 0.0;
    float sunOcclusion = 1.0;
    };
  Push push;
  push.sunOcclusion = smoothstep(0.0f, 0.01f, sunDir.y);

  static float override = 0;
  static float add      = 1.5f;
  if(override>0)
    push.baseL = override;
  push.baseL += add;

  cmd.setDebugMarker("Exposure");
  cmd.setFramebuffer({});
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, sky.viewCldLut, sky.sampler);
  cmd.setBinding(2, sky.transLut,   Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(3, sky.cloudsLut,  Sampler::bilinear(ClampMode::ClampToEdge));
  cmd.setBinding(4, sky.irradianceLut);
  cmd.setPushData(&push, sizeof(push));
  cmd.setPipeline(shaders.skyExposure);
  cmd.dispatch(1);
  }

void Renderer::checkHoles(Encoder<CommandBuffer>& cmd, WorldView& wview, uint8_t fId) {
  // Missing world geometry shows the sky below the horizon (seen on Adreno 829). Logged so reports show where.
  // Only on Adreno: reading the counts back crashed Mali-G78 (Pixel 6a) as soon as a game started.
  static const bool adreno = std::string_view(Resources::device().properties().name).find("Adreno")!=std::string_view::npos;
  if(!adreno)
    return;
  auto& b = holes.buf[fId];
  if(holes.pending[fId]) {
    // this frame slot's fence has passed, the counts are ready
    uint32_t c[2] = {};
    Resources::device().readBytes(b, c, sizeof(c));
    holes.pending[fId] = false;
    const uint64_t now = Application::tickCount();
    if(c[1]>0 && c[0]*100>c[1] && (holes.lastLog==0 || now-holes.lastLog>10000)) {
      holes.lastLog = now;
      const auto pl = Gothic::inst().player();
      const Vec3 p  = pl ? pl->position() : Vec3();
      Log::i("Holes in the world: ", c[0]*100/c[1], "% of the screen, at ",
             int(p.x), " ", int(p.y), " ", int(p.z), " facing ", int(pl ? pl->rotation() : 0.f));
      }
    }
  if(holes.frame++%16!=0)
    return;

  const uint32_t zero[2] = {};
  if(b.isEmpty())
    b = Resources::device().ssbo(BufferHeap::Readback, zero, sizeof(zero));
  else
    b.update(zero, 0, sizeof(zero));

  auto& scene = wview.sceneGlobals();
  cmd.setDebugMarker("HoleCheck");
  cmd.setFramebuffer({});
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, zbuffer, Sampler::nearest());
  cmd.setBinding(2, b);
  cmd.setPipeline(shaders.skyHoleCheck);
  cmd.dispatchThreads(size_t(zbuffer.w()+3)/4, size_t(zbuffer.h()+3)/4);
  holes.pending[fId] = true;
  }

void Renderer::drawPathtrace(Tempest::Encoder<Tempest::CommandBuffer>& cmd, WorldView& wview, uint8_t fId) {
  if(wview.sceneGlobals().rtScene.tlas.isEmpty())
    return;

  if(!Resources::device().properties().hasAttachFormat(Tempest::RGBA16F))
    return;

  static bool enable = true;
  if(!enable)
    return;

  if(!settings.pathTraceEnabled)
    return;

  if(pt.frame.size()!=sceneLinear.size()) {
    Resources::recycle(std::move(pt.frame));
    pt.frame = Resources::device().attachment(Tempest::RGBA16F, sceneLinear.size());
    }

  wview.visibilityPass(cmd, 0);
  wview.visibilityPass(cmd, 1);

  cmd.setFramebuffer({});
  prepareSky(cmd, wview);
  prepareIrradiance(cmd,wview);
  prepareExposure(cmd,wview);

  drawShadowMap(cmd,fId,wview);

  static float eps = 2.f;
  for(int i=0; i<16; ++i) {
    float a = viewProj.data()[i];
    float b = pt.mvpLast.data()[i];
    if(std::abs(a-b)>eps) {
      pt.numFrames = 0;
      break;
      }
    }

  if(pt.numFrames==0)
    pt.mvpLast = viewProj;

  struct Push {
    uint32_t numFrames;
    };
  Push push;
  push.numFrames = pt.numFrames; ++pt.numFrames;

  if(push.numFrames==0)
    cmd.setFramebuffer({{pt.frame, Vec4(0), Tempest::Preserve}}, {zbuffer, 1, Tempest::Preserve}); else
    cmd.setFramebuffer({{pt.frame, Tempest::Preserve, Tempest::Preserve}}, {zbuffer, 1, Tempest::Preserve});
  auto& scene = wview.sceneGlobals();
  cmd.setDebugMarker("Pathtrace");
  cmd.setPushData(push);
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  //cmd.setBinding(1, zbuffer);
  cmd.setBinding(2, sky.irradianceLut);
  cmd.setBinding(3, sky.viewCldLut, sky.sampler);
  //cmd.setBinding(4, shadowMap[1], Sampler::bilinear());
  cmd.setBinding(4, Resources::fallbackBlack(), Sampler::bilinear());
  cmd.setBinding(5, lightsTree.tree);
  cmd.setBinding(6, scene.rtScene.tlas);
  cmd.setBinding(7, Sampler::trillinear());
  cmd.setBinding(8, scene.rtScene.tex);
  cmd.setBinding(9, scene.rtScene.vbo);
  cmd.setBinding(10,scene.rtScene.ibo);
  cmd.setBinding(11,scene.rtScene.rtDesc);

  cmd.setPipeline(shaders.rtPathtrace);
  cmd.draw(nullptr, 0, 3);

  cmd.setFramebuffer({{sceneLinear, Tempest::Discard, Tempest::Preserve}});
  cmd.setDebugMarker("Blit");
  cmd.setBinding(0, pt.frame, Sampler::nearest());
  cmd.setPipeline(shaders.copy);
  cmd.draw(nullptr, 0, 3);

  prepareFog(cmd,wview);

  cmd.setFramebuffer({{sceneLinear, Tempest::Discard, Tempest::Preserve}}, {zbuffer, Tempest::Readonly});
  cmd.setDebugMarker("Sky");
  drawSky(cmd,wview);
  drawSunMoon(cmd,wview);

  cmd.setDebugMarker("Fog");
  drawFog(cmd, wview);
  }

void Renderer::drawRayQueryDbg(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const WorldView& wview) {
  if(wview.sceneGlobals().rtScene.tlas.isEmpty() || shadowMap[1].isEmpty())
    return;

  static bool enable = false;
  if(!enable)
    return;

  auto& scene = wview.sceneGlobals();
  cmd.setDebugMarker("RQ-dbg");
  cmd.setBinding(0, scene.uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, zbuffer);
  cmd.setBinding(2, sky.irradianceLut);
  cmd.setBinding(3, shadowMap[1], Sampler::bilinear());
  //
  cmd.setBinding(6, scene.rtScene.tlas);
  cmd.setBinding(7, Sampler::trillinear());
  cmd.setBinding(8, scene.rtScene.tex);
  cmd.setBinding(9, scene.rtScene.vbo);
  cmd.setBinding(10,scene.rtScene.ibo);
  cmd.setBinding(11,scene.rtScene.rtDesc);

  cmd.setFramebuffer({{sceneLinear, Tempest::Preserve, Tempest::Preserve}}, {zbuffer, Tempest::Readonly});
  cmd.setPipeline(shaders.rtDbg);
  cmd.draw(nullptr, 0, 3);
  }

void Renderer::drawSurfelsDbg(Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  if(settings.giMethod!=GiMethod::IrrC)
    return;

  static bool enable = false;
  if(!enable)
    return;

  cmd.setDebugMarker("GI-dbg");
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, surf.surfels);
  cmd.setBinding(2, gbufNormal,  Sampler::nearest());
  cmd.setBinding(3, sceneDepth,  Sampler::nearest());
  cmd.setPipeline(shaders.surfDbg);
  cmd.draw(nullptr, 0, 36, 0, surf.maxSurfels);
  }

void Renderer::drawProbesDbg(Encoder<CommandBuffer>& cmd, const WorldView& wview) {
  if(settings.giMethod!=GiMethod::Probes)
    return;

  static bool enable = false;
  if(!enable)
    return;

  cmd.setDebugMarker("GI-dbg");
  cmd.setBinding(0, wview.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, gi.probesLighting);
  cmd.setBinding(2, gi.probes);
  cmd.setBinding(3, gi.hashTable);
  cmd.setPipeline(shaders.probeDbg);
  cmd.draw(nullptr, 0, 36, 0, gi.maxProbes);
  }

void Renderer::drawProbesHitDbg(Encoder<CommandBuffer>& cmd) {
  if(settings.giMethod!=GiMethod::Probes)
    return;

  static bool enable = false;
  if(!enable)
    return;

  cmd.setDebugMarker("GI-dbg");
  cmd.setBinding(1, gi.probesLighting);
  cmd.setBinding(2, gi.probesGBuffDiff);
  cmd.setBinding(3, gi.probesGBuffRayT);
  cmd.setBinding(4, gi.probes);
  cmd.setPipeline(shaders.probeHitDbg);
  cmd.draw(nullptr, 0, 36, 0, gi.maxProbes*256);
  //cmd.draw(nullptr, 0, 36, 0, 1024);
  }

void Renderer::drawAmbient(Encoder<CommandBuffer>& cmd, const WorldView& view) {
  static bool enable = true;
  if(!enable)
    return;

  cmd.setDebugMarker("AmbientLight");
  cmd.setBinding(0, view.sceneGlobals().uboGlobal[SceneGlobals::V_Main]);
  cmd.setBinding(1, gbufDiffuse, Sampler::nearest());
  cmd.setBinding(2, gbufNormal,  Sampler::nearest());
  if(settings.giMethod==GiMethod::IrrC && settings.zCloudShadowScale) {
    cmd.setBinding(3, surf.irrImage, Sampler::nearest(ClampMode::ClampToEdge));
    cmd.setBinding(4, ssao.ssaoBlur, Sampler::nearest(ClampMode::ClampToEdge)); //TODO: remove once splatting is working
    cmd.setPipeline(shaders.ambientLightSurf);
    }
  else if(settings.giMethod==GiMethod::Ddgi && settings.zCloudShadowScale) {
    cmd.setBinding(3, ddgi.half,     Sampler::nearest(ClampMode::ClampToEdge));
    cmd.setBinding(4, ssao.ssaoBlur, Sampler::nearest(ClampMode::ClampToEdge));
    cmd.setBinding(5, zbuffer,       Sampler::nearest());
    cmd.setPipeline(shaders.ddgiAmbient);
    }
  else if(settings.giMethod==GiMethod::Probes && settings.zCloudShadowScale) {
    cmd.setBinding(3, ssao.ssaoBlur, Sampler::nearest());
    cmd.setBinding(4, zbuffer,       Sampler::nearest());
    cmd.setBinding(5, gi.hashTable);
    cmd.setBinding(6, gi.probes);
    cmd.setBinding(7, gi.probesLighting);
    cmd.setPipeline(shaders.probeAmbient);
    }
  else if(settings.zCloudShadowScale) {
    cmd.setBinding(3, sky.irradianceLut);
    cmd.setBinding(4, ssao.ssaoBlur, Sampler::nearest(ClampMode::ClampToEdge));
    cmd.setPipeline(shaders.ambientLightSsao);
    }
  else {
    cmd.setBinding(3, sky.irradianceLut);
    cmd.setPipeline(shaders.ambientLight);
    }
  cmd.draw(nullptr, 0, 3);
  }

Tempest::Attachment Renderer::screenshoot(uint8_t frameId, Tempest::Size size) {
  auto& device = Resources::device();
  device.waitIdle();

  uint32_t w    = uint32_t(size.w);
  uint32_t h    = uint32_t(size.h);
  auto     img  = device.attachment(Tempest::TextureFormat::RGBA8,w,h);

  auto world  = Gothic::inst().world();
  auto wview  = Gothic::inst().worldView();
  auto camera = Gothic::inst().camera();
  if(world == nullptr || wview == nullptr || camera == nullptr)
    return Attachment();

  CommandBuffer cmd;
  {
  auto enc = cmd.startEncoding(device);
  draw(img, enc, frameId, *wview, *camera, world->time(), world->tickCount());
  }

  auto sync = device.submit(cmd);
  sync.wait();
  return img;

  // debug
  auto d16     = device.attachment(TextureFormat::R16,    w, h);
  auto normals = device.attachment(TextureFormat::RGBA16, w, h);

  {
  auto enc = cmd.startEncoding(device);
  enc.setFramebuffer({{normals,Tempest::Discard,Tempest::Preserve}});
  enc.setBinding(0, gbufNormal, Sampler::nearest());
  enc.setPipeline(shaders.copy);
  enc.draw(nullptr, 0, 3);

  enc.setFramebuffer({{d16,Tempest::Discard,Tempest::Preserve}});
  enc.setBinding(0,zbuffer,Sampler::nearest());
  enc.setPipeline(shaders.copy);
  enc.draw(nullptr, 0, 3);
  }
  sync = device.submit(cmd);
  sync.wait();

  auto pm  = device.readPixels(textureCast<const Texture2d&>(normals));
  pm.save("gbufNormal.png");

  pm  = device.readPixels(textureCast<const Texture2d&>(d16));
  pm.save("zbuffer.hdr");

  return img;
  }

float Renderer::internalResolutionScale() const {
  return settings.renderScale;
  }

Size Renderer::internalResolution(Tempest::Size src) const {
  return Size(std::max(1,int(float(src.w)*settings.renderScale)),
              std::max(1,int(float(src.h)*settings.renderScale)));
  }


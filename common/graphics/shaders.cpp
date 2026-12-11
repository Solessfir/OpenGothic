#include "shaders.h"

#include <Tempest/Application>
#include <Tempest/Device>
#include <Tempest/Log>
#include <cassert>
#include <cstdlib>
#include <fstream>
#if defined(__ANDROID__)
#include <Tempest/AndroidApi>
#endif

#include "gothic.h"
#include "commandline.h"
#include "resources.h"

#include "shader.h"
#include "utils/string_frm.h"

using namespace Tempest;

static bool bindlessProbing = false;

#if defined(__ANDROID__)
// Adreno 740 and newer have not shown the compiler crashes of older Adreno yet. They try bindless until a run
// crashes: the state is "pending" from the first bindless material pipeline, where the old drivers crashed,
// until a world has rendered for a while. Finding it "pending" on the next start means that run died, and
// those devices use the slot shaders from then on.

static std::filesystem::path bindlessProbePath() {
  return AndroidApi::internalDataPath()/"bindless-probe.txt";
  }

static std::string bindlessProbeState() {
  std::ifstream in(bindlessProbePath());
  std::string state;
  in >> state;
  return state;
  }

static void setBindlessProbeState(const char* state) {
  std::ofstream(bindlessProbePath(), std::ios::trunc) << state;
  }

static bool probeBindless(std::string_view name) {
  const auto at = name.find("Adreno");
  if(at==std::string_view::npos)
    return false;
  const auto digits = name.find_first_of("0123456789", at);
  if(digits==std::string_view::npos || std::atoi(name.data()+digits)<740)
    return false;
  auto state = bindlessProbeState();
  // "-bl 1" tries again after a crash, for testing a driver update
  if(CommandLine::inst().hasBindlessArg() && CommandLine::inst().isBindless() && state!="ok")
    state.clear();
  if(state=="pending" || state=="crashed") {
    if(state=="pending")
      setBindlessProbeState("crashed");
    Log::i("Bindless material shaders crashed on an earlier start; using slot shaders for ",name);
    return false;
    }
  if(state!="ok") {
    setBindlessProbeState("");
    bindlessProbing = true;
    }
  Log::i("Trying bindless material shaders on ",name," (probe state: ",state.empty() ? "new" : state,")");
  return true;
  }
#endif

static void armBindlessProbe() {
#if defined(__ANDROID__)
  setBindlessProbeState("pending");
#endif
  }

static bool hasBindless() {
  const auto& p = Resources::device().properties();
  if(!CommandLine::inst().isBindless())
    return false;
  if(!p.descriptors.nonUniformIndexing || p.descriptors.maxTexture<65000 || p.descriptors.maxStorage<65000)
    return false;
#if defined(__ANDROID__)
  const std::string_view name = p.name;
  // Only Xclipse runs the bindless path reliably. Adreno drivers crash compiling the bindless depth pipelines
  // (610, 642L, 650, 725), Mali shows black blocks on foliage (G68) and runs out of memory (G720), and PowerVR
  // crashes updating the descriptor arrays on the first draw (BXM-8-256).
  if(name.find("Xclipse")==std::string_view::npos && !probeBindless(name)) {
    Log::i("Disabling bindless material shaders for ",name);
    return false;
    }
#endif
  return true;
  }

static bool hasTesselation() {
  const auto& p = Resources::device().properties();
#if defined(__ANDROID__)
  // PowerVR BXM-8-256 fails to build the tessellated water pipeline (VK_ERROR_UNKNOWN), and tessellating
  // the large water patches is too slow on Mali (G52): water draws untessellated
  const std::string_view name = p.name;
  if(name.find("PowerVR")!=std::string_view::npos || name.find("Mali")!=std::string_view::npos) {
    Log::i("Disabling tessellation for ",p.name);
    return false;
    }
#endif
  return p.tesselationShader;
  }

// Vulkan drivers compile a shader when its pipeline is created or first drawn.
// When a driver crashes there, the last of these lines in logcat names the shader.
static GothicShader shaderSource(std::string_view name) {
#if defined(__ANDROID__)
  Log::d("Loading shader ",name);
#endif
  return GothicShader::get(name);
  }

static ShadowMethod supportedShadowMethods() {
  ShadowMethod ret = ShadowMethod::ShadowMap;
  if(Shaders::isVsmSupported())
    ret = ret | ShadowMethod::VirtualShadowMap;
  if(Shaders::isRtsmSupported())
    ret = ret | ShadowMethod::SoftwareRayTracing;
  return ret;
  }

static ShadowMethod preferredShadowMethods() {
  auto& gpu = Resources::device().properties();

  ShadowMethod ret = ShadowMethod::ShadowMap;
  if(gpu.type == DeviceType::Discrete && gpu.meshlets.meshShader && gpu.raytracing.rayQuery)
    ret = ret | ShadowMethod::SoftwareRayTracing;
  return ret;
  }

Shaders* Shaders::instance = nullptr;

Shaders::Shaders() {
  instance = this;
#if !defined(__ANDROID__)
  // the material pipelines differ, so the menu choice applies after a restart
  const int32_t taa = CommandLine::inst().taa();
  motionVectors = taa>=0 ? taa>0 : Gothic::settingsGetI("ENGINE","antiAliasing")>=3;
#endif
  setupOptions();
  compileKeyShaders();
  deferredCompilation = std::async(std::launch::async, [this]() {
    Workers::setThreadName("Shader compilation");
    auto time = Application::tickCount();
    compileShaders();
    time = Application::tickCount() - time;
    if(time>1000)
      Log::i("Shader compilation took: ",time/1000," seconds");
    });
  }

Shaders::~Shaders() {
  deferredCompilation.wait();
#if defined(__ANDROID__)
  // leaving before the world confirmed bindless is not a crash
  if(bindlessProbing && !bindlessConfirmed && bindlessProbeState()=="pending")
    setBindlessProbeState("");
#endif
  instance = nullptr;
  }

void Shaders::waitCompiler() {
  deferredCompilation.wait();
  }

void Shaders::confirmBindless() {
  if(!opts.doBindless || bindlessConfirmed)
    return;
  bindlessConfirmed = true;
#if defined(__ANDROID__)
  if(bindlessProbing && bindlessProbeState()=="pending") {
    setBindlessProbeState("ok");
    Log::i("Bindless material shaders work on this device");
    }
#endif
  }

Shaders& Shaders::inst(bool waitCompiler) {
  if(waitCompiler)
    instance->waitCompiler();
  return *instance;
  }

const Shaders::Options& Shaders::options() {
  assert(instance!=nullptr);
  return instance->opts;
  }

void Shaders::setupOptions() {
  auto& gpu = Resources::device().properties();
  opts.doBindless       = hasBindless();
  opts.doRtScene        = gpu.raytracing.rayQuery && CommandLine::inst().isRayQuery();
  opts.doRayQuery       = opts.doRtScene && opts.doBindless;
  opts.doMeshShading    = gpu.meshlets.meshShader && CommandLine::inst().isMeshShading();
  opts.doTesselation    = hasTesselation();
  opts.doGi             = opts.doRayQuery ? CommandLine::inst().isRtGi() : GiMethod::None;

  opts.doSoftwareRT     = false;

  const auto available = supportedShadowMethods() & ~CommandLine::inst().isShadowsDisabled();
  const auto enabled   = CommandLine::inst().isShadowsEnabled() & available;
  const auto useShadow = bool(enabled) ? enabled : preferredShadowMethods() & available;

  if(bool(useShadow & ShadowMethod::SoftwareRayTracing))
    opts.doShadows = ShadowMethod::SoftwareRayTracing;
  else if(bool(useShadow & ShadowMethod::VirtualShadowMap))
    opts.doShadows = ShadowMethod::VirtualShadowMap;
  else
    opts.doShadows = ShadowMethod::ShadowMap;

  // Which render path this GPU takes, so a slow report can be compared with one from another GPU
  Log::i("Render path: bindless=",opts.doBindless," meshShader=",opts.doMeshShading," rayQuery=",opts.doRayQuery,
         " tesselation=",opts.doTesselation," shadows=",int(opts.doShadows)," gi=",int(opts.doGi));
  }

void Shaders::compileKeyShaders() {
  bink      = postEffect("bink");
  downscale = postEffect("downscale");
  // Menus on HDR displays need it before the rest of the shaders are compiled
  hdrOutput = postEffect("triangle_uv", "hdr_output", RenderState::ZTestMode::Always);
  }

void Shaders::compileShaders() noexcept {
  auto& device = Resources::device();

  copyBuf      = computeShader("copy.comp.sprv");
  copyBufRange = computeShader("copy_range.comp.sprv");
  copyImg      = computeShader("copy_img.comp.sprv");
  copy         = postEffect("copy");
  {
    RenderState state;
    state.setZTestMode(RenderState::ZTestMode::Always);
    state.setZWriteEnabled(true);
    auto vs = shaderSource("triangle.vert.sprv");
    auto fs = shaderSource("copy_depth.frag.sprv");
    copyDepth = device.pipeline(Triangles, state, device.shader(vs.data,vs.len), device.shader(fs.data,fs.len));
  }

  patch     = computeShader("patch.comp.sprv");

  stash     = postEffect("stash");

  clusterInit         = computeShader("cluster_init.comp.sprv");
  clusterPrefix       = computeShader("cluster_prefix.comp.sprv");
  expandIndices       = computeShader("expand_indices.comp.sprv");
  if(opts.doBindless)
    expandIndicesBindless = computeShader("expand_indices_bindless.comp.sprv");
  clusterPatch        = computeShader("cluster_patch.comp.sprv");
  visibilityPassSh    = computeShader("visibility_pass.comp.sprv");
  visibilityPassHiZ   = computeShader("visibility_pass_hiz.comp.sprv");
  visibilityPassHiZCr = computeShader("visibility_pass_hiz_cr.comp.sprv");

  ssao                = computeShader("ssao.comp.sprv");
  ssaoBlur            = computeShader("ssao_blur.comp.sprv");
  ssaoHalf            = computeShader("ssao_half.comp.sprv");
  ssaoUpsample        = computeShader("ssao_upsample.comp.sprv");

  directLight      = postEffect("direct_light",    RenderState::ZTestMode::NoEqual);
  directLightSh    = postEffect("direct_light_sh", RenderState::ZTestMode::NoEqual);
  if(opts.doRayQuery && device.properties().descriptors.nonUniformIndexing)
    directLightRq  = postEffect("direct_light_rq", RenderState::ZTestMode::NoEqual);
  if(opts.doRayQuery && device.properties().descriptors.nonUniformIndexing)
    directLightMaskRq = postEffect("direct_light_mask_rq", RenderState::ZTestMode::NoEqual);
  directLightMask  = postEffect("direct_light_mask", RenderState::ZTestMode::NoEqual);
  shadowMask       = computeShader("shadow_mask.comp.sprv");
  shadowPenumbra   = computeShader("shadow_penumbra.comp.sprv");
  shadowBlurH      = computeShader("shadow_blur_h.comp.sprv");
  shadowBlurV      = computeShader("shadow_blur_v.comp.sprv");
  if(opts.doRayQuery && device.properties().descriptors.nonUniformIndexing) {
    shadowMaskRt   = computeShader("shadow_mask_rt.comp.sprv");
    shadowBlurHRt  = computeShader("shadow_blur_h_rt.comp.sprv");
    shadowBlurVRt  = computeShader("shadow_blur_v_rt.comp.sprv");
    }

  ambientLight       = ambientLightShader("ambient_light");
  ambientLightSsao   = ambientLightShader("ambient_light_ssao");
  ambientLightSurf   = ambientLightShader("ambient_light_surf");
  drawDbgNumber      = postEffect("draw_dbg_number", RenderState::ZTestMode::Always);

  irradiance         = computeShader("irradiance.comp.sprv");
  cloudsLut          = computeShader("clouds_lut.comp.sprv");
  skyTransmittance   = postEffect("sky_transmittance");
  skyMultiScattering = postEffect("sky_multi_scattering");
  skyViewLut         = postEffect("sky_view_lut");
  skyViewCldLut      = postEffect("sky_view_clouds_lut");

  fogViewLut3d       = computeShader("fog_view_lut.comp.sprv");
  fogViewLutSep      = computeShader("fog_view_lut_sep.comp.sprv");

  skyExposure        = computeShader("sky_exposure.comp.sprv");
  skyHoleCheck       = computeShader("sky_hole_check.comp.sprv");
  sky                = postEffect("sky");
  skySep             = postEffect("sky_sep");
  fog                = fogShader ("fog");
  try {
    fogOcclusion     = computeShader("fog3d.comp.sprv");
    fog3dHQ          = fogShader ("fog3d_hq");
    }
  catch(const std::system_error& e) {
    // The Maleoon 935 driver fails to convert the volumetric fog shaders; the simpler fog is used instead
    Log::e("Volumetric fog is unavailable: ", e.what());
    fogOcclusion     = ComputePipeline();
    fog3dHQ          = RenderPipeline();
    }
  try {
    sunShaftsTrace   = computeShader("sun_shafts.comp.sprv");
    sunShafts        = fogShader ("sun_shafts");
    }
  catch(const std::system_error& e) {
    // PowerVR GM9446 fails to build this pipeline; sun rays are optional
    Log::e("Sun rays are unavailable: ", e.what());
    sunShaftsTrace   = ComputePipeline();
    sunShafts        = RenderPipeline();
    }

  {
    RenderState state;
    state.setCullFaceMode (RenderState::CullMode::Front);
    state.setBlendSource  (RenderState::BlendMode::One);
    state.setBlendDest    (RenderState::BlendMode::SrcAlpha);
    state.setZTestMode    (RenderState::ZTestMode::Always);
    state.setZWriteEnabled(false);

    auto sh      = shaderSource("triangle.vert.sprv");
    auto vsLight = device.shader(sh.data,sh.len);
    sh           = shaderSource("sky_pathtrace.frag.sprv");
    auto fsLight = device.shader(sh.data,sh.len);
    skyPathTrace = device.pipeline(Triangles, state, vsLight, fsLight);
  }

  underwaterT        = inWaterShader("underwater_t", false);
  underwaterS        = inWaterShader("underwater_s", true);
  underwaterDown     = postEffect("triangle_uv", "underwater_down",    RenderState::ZTestMode::Always);
  underwaterDistort  = postEffect("triangle_uv", "underwater_distort", RenderState::ZTestMode::Always);
  waterReflection    = reflectionShader("water_reflection.frag.sprv", opts.doMeshShading);
  waterReflectionSSR = reflectionShader("water_reflection_ssr.frag.sprv", opts.doMeshShading);
  if(opts.doRayQuery && device.properties().descriptors.nonUniformIndexing)
    waterReflectionRq = reflectionShader("water_reflection_rq.frag.sprv", opts.doMeshShading);

  {
  RenderState state;
  state.setCullFaceMode (RenderState::CullMode::Front);
  state.setBlendSource  (RenderState::BlendMode::One);
  state.setBlendDest    (RenderState::BlendMode::SrcAlpha);
  state.setZTestMode    (RenderState::ZTestMode::Equal);
  state.setZWriteEnabled(false);

  auto sh      = shaderSource("sun.vert.sprv");
  auto vsLight = device.shader(sh.data,sh.len);
  sh           = shaderSource("sun.frag.sprv");
  auto fsLight = device.shader(sh.data,sh.len);
  sun          = device.pipeline(Triangles, state, vsLight, fsLight);
  }

  {
  RenderState state;
  state.setCullFaceMode (RenderState::CullMode::Front);
  state.setBlendSource  (RenderState::BlendMode::One);
  state.setBlendDest    (RenderState::BlendMode::One);
  state.setZTestMode    (RenderState::ZTestMode::Less);

  state.setZWriteEnabled(false);

  auto sh      = shaderSource("light.vert.sprv");
  auto vsLight = device.shader(sh.data,sh.len);
  sh           = shaderSource("light.frag.sprv");
  auto fsLight = device.shader(sh.data,sh.len);
  lights       = device.pipeline(Triangles, state, vsLight, fsLight);
  if(opts.doRtScene) {
    if(opts.doRayQuery) {
      sh      = shaderSource("light_rq_at.frag.sprv");
      fsLight = device.shader(sh.data,sh.len);
      } else {
      sh      = shaderSource("light_rq.frag.sprv");
      fsLight = device.shader(sh.data,sh.len);
      }
    lightsRq = device.pipeline(Triangles, state, vsLight, fsLight);
    }
  if(Shaders::isVsmSupported()) {
    sh      = shaderSource("light_vsm.frag.sprv");
    fsLight = device.shader(sh.data,sh.len);
    lightsVsm = device.pipeline(Triangles, state, vsLight, fsLight);
    }
  }

  tonemapping        = postEffect("triangle_uv", "tonemapping",    RenderState::ZTestMode::Always);
  tonemappingUpscale = postEffect("triangle_uv", "tonemapping_up", RenderState::ZTestMode::Always);

  smaaEdges  [uint32_t(AaPreset::MEDIUM)] = postEffect("triangle_uv", "smaa_edges",          RenderState::ZTestMode::Always);
  smaaEdges  [uint32_t(AaPreset::ULTRA)]  = postEffect("triangle_uv", "smaa_edges_ultra",    RenderState::ZTestMode::Always);
  smaaWeights[uint32_t(AaPreset::MEDIUM)] = postEffect("triangle_uv", "smaa_weights",        RenderState::ZTestMode::Always);
  smaaWeights[uint32_t(AaPreset::ULTRA)]  = postEffect("triangle_uv", "smaa_weights_ultra",  RenderState::ZTestMode::Always);
  smaaBlend                               = postEffect("triangle_uv", "smaa_blend",          RenderState::ZTestMode::Always);
  taa                                     = computeShader("taa.comp.sprv");
  taaSharpen                              = computeShader("taa_sharpen.comp.sprv");
  if(motionVectors) {
    fsr2.motion     = computeShader("fsr2_motion.comp.sprv");
    fsr2.clear      = computeShader("fsr2_clear.comp.sprv");
    fsr2.clearU     = computeShader("fsr2_clear_u.comp.sprv");
    fsr2.luminance  = computeShader("fsr2_luminance.comp.sprv");
    fsr2.prevDepth  = computeShader("fsr2_prev_depth.comp.sprv");
    fsr2.depthClip  = computeShader("fsr2_depth_clip.comp.sprv");
    fsr2.lock       = computeShader("fsr2_lock.comp.sprv");
    fsr2.accumulate = computeShader("fsr2_accumulate.comp.sprv");
    fsr2.rcas       = computeShader("fsr2_rcas.comp.sprv");
    dlss.inputs     = computeShader("dlss_inputs.comp.sprv");
    dlss.sync       = computeShader("dlss_sync.comp.sprv");
    }

  hiZPot  = computeShader("hiz_pot.comp.sprv");
  hiZMip  = computeShader("hiz_mip.comp.sprv");

  if(opts.doRayQuery) {
    rtDbg       = postEffect("triangle_uv", "rt_dbg", RenderState::ZTestMode::NoEqual);
    }
  hashDbg = postEffect("triangle_uv", "hash_dbg");

  if(opts.doRayQuery) {
    RenderState state;
    state.setZTestMode    (RenderState::ZTestMode::Always);
    state.setZWriteEnabled(true);
    state.setBlendSource  (RenderState::BlendMode::SrcAlpha);
    state.setBlendDest    (RenderState::BlendMode::OneMinusSrcAlpha);

    auto sh = shaderSource(string_frm("triangle_uv",".vert.sprv"));
    auto vs = device.shader(sh.data,sh.len);

    sh      = shaderSource(string_frm("pathtrace",".frag.sprv"));
    auto fs = device.shader(sh.data,sh.len);
    rtPathtrace = device.pipeline(Triangles,state,vs,fs);
    }

  if(isGi1Supported()) {
    RenderState state;
    state.setCullFaceMode(RenderState::CullMode::NoCull);
    state.setZTestMode   (RenderState::ZTestMode::Less);

    auto sh = shaderSource("probe_dbg.vert.sprv");
    auto vs = device.shader(sh.data,sh.len);
    sh = shaderSource("probe_dbg.frag.sprv");
    auto fs = device.shader(sh.data,sh.len);
    probeDbg = device.pipeline(Triangles,state,vs,fs);

    sh = shaderSource("probe_hit_dbg.vert.sprv");
    vs = device.shader(sh.data,sh.len);
    sh = shaderSource("probe_hit_dbg.frag.sprv");
    fs = device.shader(sh.data,sh.len);
    probeHitDbg = device.pipeline(Triangles,state,vs,fs);

    probeInit      = computeShader("probe_init.comp.sprv");
    probeClear     = computeShader("probe_clear.comp.sprv");
    probeClearHash = computeShader("probe_clear_hash.comp.sprv");
    probeMakeHash  = computeShader("probe_make_hash.comp.sprv");
    probeVote      = computeShader("probe_vote.comp.sprv");
    probePrune     = computeShader("probe_prune.comp.sprv");
    probeAlocation = computeShader("probe_allocation.comp.sprv");
    probeTrace     = computeShader("probe_trace.comp.sprv");
    probeLighting  = computeShader("probe_lighting.comp.sprv");

    state.setBlendSource  (RenderState::BlendMode::One);
    state.setBlendDest    (RenderState::BlendMode::SrcAlpha);  // for debugging
    state.setZTestMode    (RenderState::ZTestMode::NoEqual);
    state.setZWriteEnabled(false);
    sh = shaderSource("probe_ambient.vert.sprv");
    vs = device.shader(sh.data,sh.len);
    sh = shaderSource("probe_ambient.frag.sprv");
    fs = device.shader(sh.data,sh.len);
    probeAmbient = device.pipeline(Triangles,state,vs,fs);

    ddgiTrace     = computeShader("ddgi_trace.comp.sprv");
    ddgiBlendIrr  = computeShader("ddgi_blend_irr.comp.sprv");
    ddgiBlendDist = computeShader("ddgi_blend_dist.comp.sprv");
    ddgiApply     = computeShader("ddgi_apply.comp.sprv");
    ddgiFog       = computeShader("ddgi_fog.comp.sprv");
    fog3dHQGi     = fogShader("fog3d_hq_gi");
    ddgiLights    = computeShader("ddgi_lights.comp.sprv");
    ddgiLightsClear = computeShader("ddgi_lights_clear.comp.sprv");
    ddgiSchedule  = computeShader("ddgi_schedule.comp.sprv");
    ddgiScheduleClear = computeShader("ddgi_schedule_clear.comp.sprv");
    ddgiAmbient   = ambientLightShader("ddgi_ambient");
    }

  if(isGi2Supported()) {
    RenderState state;
    state.setCullFaceMode(RenderState::CullMode::NoCull);
    state.setZTestMode   (RenderState::ZTestMode::Less);
    state.setZWriteEnabled(false);

    auto sh = shaderSource("surf_dbg.vert.sprv");
    auto vs = device.shader(sh.data,sh.len);
    sh = shaderSource("surf_dbg.frag.sprv");
    auto fs = device.shader(sh.data,sh.len);
    surfDbg = device.pipeline(Triangles,state,vs,fs);

    surfBinPass  = computeShader("surf_bin_pass.comp.sprv");
    surfBinClear = computeShader("surf_bin_clear.comp.sprv");
    surfBinAlloc = computeShader("surf_bin_alloc.comp.sprv");
    surfBinSort  = computeShader("surf_bin_sort.comp.sprv");

    surfUpdate   = computeShader("surf_update.comp.sprv");
    surfCulling  = computeShader("surf_culling.comp.sprv");
    surfDecimate = computeShader("surf_decimate.comp.sprv");
    surfCompact  = computeShader("surf_compact.comp.sprv");

    surfAlloc    = computeShader("surf_alloc.comp.sprv");
    surfApply    = computeShader("surf_apply.comp.sprv");
    surfFList    = computeShader("surf_freelist.comp.sprv");

    surfPathtrace = computeShader("surf_pathtrace.comp.sprv");
    surfRaycast   = computeShader("surf_raycast.comp.sprv");
    surLighting   = computeShader("surf_lighting.comp.sprv");
    }

  if(Shaders::isLightsTreeSupported()) {
    lightsMorton   = computeShader("lights_morton.comp.sprv");
    lightsTopology = computeShader("lights_topology.comp.sprv");
    lightsTree     = computeShader("lights_tree.comp.sprv");
    lightsBvh      = computeShader("lights_bvh.comp.sprv");

    lightsTreeDbg    = postEffect("triangle_uv", "lightstree_dbg");
    }

  if(Shaders::isVsmSupported()) {
    fogEpipolarOcclusion = computeShader("fog_epipolar_occlusion.comp.sprv");
    fogEpipolarVsm       = computeShader("fog_epipolar_vsm.comp.sprv");
    }

  if(Shaders::isVsmSupported()) {
    vsmVisibilityPass  = computeShader("vsm_visibility_pass.comp.sprv");
    vsmClear           = computeShader("vsm_clear.comp.sprv");
    vsmClearOmni       = computeShader("vsm_clear_omni.comp.sprv");
    vsmCullLights      = computeShader("vsm_cull_lights.comp.sprv");
    vsmMarkPages       = computeShader("vsm_mark_pages.comp.sprv");
    vsmMarkOmniPages   = computeShader("vsm_mark_omni_pages.comp.sprv");
    vsmPostprocessOmni = computeShader("vsm_postprocess_omni.comp.sprv");
    vsmTrimPages       = computeShader("vsm_trim_pages.comp.sprv");
    vsmClumpPages      = computeShader("vsm_clump_pages.comp.sprv");
    vsmListPages       = computeShader("vsm_list_pages.comp.sprv");
    vsmSortPages       = computeShader("vsm_sort_pages.comp.sprv");
    vsmAllocPages      = computeShader("vsm_alloc_pages.comp.sprv");
    vsmAlloc2Pages     = computeShader("vsm_alloc_pages2.comp.sprv");
    vsmMergePages      = computeShader("vsm_merge_pages.comp.sprv");
    vsmPackDraw0       = computeShader("vsm_pack_draws0.comp.sprv");
    vsmPackDraw1       = computeShader("vsm_pack_draws1.comp.sprv");
    vsmFogPages        = computeShader("vsm_fog_mark_pages.comp.sprv");
    vsmFogShadow       = computeShader("vsm_fog_shadow.comp.sprv");
    vsmFogTrace        = computeShader("vsm_fog_trace.comp.sprv");
    vsmFog             = fogShader("fog_epipolar");

    vsmDirectLight     = postEffect("direct_light_vsm", RenderState::ZTestMode::NoEqual);
    vsmDbg             = postEffect("vsm_dbg", RenderState::ZTestMode::Always);
    vsmRendering       = computeShader("vsm_rendering.comp.sprv");
    }

  if(Shaders::isRtsmSupported()) {
    rtsmDirectLight = postEffect("rtsm_direct_light", RenderState::ZTestMode::NoEqual);

    rtsmClear       = computeShader("rtsm_clear.comp.sprv");
    rtsmPages       = computeShader("rtsm_mark_pages.comp.sprv");
    // rtsmFogPages = computeShader("rtsm_mark_fog_pages.comp.sprv");
    rtsmHiZ         = computeShader("rtsm_hiz_pages.comp.sprv");

    rtsmCulling     = computeShader("rtsm_culling.comp.sprv");
    rtsmPosition    = computeShader("rtsm_position.comp.sprv");
    rtsmMeshletCull = computeShader("rtsm_meshlet_cull.comp.sprv");
    rtsmPrimCull    = computeShader("rtsm_primitive_cull.comp.sprv");
    rtsmRaster      = computeShader("rtsm_raster.comp.sprv");

    rtsmClearOmni    = computeShader("rtsm_omni_clear.comp.sprv");
    rtsmCullLights   = computeShader("rtsm_cull_lights.comp.sprv");
    rtsmCompactLights = computeShader("rtsm_compact_lights.comp.sprv");
    rtsmLightsOmni   = computeShader("rtsm_omni_lights.comp.sprv");
    rtsmBboxesOmni   = computeShader("rtsm_omni_bboxes.comp.sprv");
    rtsmCullingOmni  = computeShader("rtsm_omni_culling.comp.sprv");
    rtsmPositionOmni = computeShader("rtsm_omni_position.comp.sprv");

    rtsmMeshletOmni  = computeShader("rtsm_omni_meshlet.comp.sprv");
    rtsmBackfaceOmni = computeShader("rtsm_omni_backface.comp.sprv");
    rtsmCompactOmni  = computeShader("rtsm_omni_compact.comp.sprv");
    rtsmTaskOmni     = computeShader("rtsm_omni_task.comp.sprv");
    rtsmPrimOmni     = computeShader("rtsm_omni_primitive.comp.sprv");
    rtsmRasterOmni   = computeShader("rtsm_omni_raster.comp.sprv");

    // rtsmRendering = computeShader("rtsm_rendering.comp.sprv");
    rtsmRenderingOmni= computeShader("rtsm_omni_rendering.comp.sprv");
    rtsmDbg          = postEffect("rtsm_dbg", RenderState::ZTestMode::Always);
    }

  swRaytracing    = computeShader("sw_raytracing.comp.sprv");
  swRaytracing8   = computeShader("sw_raytracing8.comp.sprv");
  swRaytracing64  = computeShader("sw_raytracing64.comp.sprv");

  if(options().swRenderingPreset>0) {
    switch(options().swRenderingPreset) {
      case 1:
        swRendering = computeShader("sw_rendering_imm.comp.sprv");
        break;
      case 2:
        swRendering = computeShader("sw_rendering_tbr.comp.sprv");
        break;
      case 3:
        swRendering = computeShader("sw_light.comp.sprv");
        break;
      }
    swRenderingDbg = postEffect("vbuffer_blit", RenderState::ZTestMode::Always);
    }

  {
    RenderState state;
    state.setCullFaceMode(RenderState::CullMode::Front);
    state.setZTestMode   (RenderState::ZTestMode::LEqual);

    auto sh = shaderSource("item.vert.sprv");
    auto vs = device.shader(sh.data,sh.len);
    sh = shaderSource("item.frag.sprv");
    auto fs = device.shader(sh.data,sh.len);
    inventory = device.pipeline(Triangles,state,vs,fs);

    sh = GothicShader::get("item_skinned.vert.sprv");
    vs = device.shader(sh.data,sh.len);
    inventorySkinned = device.pipeline(Triangles,state,vs,fs);
  }
  }

bool Shaders::isVsmSupported() {
  auto& gpu = Resources::device().properties();
  if(gpu.compute.maxInvocations>=1024 && gpu.render.maxClipCullDistances>=4 &&
     gpu.render.maxViewportSize.w>=8192 && gpu.render.maxViewportSize.h>=8192) {
    return true;
    }
  return false;
  }

bool Shaders::isRtsmSupported() {
  if(!Shaders::options().doBindless) {
    return false;
    }
  auto& gpu = Resources::device().properties();
  if(!gpu.hasStorageFormat(TextureFormat::RG32U) || !gpu.hasStorageFormat(TextureFormat::R11G11B10UF))
    return false;
  if(gpu.compute.maxInvocations<512 || gpu.compute.maxSharedMemory<32*1024 || !gpu.descriptors.nonUniformIndexing) {
    return false;
    }
  return true;
  }

bool Shaders::isLightsTreeSupported() {
  auto& gpu = Resources::device().properties();
  if(gpu.compute.maxInvocations<512 || gpu.compute.maxSharedMemory<16*1024)
    return false;
  return true;
  }

bool Shaders::isGi1Supported() {
#if defined(__ANDROID__)
  // GI has no menu option on Android; building its pipelines crashes the Xclipse 940 shader compiler on older drivers
  return false;
#endif
  auto& gpu = Resources::device().properties();
  if(!gpu.raytracing.rayQuery)
    return false;
  if(!gpu.hasStorageFormat(R11G11B10UF) || !gpu.hasStorageFormat(R16))
    return false;
  if(gpu.tex2d.maxSize<4096 || gpu.compute.maxInvocations<256 || !gpu.descriptors.nonUniformIndexing)
    return false;
  return true;
  }

bool Shaders::isGi2Supported() {
#if defined(__ANDROID__)
  // GI has no menu option on Android
  return false;
#endif
  auto& gpu = Resources::device().properties();
  if(!gpu.raytracing.rayQuery)
    return false; //TODO: splatting
  if(gpu.compute.maxInvocations<256 || !gpu.descriptors.nonUniformIndexing)
    return false;
  if(!gpu.hasStorageFormat(RGBA16F))
    return false;
  return true;
  }

const RenderPipeline* Shaders::materialPipeline(const Material& mat, DrawCommands::Type t, PipelineType pt, bool bl) const {
  if(bl && bindlessProbing)
    std::call_once(bindlessArmed, armBindlessProbe);
  if(t==DrawCommands::Static) {
    // same shader
    t = DrawCommands::Movable;
    }

  if(pt!=PipelineType::T_Main && !mat.isSolid()) {
    return nullptr;
    }
  if(pt!=PipelineType::T_Main && mat.alpha==Material::Water) {
    return nullptr;
    }

  const auto alpha   = (mat.isGhost ? Material::Ghost : mat.alpha);
  const bool trivial = (!mat.hasUvAnimation() && alpha==Material::Solid && t==DrawCommands::Landscape);

  for(auto& i:materials) {
    if(i.alpha==alpha && i.type==t && i.pipelineType==pt && i.bindless==bl && i.trivial==trivial)
      return &i.pipeline;
    }

  RenderState state;
  state.setCullFaceMode(RenderState::CullMode::Front);
  state.setZTestMode   (RenderState::ZTestMode::LEqual);
  //state.setZTestMode   (RenderState::ZTestMode::Less);

  if(pt==PipelineType::T_Shadow || pt==PipelineType::T_Vsm) {
    state.setZTestMode(RenderState::ZTestMode::Greater); //FIXME
    }
  if(pt==PipelineType::T_Vsm) {
    // state.setZTestMode(RenderState::ZTestMode::Always); //FIXME
    state.setZTestMode(RenderState::ZTestMode::Greater); //FIXME
    }

  switch(alpha) {
    case Material::Solid:
    case Material::AlphaTest:
    case Material::Water:
    case Material::Ghost:
      break;
    case Material::Transparent:
      state.setBlendSource  (RenderState::BlendMode::SrcAlpha); // premultiply in shader
      state.setBlendDest    (RenderState::BlendMode::OneMinusSrcAlpha);
      state.setZWriteEnabled(false);
      break;
    case Material::AdditiveLight:
      state.setBlendSource  (RenderState::BlendMode::SrcAlpha);
      state.setBlendDest    (RenderState::BlendMode::One);
      state.setZWriteEnabled(false);
      break;
    case Material::Multiply:
    case Material::Multiply2:
      state.setBlendSource  (RenderState::BlendMode::DstColor);
      state.setBlendDest    (RenderState::BlendMode::SrcColor);
      state.setZWriteEnabled(false);
      break;
    }

  static bool overdrawDbg = false;
  if(overdrawDbg &&
      (alpha==Material::Solid || alpha==Material::AlphaTest) && t!=DrawCommands::Landscape && pt!=T_Shadow) {
    state.setBlendSource(RenderState::BlendMode::One);
    state.setBlendDest  (RenderState::BlendMode::One);
    state.setZWriteEnabled(false);
    state.setZTestMode(RenderState::ZTestMode::Always);
    }

  const char* vsTok = "";
  const char* fsTok = "";

  switch(t) {
    case DrawCommands::Landscape:
      vsTok = "lnd";
      fsTok = "lnd";
      break;
    case DrawCommands::Static:
    case DrawCommands::Movable:
      vsTok = "obj";
      fsTok = "obj";
      break;
    case DrawCommands::Animated:
      vsTok = "ani";
      fsTok = "obj";
      break;
    case DrawCommands::Pfx:
      vsTok = "pfx";
      fsTok = "pfx";
      break;
    case DrawCommands::Morph:
      vsTok = "mph";
      fsTok = "obj";
      break;
    }

  const char* typeVsM = nullptr;
  const char* typeVsD = nullptr;
  const char* typeVsV = nullptr;
  const char* typeFsM = nullptr;
  const char* typeFsD = nullptr;
  const char* typeFsV = nullptr;

  switch(alpha) {
    case Material::Solid:
      typeVsM = "";
      typeFsM = "_g";
      typeVsD = "_d";
      typeFsD = "_d";
      typeVsV = "_v";
      typeFsV = "_v";
      if(trivial)
        typeFsM = "_g_s";
      break;
    case Material::AlphaTest:
      typeVsM = "";
      typeFsM = "_g_at";
      typeVsD = "_d_at";
      typeFsD = "_d_at";
      typeVsV = "_v_at";
      typeFsV = "_v_at";
      break;
    case Material::Transparent:
      typeVsM = "_f";
      typeFsM = "_f";
      break;
    case Material::Multiply:
    case Material::Multiply2:
      typeVsM = "";
      typeFsM = "_e";
      break;
    case Material::AdditiveLight:
      typeVsM = "";
      typeFsM = "_e";
      break;
    case Material::Water:
      typeVsM = "_f";
      typeFsM = "_w";
      break;
    case Material::Ghost:
      typeVsM = "";
      typeFsM = "_x";
      break;
    }

  // the gbuffer also gets motion vectors: objects need their previous transform, the rest only the camera's
  if(motionVectors && (alpha==Material::Solid || alpha==Material::AlphaTest)) {
    if(t!=DrawCommands::Landscape && t!=DrawCommands::Pfx)
      typeVsM = "_mv";
    typeFsM = trivial ? "_g_s_mv" : (alpha==Material::AlphaTest ? "_g_at_mv" : "_g_mv");
    }

  const char* typeVs = "";
  const char* typeFs = "";
  switch(pt) {
    case T_Shadow:
    case T_Depth:
      typeVs = typeVsD;
      typeFs = typeFsD;
      break;
    case T_Vsm:
      typeVs = typeVsV;
      typeFs = typeFsV;
      break;
    case T_Main:
      typeVs = typeVsM;
      typeFs = typeFsM;
      break;
    }

  if(typeVs==nullptr || typeFs==nullptr)
    return nullptr;

  materials.emplace_front();
  auto& b = materials.front();
  b.alpha        = alpha;
  b.type         = t;
  b.pipelineType = pt;
  b.bindless     = bl;
  b.trivial      = trivial;

  auto& device = Resources::device();
  static const bool needsFlatVaryings = []() {
#if defined(__ANDROID__)
    const std::string_view name = Resources::device().properties().name;
    // Adreno shader compilers crash on struct varyings (seen on Adreno 610 and 640)
    const bool enabled = name.find("Adreno")!=std::string_view::npos;
    if(enabled)
      Log::i("Using flattened material varyings for ",name);
    return enabled;
#else
    return false;
#endif
    }();
  const bool flatVaryings = needsFlatVaryings && !bl;
  const char* shaderSuffix = flatVaryings ? "_flat_slot" : (bl ? "_bindless" : "_slot");
  const char* pfxSuffix = flatVaryings ? "_flat" : "";

  if(mat.isTesselated() && opts.doTesselation && t==DrawCommands::Landscape && !flatVaryings) {
    auto shVs = shaderSource(string_frm("main_", vsTok, typeVs, shaderSuffix, ".vert.sprv"));
    auto shTc = shaderSource(string_frm("main_", vsTok, typeVs, shaderSuffix, ".tesc.sprv"));
    auto shTe = shaderSource(string_frm("main_", vsTok, typeVs, shaderSuffix, ".tese.sprv"));
    auto shFs = shaderSource(string_frm("main_", fsTok, typeFs, shaderSuffix, ".frag.sprv"));

    auto vs = device.shader(shVs.data,shVs.len);
    auto tc = device.shader(shTc.data,shTc.len);
    auto te = device.shader(shTe.data,shTe.len);
    auto fs = device.shader(shFs.data,shFs.len);
    b.pipeline = device.pipeline(Triangles, state, vs, tc, te, fs);
    }
  else if(options().doMeshShading && t!=DrawCommands::Pfx && !flatVaryings) {
    auto shMs = shaderSource(string_frm("main_", vsTok, typeVs, shaderSuffix, ".mesh.sprv"));
    auto shFs = shaderSource(string_frm("main_", fsTok, typeFs, shaderSuffix, ".frag.sprv"));

    auto ms = device.shader(shMs.data,shMs.len);
    auto fs = device.shader(shFs.data,shFs.len);
    b.pipeline = device.pipeline(state, Shader(), ms, fs);
    }
  else if(t!=DrawCommands::Pfx) {
    auto shVs = shaderSource(string_frm("main_", vsTok, typeVs, shaderSuffix, ".vert.sprv"));
    auto shFs = shaderSource(string_frm("main_", fsTok, typeFs, shaderSuffix, ".frag.sprv"));

    auto vs = device.shader(shVs.data,shVs.len);
    auto fs = device.shader(shFs.data,shFs.len);
    b.pipeline = device.pipeline(Triangles, state, vs, fs);
    }
  else {
    auto shVs = shaderSource(string_frm("main_", vsTok, typeVs, pfxSuffix, ".vert.sprv"));
    auto shFs = shaderSource(string_frm("main_", fsTok, typeFs, pfxSuffix, ".frag.sprv"));

    auto vs = device.shader(shVs.data,shVs.len);
    auto fs = device.shader(shFs.data,shFs.len);
    b.pipeline = device.pipeline(Triangles, state, vs, fs);
    }

  return &b.pipeline;
  }

RenderPipeline Shaders::postEffect(std::string_view name) {
  return postEffect("triangle",name);
  }

RenderPipeline Shaders::postEffect(std::string_view name, Tempest::RenderState::ZTestMode ztest) {
  return postEffect("triangle",name,ztest);
  }

RenderPipeline Shaders::postEffect(std::string_view vsName, std::string_view fsName, Tempest::RenderState::ZTestMode ztest) {
  auto& device = Resources::device();

  RenderState stateFsq;
  stateFsq.setZTestMode    (ztest);
  stateFsq.setZWriteEnabled(false);

  auto sh = shaderSource(string_frm(vsName,".vert.sprv"));
  auto vs = device.shader(sh.data,sh.len);

  sh      = shaderSource(string_frm(fsName,".frag.sprv"));
  auto fs = device.shader(sh.data,sh.len);
  return device.pipeline(Triangles,stateFsq,vs,fs);
  }

ComputePipeline Shaders::computeShader(std::string_view name) {
  auto& device = Resources::device();
  auto  sh     = shaderSource(name);
  return device.pipeline(device.shader(sh.data,sh.len));
  }

RenderPipeline Shaders::fogShader(std::string_view name) {
  auto& device = Resources::device();
  const bool fogDbg = false;

  RenderState state;
  state.setZWriteEnabled(false);
  state.setBlendSource  (RenderState::BlendMode::One);
  if(!fogDbg) {
    state.setBlendDest(RenderState::BlendMode::OneMinusSrcAlpha);
    }

  auto sh = shaderSource("triangle.vert.sprv");
  auto vs = device.shader(sh.data,sh.len);

  sh      = shaderSource(string_frm(name,".frag.sprv"));
  auto fs = device.shader(sh.data,sh.len);
  return device.pipeline(Triangles,state,vs,fs);
  }

RenderPipeline Shaders::inWaterShader(std::string_view name, bool isScattering) {
  auto& device = Resources::device();

  RenderState state;
  state.setZWriteEnabled(false);

  if(isScattering) {
    state.setBlendSource(RenderState::BlendMode::One);
    state.setBlendDest  (RenderState::BlendMode::One);
    } else {
    state.setBlendSource(RenderState::BlendMode::Zero);
    state.setBlendDest  (RenderState::BlendMode::SrcColor);
    }

  auto sh = shaderSource("triangle.vert.sprv");
  auto vs = device.shader(sh.data,sh.len);

  sh      = shaderSource(string_frm(name,".frag.sprv"));
  auto fs = device.shader(sh.data,sh.len);
  return device.pipeline(Triangles,state,vs,fs);
  }

RenderPipeline Shaders::reflectionShader(std::string_view name, bool hasMeshlets) {
  auto& device = Resources::device();

  RenderState state;
  state.setZTestMode    (RenderState::ZTestMode::LEqual);
  state.setZWriteEnabled(false);
  state.setBlendSource  (RenderState::BlendMode::One);
  state.setBlendDest    (RenderState::BlendMode::One);

  auto sh = shaderSource("triangle.vert.sprv");
  auto vs = device.shader(sh.data,sh.len);
  sh      = shaderSource(name);
  auto fs = device.shader(sh.data,sh.len);

  if(hasMeshlets) {
    sh = shaderSource("water_reflection.mesh.sprv");
    vs = device.shader(sh.data,sh.len);
    }

  return device.pipeline(Triangles, state, vs, fs);
  }

RenderPipeline Shaders::ambientLightShader(std::string_view name) {
  auto& device = Resources::device();

  RenderState state;
  state.setBlendSource  (RenderState::BlendMode::One);
  state.setBlendDest    (RenderState::BlendMode::SrcAlpha); // debug
  state.setZTestMode    (RenderState::ZTestMode::NoEqual);
  state.setZWriteEnabled(false);

  auto sh = shaderSource("triangle.vert.sprv");
  auto vs = device.shader(sh.data,sh.len);
  sh      = shaderSource(string_frm(name,".frag.sprv"));
  auto fs = device.shader(sh.data,sh.len);

  return device.pipeline(Triangles, state, vs, fs);
  }

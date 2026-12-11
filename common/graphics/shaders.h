#pragma once

#include <Tempest/RenderPipeline>
#include <Tempest/Shader>
#include <Tempest/Device>
#include <future>
#include <mutex>
#include <list>

#include "graphics/drawcommands.h"
#include "game/constants.h"
#include "material.h"

class Shaders {
  public:
    Shaders();
    ~Shaders();

    void waitCompiler();
    // A world rendered for a while with the bindless shaders, so they are kept on future starts
    void confirmBindless();

    enum PipelineType: uint8_t {
      T_Depth,
      T_Shadow,
      T_Vsm,
      T_Main,
      };

    struct Options {
      bool         doBindless        = false;
      bool         doRtScene         = false;
      bool         doRayQuery        = false;
      bool         doMeshShading     = false;
      bool         doTesselation     = false;
      ShadowMethod doShadows         = ShadowMethod::ShadowMap;
      GiMethod     doGi              = GiMethod::None;

      bool         doSoftwareRT      = false;
      uint32_t     swRenderingPreset = 0;
      };

    static Shaders& inst(bool waitCompiler = true);
    static const Options& options();

    static bool isVsmSupported();
    static bool isRtsmSupported();
    static bool isLightsTreeSupported();
    static bool isGi1Supported();
    static bool isGi2Supported();

    Tempest::RenderPipeline  lights, lightsRq, lightsVsm;
    Tempest::RenderPipeline  directLight,  directLightSh, directLightRq;
    Tempest::RenderPipeline  directLightMask, directLightMaskRq;
    Tempest::ComputePipeline shadowMask, shadowPenumbra, shadowBlurH, shadowBlurV;
    Tempest::ComputePipeline shadowMaskRt, shadowBlurHRt, shadowBlurVRt;
    Tempest::RenderPipeline  ambientLight, ambientLightSsao, ambientLightSurf;
    Tempest::RenderPipeline  drawDbgNumber;

    Tempest::ComputePipeline copyBuf, copyBufRange;
    Tempest::ComputePipeline copyImg;
    Tempest::ComputePipeline patch;
    Tempest::RenderPipeline  copy, copyDepth, downscale;
    Tempest::RenderPipeline  stash;
    Tempest::RenderPipeline  bink;

    Tempest::ComputePipeline ssao, ssaoBlur, ssaoHalf, ssaoUpsample;

    Tempest::ComputePipeline irradiance;

    // Scalable and Production Ready Sky and Atmosphere
    Tempest::RenderPipeline  skyTransmittance, skyMultiScattering;
    Tempest::RenderPipeline  skyViewLut, skyViewCldLut, sky, skySep;
    Tempest::RenderPipeline  fog;
    Tempest::RenderPipeline  fog3dHQ, sunShafts;
    Tempest::ComputePipeline sunShaftsTrace;
    Tempest::RenderPipeline  sun;
    Tempest::ComputePipeline cloudsLut, fogOcclusion;
    Tempest::ComputePipeline fogViewLut3d, fogViewLutSep;
    Tempest::ComputePipeline skyExposure;
    Tempest::ComputePipeline skyHoleCheck;

    Tempest::RenderPipeline  skyPathTrace;

    Tempest::RenderPipeline  underwaterT, underwaterS;
    Tempest::RenderPipeline  underwaterDown, underwaterDistort;
    Tempest::RenderPipeline  waterReflectionRq;
    Tempest::RenderPipeline  waterReflection, waterReflectionSSR;

    Tempest::RenderPipeline  tonemapping, tonemappingUpscale;
    Tempest::RenderPipeline  hdrOutput;

    // AA
    Tempest::RenderPipeline  smaaEdges[uint32_t(AaPreset::PRESETS_COUNT)];
    Tempest::RenderPipeline  smaaWeights[uint32_t(AaPreset::PRESETS_COUNT)];
    Tempest::RenderPipeline  smaaBlend;
    Tempest::ComputePipeline taa, taaSharpen;
    struct {
      Tempest::ComputePipeline motion, clear, clearU, luminance, prevDepth, depthClip, lock, accumulate, rcas;
      } fsr2;
    struct {
      Tempest::ComputePipeline inputs, sync;
      } dlss;

    // HiZ
    Tempest::ComputePipeline hiZPot, hiZMip;

    // Cluster
    Tempest::ComputePipeline clusterInit, clusterPrefix, clusterPatch;
    Tempest::ComputePipeline expandIndices, expandIndicesBindless;
    Tempest::ComputePipeline visibilityPassSh, visibilityPassHiZ, visibilityPassHiZCr;

    // RT/RQ
    Tempest::RenderPipeline  rtDbg;
    Tempest::RenderPipeline  rtPathtrace;
    Tempest::RenderPipeline  hashDbg;

    // GI
    Tempest::RenderPipeline  probeDbg, probeHitDbg;
    Tempest::ComputePipeline probeInit, probeClear, probeClearHash, probeMakeHash;
    Tempest::ComputePipeline probeVote, probePrune, probeAlocation;
    Tempest::ComputePipeline probeTrace, probeLighting;
    Tempest::ComputePipeline ddgiTrace, ddgiBlendIrr, ddgiBlendDist, ddgiApply, ddgiFog, ddgiLights, ddgiLightsClear, ddgiSchedule, ddgiScheduleClear;
    Tempest::RenderPipeline  ddgiAmbient, fog3dHQGi;
    Tempest::RenderPipeline  probeAmbient;

    // GI-Surf
    Tempest::RenderPipeline  surfDbg;
    Tempest::ComputePipeline surfBinClear, surfBinPass, surfBinAlloc, surfBinSort;

    Tempest::ComputePipeline surfAlloc, surfApply, surfFList;
    Tempest::ComputePipeline surfUpdate, surfCulling, surfDecimate, surfCompact;

    Tempest::ComputePipeline surfPathtrace, surfRaycast, surLighting;

    // Lights tree
    Tempest::ComputePipeline lightsMorton, lightsTopology, lightsTree, lightsBvh;
    Tempest::RenderPipeline  lightsTreeDbg;

    // Epipolar
    Tempest::ComputePipeline fogEpipolarVsm;
    Tempest::ComputePipeline fogEpipolarOcclusion;

    // Virtual shadow
    Tempest::ComputePipeline vsmVisibilityPass;
    Tempest::ComputePipeline vsmClear, vsmClearOmni, vsmCullLights, vsmMarkPages, vsmMarkOmniPages, vsmPostprocessOmni;
    Tempest::ComputePipeline vsmTrimPages, vsmSortPages, vsmListPages, vsmClumpPages, vsmAllocPages, vsmAlloc2Pages, vsmMergePages;
    Tempest::ComputePipeline vsmPackDraw0, vsmPackDraw1;
    Tempest::ComputePipeline vsmFogPages, vsmFogShadow, vsmFogTrace;
    Tempest::RenderPipeline  vsmFog;
    Tempest::RenderPipeline  vsmDirectLight;
    Tempest::RenderPipeline  vsmDbg;

    Tempest::ComputePipeline vsmRendering;

    // RTSM (Experimental)
    Tempest::RenderPipeline  rtsmDirectLight;

    Tempest::ComputePipeline rtsmClear, rtsmPages, rtsmFogPages, rtsmHiZ;
    Tempest::ComputePipeline rtsmCulling, rtsmPosition;
    Tempest::ComputePipeline rtsmMeshletCull, rtsmPrimCull;
    Tempest::ComputePipeline rtsmRaster;

    Tempest::ComputePipeline rtsmClearOmni;
    Tempest::ComputePipeline rtsmCullLights, rtsmCompactLights, rtsmCullingOmni;
    Tempest::ComputePipeline rtsmPositionOmni;
    Tempest::ComputePipeline rtsmMeshletOmni, rtsmBackfaceOmni;
    Tempest::ComputePipeline rtsmLightsOmni, rtsmBboxesOmni, rtsmCompactOmni, rtsmTaskOmni;
    Tempest::ComputePipeline rtsmPrimOmni, rtsmRasterOmni;

    Tempest::ComputePipeline rtsmRendering, rtsmRenderingOmni; //reference
    Tempest::RenderPipeline  rtsmDbg;

    Tempest::ComputePipeline swRaytracing, swRaytracing64;
    Tempest::ComputePipeline swRaytracing8;

    // Software rendering
    Tempest::ComputePipeline swRendering;
    Tempest::RenderPipeline  swRenderingDbg;

    // Inventory
    Tempest::RenderPipeline  inventory;
    Tempest::RenderPipeline  inventorySkinned;

    const Tempest::RenderPipeline* materialPipeline(const Material& desc, DrawCommands::Type t, PipelineType pt, bool bindless) const;

    // gbuffer pipelines write a third target with motion vectors, decided once at startup
    bool                     motionVectors = false;

  private:
    struct Entry {
      Tempest::RenderPipeline pipeline;
      Material::AlphaFunc     alpha        = Material::Solid;
      DrawCommands::Type      type         = DrawCommands::Static;
      PipelineType            pipelineType = PipelineType::T_Main;
      bool                    bindless     = false;
      bool                    trivial      = false;
      };

    void                     setupOptions();
    void                     compileKeyShaders();
    void                     compileShaders() noexcept;

    Tempest::RenderPipeline  postEffect(std::string_view name);
    Tempest::RenderPipeline  postEffect(std::string_view name, Tempest::RenderState::ZTestMode ztest);
    Tempest::RenderPipeline  postEffect(std::string_view vs, std::string_view fs, Tempest::RenderState::ZTestMode ztest = Tempest::RenderState::ZTestMode::LEqual);
    Tempest::ComputePipeline computeShader(std::string_view name);
    Tempest::RenderPipeline  fogShader (std::string_view name);
    Tempest::RenderPipeline  inWaterShader   (std::string_view name, bool isScattering);
    Tempest::RenderPipeline  reflectionShader(std::string_view name, bool hasMeshlets);
    Tempest::RenderPipeline  ambientLightShader(std::string_view name);

    Options         opts;
    static Shaders* instance;
    bool            bindlessConfirmed = false;
    mutable std::once_flag bindlessArmed;

    std::future<void>        deferredCompilation;
    mutable std::list<Entry> materials;
  };

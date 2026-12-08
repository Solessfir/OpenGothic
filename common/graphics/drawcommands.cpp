#include "drawcommands.h"

#include <Tempest/Log>

#include "graphics/mesh/submesh/animmesh.h"
#include "graphics/mesh/submesh/staticmesh.h"
#include "graphics/mesh/submesh/packedmesh.h"
#include "graphics/visualobjects.h"
#include "shaders.h"

#include "gothic.h"
#include "resources.h"

using namespace Tempest;

static void usesSsbo(StorageBuffer& b, const size_t desiredSz) {
  if(b.byteSize()<desiredSz || b.byteSize()>=2*desiredSz) {
    Resources::recycle(std::move(b));
    b = Resources::device().ssbo(Tempest::Uninitialized, desiredSz);
    }
  }

bool DrawCommands::DrawCmd::isForwardShading() const {
  return Material::isForwardShading(alpha);
  }

bool DrawCommands::DrawCmd::isShadowmapRequired() const {
  return Material::isShadowmapRequired(alpha);
  }

bool DrawCommands::DrawCmd::isSceneInfoRequired() const {
  return Material::isSceneInfoRequired(alpha);
  }

bool DrawCommands::DrawCmd::isTextureInShadowPass() const {
  return Material::isTextureInShadowPass(alpha);
  }

bool DrawCommands::DrawCmd::isBindless() const {
  return bucketId==uint32_t(-1);
  }

bool DrawCommands::DrawCmd::isMeshShader() const {
  if(!Shaders::options().doMeshShading)
    return false;
  if(Material::isTesselated(alpha) && type==DrawCommands::Landscape && Shaders::options().doTesselation)
    return false;
  return true;
  }

bool DrawCommands::DrawCmd::isIndexedMeshlet() const {
  return !isMeshShader() && isBindless();
  }


DrawCommands::DrawCommands(VisualObjects& owner, DrawBuckets& buckets, DrawClusters& clusters, const SceneGlobals& scene)
    : owner(owner), buckets(buckets), clusters(clusters), scene(scene), vsmSupported(Shaders::isVsmSupported()) {
  for(uint8_t v=0; v<SceneGlobals::V_Count; ++v) {
    views[v].viewport = SceneGlobals::VisCamera(v);
    }

  if(vsmSupported) {
    Tempest::DispatchIndirectCommand cmd = {2000,1,1};
    vsmIndirectCmd = Resources::device().ssbo(&cmd, sizeof(cmd));
    }
  // vsmSwrImage = Resources::device().image2d(TextureFormat::R16,  4096, 4096);
  // vsmSwrImage = Resources::device().image2d(TextureFormat::R32U, 4096, 4096);
  }

DrawCommands::~DrawCommands() {
  }

bool DrawCommands::isViewEnabled(SceneGlobals::VisCamera viewport) const {
  if(viewport==SceneGlobals::V_Vsm && !(vsmSupported && scene.vsmEnabled))
    return false;
  if(viewport==SceneGlobals::V_Shadow0 && scene.shadowMap[0]->size()==Size(1,1))
    return false;
  if(viewport==SceneGlobals::V_Shadow1 && scene.shadowMap[1]->size()==Size(1,1))
    return false;
  return true;
  }

void DrawCommands::setBindings(Tempest::Encoder<CommandBuffer>& cmd, const DrawCmd& cx, SceneGlobals::VisCamera v) {
  static const DrawBuckets::Bucket nullBk;

  const auto  bId = cx.bucketId;
  const auto& bx  = cx.isBindless() ? nullBk : buckets.buckets()[bId];

  cmd.setBinding(L_Scene,    scene.uboGlobal[v]);
  cmd.setBinding(L_Payload,  views[v].visClusters);
  cmd.setBinding(L_Instance, owner.instanceSsbo());
  cmd.setBinding(L_Bucket,   buckets.ssbo());
  if(v==SceneGlobals::V_Main)
    cmd.setBinding(L_InstPrev, owner.instanceSsboPrev());

  const bool bindIbo = !cx.isIndexedMeshlet() || v==SceneGlobals::V_Vsm;
  if(cx.isBindless()) {
    if(cx.type==Landscape) {
      if(bindIbo)
        cmd.setBinding(L_Ibo, buckets.landscapeIbo());
      cmd.setBinding(L_Vbo, buckets.landscapeVbo());
      }
    else if(cx.type==Static || cx.type==Movable) {
      if(bindIbo)
        cmd.setBinding(L_Ibo, buckets.megaStaticIbo());
      cmd.setBinding(L_Vbo, buckets.megaStaticVbo());
      }
    else if(cx.type==Animated) {
      if(bindIbo)
        cmd.setBinding(L_Ibo, buckets.megaAnimIbo());
      cmd.setBinding(L_Vbo, buckets.megaAnimVbo());
      }
    else {
      if(bindIbo)
        cmd.setBinding(L_Ibo, buckets.ibo());
      cmd.setBinding(L_Vbo, buckets.vbo());
      }
    }
  else if(bx.staticMesh!=nullptr) {
    if(bindIbo)
      cmd.setBinding(L_Ibo, bx.staticMesh->ibo8);
    cmd.setBinding(L_Vbo, bx.staticMesh->vbo);
    }
  else {
    if(bindIbo)
      cmd.setBinding(L_Ibo, bx.animMesh->ibo8);
    cmd.setBinding(L_Vbo, bx.animMesh->vbo);
    }

  if(v==SceneGlobals::V_Main || cx.isTextureInShadowPass()) {
    if(cx.isBindless()) {
      cmd.setBinding(L_Diffuse, buckets.textures());
      }
    else if(bx.mat.hasFrameAnimation()) {
      uint64_t timeShift = 0;
      auto     frame     = size_t((timeShift+scene.tickCount)/bx.mat.texAniFPSInv);
      auto*    t         = bx.mat.frames[frame%bx.mat.frames.size()];
      cmd.setBinding(L_Diffuse, *t);
      }
    else {
      cmd.setBinding(L_Diffuse, *bx.mat.tex);
      }
    auto smp = SceneGlobals::isShadowView(v) ? Sampler::trillinear() : Sampler::anisotrophy();
    cmd.setBinding(L_Sampler, smp);
    }

  if(v==SceneGlobals::V_Main && cx.isShadowmapRequired()) {
    cmd.setBinding(L_Shadow0, *scene.shadowMap[0], Resources::shadowSampler());
    cmd.setBinding(L_Shadow1, *scene.shadowMap[1], Resources::shadowSampler());
    }

  if(cx.type==Morph && cx.isBindless()) {
    cmd.setBinding(L_MorphId,  buckets.morphId());
    cmd.setBinding(L_Morph,    buckets.morph());
    }
  else if(cx.type==Morph && bx.staticMesh!=nullptr) {
    cmd.setBinding(L_MorphId,  *bx.staticMesh->morph.index);
    cmd.setBinding(L_Morph,    *bx.staticMesh->morph.samples);
    }

  if(v==SceneGlobals::V_Main && cx.isSceneInfoRequired()) {
    cmd.setBinding(L_SceneClr, *scene.sceneColor, Sampler::bilinear(ClampMode::MirroredRepeat));
    cmd.setBinding(L_GDepth,   *scene.sceneDepth, Sampler::nearest (ClampMode::MirroredRepeat));
    cmd.setBinding(L_SkyIrr,   *scene.skyIrradiance, Sampler::nearest(ClampMode::ClampToEdge));
    }

  if(v==SceneGlobals::V_Vsm) {
    cmd.setBinding(L_CmdOffsets, views[v].indirectCmd);
    cmd.setBinding(L_VsmPages,   *scene.vsmPageList);
    cmd.setBinding(L_Lights,     *scene.lights);
    }
  }

uint16_t DrawCommands::commandId(const Material& m, Type type, uint32_t bucketId) {
  const bool bindlessSys = Shaders::options().doBindless;
  const bool bindless    = bindlessSys && !m.hasFrameAnimation();

  auto pMain    = Shaders::inst().materialPipeline(m, type, Shaders::T_Main,   bindless);
  auto pShadow  = Shaders::inst().materialPipeline(m, type, Shaders::T_Shadow, bindless);
  auto pVsm     = Shaders::inst().materialPipeline(m, type, Shaders::T_Vsm,    bindless);
  auto pHiZ     = Shaders::inst().materialPipeline(m, type, Shaders::T_Depth,  bindless);
  if(pMain==nullptr && pShadow==nullptr && pHiZ==nullptr)
    return uint16_t(-1);

  for(size_t i=0; i<cmd.size(); ++i) {
    if(cmd[i].pMain!=pMain || cmd[i].pShadow!=pShadow || cmd[i].pHiZ!=pHiZ)
      continue;
    if(!bindless && cmd[i].bucketId!=bucketId)
      continue;
    return uint16_t(i);
    }

  auto ret = uint16_t(cmd.size());

  DrawCmd cx;
  cx.pMain       = pMain;
  cx.pShadow     = pShadow;
  cx.pVsm        = pVsm;
  cx.pHiZ        = pHiZ;
  cx.bucketId    = bindless ? 0xFFFFFFFF : bucketId;
  cx.type        = type;
  cx.alpha       = m.alpha;
  cmd.push_back(std::move(cx));
  cmdDurtyBit = true;
  return ret;
  }

void DrawCommands::addClusters(uint16_t cmdId, uint32_t meshletCount) {
  cmdDurtyBit = true;
  cmd[cmdId].maxPayload += meshletCount;
  }

void DrawCommands::commit(Encoder<CommandBuffer>& enc) {
  bool cmdChg = false;
  for(auto& v:views) {
    if(isViewEnabled(v.viewport)) {
      cmdChg |= (v.indirectCmd.byteSize() != sizeof(IndirectCmd)*cmd.size());
      if(v.viewport!=SceneGlobals::V_Vsm)
        cmdChg |= (v.indexedCmd.byteSize() != sizeof(IndexedIndirectCmd)*cmd.size());
      } else {
      Resources::recycle(std::move(v.indirectCmd));
      Resources::recycle(std::move(v.indexedCmd));
      Resources::recycle(std::move(v.visClusters));
      Resources::recycle(std::move(v.vsmClusters));
      }
    }

  if(!cmdDurtyBit && !cmdChg)
    return;
  cmdDurtyBit = false;

  ord.resize(cmd.size());
  for(size_t i=0; i<cmd.size(); ++i)
    ord[i] = &cmd[i];
  std::sort(ord.begin(), ord.end(), [](const DrawCmd* l, const DrawCmd* r){
    return l->alpha < r->alpha;
    });

  size_t totalPayload = 0;
  bool   layChg       = false;
  for(auto& i:cmd) {
    layChg |= (i.firstPayload != uint32_t(totalPayload));
    i.firstPayload = uint32_t(totalPayload);
    totalPayload  += i.maxPayload;
    }

  totalPayload = (totalPayload + 0xFF) & ~size_t(0xFF);
  this->maxPayload = totalPayload;

  if(!cmdChg && !layChg) {
    return;
    }

  std::vector<IndirectCmd> cx(cmd.size());
  for(size_t i=0; i<cmd.size(); ++i) {
    const bool indirectDispatch = cmd[i].isMeshShader() || cmd[i].isIndexedMeshlet();

    cx[i].vertexCount   = PackedMesh::MaxInd;
    cx[i].writeOffset   = cmd[i].firstPayload;
    cx[i].firstVertex   = indirectDispatch ? 1 : 0;
    cx[i].firstInstance = indirectDispatch ? 1 : 0;
    cx[i].filterBits    = (1u << cmd[i].type) | (1u << (8u + uint32_t(cmd[i].alpha))) |
                          (cmd[i].isIndexedMeshlet() ? 0x10000u : 0u);
    }

  auto& device = Resources::device();
  for(auto& v:views) {
    if(!isViewEnabled(v.viewport))
      continue;
    if(v.viewport==SceneGlobals::V_Vsm) {
      for(size_t i=0; i<cmd.size(); ++i) {
        const bool mesh = cmd[i].isMeshShader();
        cx[i].firstVertex   = mesh ? 1 : 0;
        cx[i].firstInstance = mesh ? 1 : 0;
        }
      }
    if(v.indirectCmd.byteSize() != sizeof(IndirectCmd)*cmd.size()) {
      Resources::recycle(std::move(v.indirectCmd));
      v.indirectCmd = device.ssbo(cx.data(), sizeof(IndirectCmd)*cx.size());
      }
    else if(layChg) {
      auto staging = device.ssbo(BufferHeap::Upload, cx.data(), sizeof(IndirectCmd)*cx.size());

      enc.setBinding(0, v.indirectCmd);
      enc.setBinding(1, staging);
      enc.setPipeline(Shaders::inst().copyBuf);
      enc.dispatchThreads(staging.byteSize()/sizeof(uint32_t));

      Resources::recycle(std::move(staging));
      }
    if(v.viewport==SceneGlobals::V_Vsm) {
      for(size_t i=0; i<cmd.size(); ++i) {
        const bool indirectDispatch = cmd[i].isMeshShader() || cmd[i].isIndexedMeshlet();
        cx[i].firstVertex   = indirectDispatch ? 1 : 0;
        cx[i].firstInstance = indirectDispatch ? 1 : 0;
        }
      }
    else if(v.indexedCmd.byteSize() != sizeof(IndexedIndirectCmd)*cmd.size()) {
      Resources::recycle(std::move(v.indexedCmd));
      v.indexedCmd = device.ssbo(Tempest::Uninitialized, sizeof(IndexedIndirectCmd)*cmd.size());
      }
    }
  }

void DrawCommands::visibilityPass(Encoder<CommandBuffer>& cmd, int pass) {
  static bool freeze = false;
  if(freeze)
    return;

  cmd.setFramebuffer({});
  if(pass==0) {
    for(auto& v:views) {
      if(this->cmd.empty())
        continue;
      if(!isViewEnabled(v.viewport))
        continue;
      const uint32_t isMeshShader = (Shaders::options().doMeshShading ? 1 : 0);
      cmd.setBinding(T_Indirect, v.indirectCmd);
      cmd.setPushData(&isMeshShader, sizeof(isMeshShader));
      cmd.setPipeline(Shaders::inst().clusterInit);
      cmd.dispatchThreads(this->cmd.size());
      }
    }

  for(uint8_t v=0; v<SceneGlobals::V_Count; ++v) {
    const auto viewport = SceneGlobals::VisCamera(v);
    if(viewport==SceneGlobals::V_HiZ && pass!=0)
      continue;
    if(viewport!=SceneGlobals::V_HiZ && pass==0)
      continue;
    if(viewport==SceneGlobals::V_Vsm)
      continue;
    if(!isViewEnabled(viewport))
      continue;

    auto& view = views[viewport];

    const size_t visClustersSz = maxPayload*sizeof(uint32_t)*4;
    usesSsbo(view.visClusters, visClustersSz);

    struct Push {
      uint32_t firstMeshlet;
      uint32_t meshletCount;
      float    znear;
      float    minRadius;
      float    lod1Threshold;
      float    lod2Threshold;
      } push = {};
    push.firstMeshlet = 0;
    push.meshletCount = uint32_t(clusters.size());
    push.znear        = scene.znear;
    if(viewport==SceneGlobals::V_Shadow1) {
      // Small objects are geometry-heavy in the far cascade and barely visible there.
      // The setting counts texels of the former far cascade, 2.5 cm each; the default skips radii below 80 cm.
      // Slot-mode Adreno draws depth-only geometry much slower than Xclipse (and bindless mega-buffer Adreno),
      // so without bindless it skips larger props (up to 2.4 m) in the far cascade.
      static const bool  adrenoSlot = !Shaders::options().doBindless &&
                                      std::string_view(Resources::device().properties().name).find("Adreno")!=std::string_view::npos;
      static const float autoTexels = adrenoSlot ? 96.f : 32.f;
      const float texels = Gothic::settingsGetF("ENGINE","shadowFarMinTexels");
      push.minRadius = (texels<0 ? autoTexels : texels)*2.5f;
      }
    if(viewport==SceneGlobals::V_Main) {
      // In the main view the same field is a size on screen, in pixels of the render resolution
      push.minRadius = Gothic::settingsGetF("ENGINE","minScreenPixels");
      }

    const float lodScale = std::max(0.f, Gothic::settingsGetF("ENGINE","meshLod"));
    if(lodScale>0.f) {
      if(viewport==SceneGlobals::V_Main || viewport==SceneGlobals::V_HiZ) {
        push.lod1Threshold = 0.12f * lodScale;
        push.lod2Threshold = 0.045f * lodScale;
        }
      else if(viewport==SceneGlobals::V_Shadow0) {
        push.lod1Threshold = 0.25f * lodScale;
        push.lod2Threshold = 0.08f * lodScale;
        }
      else if(viewport==SceneGlobals::V_Shadow1) {
        // Keep the cached far shadow cascade camera-independent
        push.lod1Threshold = 1e9f;
        push.lod2Threshold = 1e9f;
        }
      }

    auto* pso = &Shaders::inst().visibilityPassSh;
    if(viewport==SceneGlobals::V_Main)
      pso = &Shaders::inst().visibilityPassHiZ;
    else if(viewport==SceneGlobals::V_HiZ)
      pso = &Shaders::inst().visibilityPassHiZCr;

    cmd.setBinding(T_Scene,    scene.uboGlobal[viewport]);
    cmd.setBinding(T_Payload,  view.visClusters);
    cmd.setBinding(T_Instance, owner.instanceSsbo());
    cmd.setBinding(T_Bucket,   buckets.ssbo());
    cmd.setBinding(T_Indirect, view.indirectCmd);
    cmd.setBinding(T_Clusters, clusters.ssbo());
    cmd.setBinding(T_HiZ,      *scene.hiZ);
    cmd.setPushData(push);
    cmd.setPipeline(*pso);
    cmd.dispatchThreads(push.meshletCount);
    }

  if(pass==0) {
    prepareIndexed(cmd, SceneGlobals::V_HiZ, (1u<<Material::Solid) | (1u<<Material::AlphaTest), StaticTypes);
    }
  else {
    prepareIndexed(cmd, SceneGlobals::V_Main, 0xFFFFu, AllTypes);
    }
  }

void DrawCommands::prepareShadow(Tempest::Encoder<Tempest::CommandBuffer>& cmd, int layer, uint8_t types) {
  const auto viewId = SceneGlobals::VisCamera(SceneGlobals::V_Shadow0 + layer);
  prepareIndexed(cmd, viewId, (1u<<Material::Solid) | (1u<<Material::AlphaTest), types);
  }

void DrawCommands::prepareIndexed(Tempest::Encoder<Tempest::CommandBuffer>& cmd, SceneGlobals::VisCamera viewId,
                                  uint32_t alphaMask, uint8_t types) {
  if(this->cmd.empty() || !isViewEnabled(viewId) || viewId==SceneGlobals::V_Vsm)
    return;

  bool anyIndexed = false;
  for(const auto& cx : this->cmd) {
    if(cx.maxPayload==0 || !cx.isIndexedMeshlet())
      continue;
    if((types & (1u<<cx.type))==0 || (alphaMask & (1u<<cx.alpha))==0)
      continue;
    anyIndexed = true;
    break;
    }
  if(!anyIndexed)
    return;

  auto& view   = views[viewId];
  auto& visIdx = (viewId==SceneGlobals::V_Main) ? visIndicesMain : visIndicesAux;
  const size_t maxIndices = std::min<size_t>(std::max<size_t>(maxPayload, 1) * PackedMesh::MaxInd, 4u * 1024u * 1024u);
  usesSsbo(visIdx, maxIndices * sizeof(uint32_t));

  cmd.setFramebuffer({});
  {
    struct PrefixPush {
      uint32_t cmdCount;
      uint32_t maxIndices;
      uint32_t typeMask;
      uint32_t alphaMask;
      } ppush = { uint32_t(this->cmd.size()), uint32_t(maxIndices), types, alphaMask };
    cmd.setBinding(0, view.indirectCmd);
    cmd.setBinding(1, view.indexedCmd);
    cmd.setPushData(ppush);
    cmd.setPipeline(Shaders::inst().clusterPrefix);
    cmd.dispatch(1);
  }

  for(size_t id=0; id<this->cmd.size(); ++id) {
    const auto& cx = this->cmd[id];
    if(cx.maxPayload==0 || !cx.isIndexedMeshlet())
      continue;
    if((types & (1u<<cx.type))==0 || (alphaMask & (1u<<cx.alpha))==0)
      continue;
    if(viewId==SceneGlobals::V_HiZ && cx.pHiZ==nullptr)
      continue;
    if((viewId==SceneGlobals::V_Shadow0 || viewId==SceneGlobals::V_Shadow1) && cx.pShadow==nullptr)
      continue;
    if(viewId==SceneGlobals::V_Main && cx.pMain==nullptr)
      continue;

    const bool bindlessMorph = (cx.type==Morph);
    const bool useBase       = (cx.type==Static || cx.type==Movable || cx.type==Animated);

    cmd.setBinding(0, view.visClusters);
    cmd.setBinding(1, buckets.ssbo());
    if(cx.type==Landscape)
      cmd.setBinding(2, buckets.landscapeIbo());
    else if(cx.type==Static || cx.type==Movable)
      cmd.setBinding(2, buckets.megaStaticIbo());
    else if(cx.type==Animated)
      cmd.setBinding(2, buckets.megaAnimIbo());
    else
      cmd.setBinding(2, buckets.ibo());
    cmd.setBinding(3, visIdx);
    cmd.setBinding(4, view.indexedCmd);

    struct ExpandPush {
      uint32_t firstMeshlet;
      uint32_t commandId;
      uint32_t useMeshletBase;
      } epush = { cx.firstPayload, uint32_t(id), useBase ? 1u : 0u };
    cmd.setPushData(epush);
    cmd.setPipeline(bindlessMorph ? Shaders::inst().expandIndicesBindless : Shaders::inst().expandIndices);
    cmd.dispatchIndirect(view.indirectCmd, sizeof(IndirectCmd)*id + sizeof(uint32_t));
    }
  }

void DrawCommands::visibilityVsm(Encoder<CommandBuffer>& cmd) {
  auto& shaders = Shaders::inst();

  auto& view = views[SceneGlobals::V_Vsm];
  const size_t vsmMax = 1024*1024*4*4; // arbitrary: ~1k clusters per page
  const size_t visClustersSz = vsmMax*sizeof(uint32_t)*4;

  usesSsbo(view.vsmClusters, visClustersSz);
  usesSsbo(view.visClusters, visClustersSz);

  struct Push { uint32_t meshletCount; } push = {};
  push.meshletCount = uint32_t(clusters.size());

  cmd.setBinding(T_Scene,    scene.uboGlobal[SceneGlobals::V_Vsm]);
  cmd.setBinding(T_Payload,  view.vsmClusters); //unsorted clusters
  cmd.setBinding(T_Instance, owner.instanceSsbo());
  cmd.setBinding(T_Bucket,   buckets.ssbo());
  cmd.setBinding(T_Indirect, view.indirectCmd);
  cmd.setBinding(T_Clusters, clusters.ssbo());
  cmd.setBinding(T_Lights,   *scene.lights);
  cmd.setBinding(T_HiZ,      *scene.vsmPageHiZ);
  cmd.setBinding(T_VsmPages, *scene.vsmPageList);
  cmd.setBinding(9,          scene.vsmDbg);
  cmd.setPushData(&push, sizeof(push));
  cmd.setPipeline(shaders.vsmVisibilityPass);
  cmd.dispatchThreads(push.meshletCount, size_t(scene.vsmPageTbl->d() + 1));

  cmd.setBinding(1, view.vsmClusters);
  cmd.setBinding(2, view.visClusters);
  cmd.setBinding(3, view.indirectCmd);
  cmd.setBinding(4, *scene.vsmPageList);
  cmd.setBinding(5, vsmIndirectCmd);
  cmd.setPipeline(shaders.vsmPackDraw0);
  cmd.dispatch(1);

  cmd.setBinding(1, view.vsmClusters);
  cmd.setBinding(2, view.visClusters);
  cmd.setBinding(3, view.indirectCmd);
  cmd.setBinding(4, *scene.vsmPageList);
  cmd.setPipeline(shaders.vsmPackDraw1);
  cmd.dispatch(8096); // TODO: indirect
  // cmd.dispatchIndirect(vsmIndirectCmd, 0);
  }

void DrawCommands::drawVsm(Tempest::Encoder<Tempest::CommandBuffer>& cmd) {
  // return;
  struct Push { uint32_t commandId; } push = {};

  auto  viewId = SceneGlobals::V_Vsm;
  auto& view   = views[viewId];

  for(size_t i=0; i<ord.size(); ++i) {
    auto& cx = *ord[i];
    if(cx.alpha!=Material::Solid && cx.alpha!=Material::AlphaTest)
      continue;
    if(cx.pVsm==nullptr)
      continue;

    auto id  = size_t(std::distance(this->cmd.data(), &cx));
    push.commandId = uint32_t(id);

    // cmd.setUniforms(*cx.pVsm, desc[viewId], &push, sizeof(push));
    setBindings(cmd, cx, viewId);
    cmd.setPushData(push);
    cmd.setPipeline(*cx.pVsm);
    if(cx.isMeshShader())
      cmd.dispatchMeshIndirect(view.indirectCmd, sizeof(IndirectCmd)*id + sizeof(uint32_t)); else
      cmd.drawIndirect(view.indirectCmd, sizeof(IndirectCmd)*id);
    }

  if(false) {
    struct Push { uint32_t meshletCount; } push = {};
    push.meshletCount = uint32_t(clusters.size());

    cmd.setFramebuffer({});
    cmd.setBinding(0, *scene.vsmPageData);
    cmd.setBinding(1, scene.uboGlobal[SceneGlobals::V_Vsm]);
    cmd.setBinding(2, *scene.vsmPageList);
    cmd.setBinding(3, clusters.ssbo());
    cmd.setBinding(4, owner.instanceSsbo());
    cmd.setBinding(5, buckets.ibo());
    cmd.setBinding(6, buckets.vbo());
    cmd.setBinding(7, buckets.textures());
    cmd.setBinding(8, Sampler::bilinear());
    cmd.setPushData(&push, sizeof(push));
    cmd.setPipeline(Shaders::inst().vsmRendering);
    // const auto sz = Shaders::inst().vsmRendering.workGroupSize();
    cmd.dispatch(1024u);
    }
  }

void DrawCommands::drawHiZ(Tempest::Encoder<Tempest::CommandBuffer>& cmd) {
  // return;
  struct Push { uint32_t firstMeshlet; uint32_t meshletCount; } push = {};

  auto  viewId = SceneGlobals::V_HiZ;
  auto& view   = views[viewId];

  for(size_t i=0; i<ord.size(); ++i) {
    auto& cx = *ord[i];
    if(cx.alpha!=Material::Solid && cx.alpha!=Material::AlphaTest)
      continue;
    if(cx.type!=Landscape && cx.type!=Static)
      continue;
    if(cx.pHiZ==nullptr)
      continue;

    auto id  = size_t(std::distance(this->cmd.data(), &cx));
    push.firstMeshlet = cx.firstPayload;
    push.meshletCount = cx.maxPayload;

    setBindings(cmd, cx, viewId);
    cmd.setPushData(push);
    cmd.setPipeline(*cx.pHiZ);
    if(cx.isMeshShader())
      cmd.dispatchMeshIndirect(view.indirectCmd, sizeof(IndirectCmd)*id + sizeof(uint32_t));
    else if(cx.isIndexedMeshlet())
      cmd.drawIndexedIndirect(visIndicesAux, view.indexedCmd, sizeof(IndexedIndirectCmd)*id);
    else
      cmd.drawIndirect(view.indirectCmd, sizeof(IndirectCmd)*id);
    }
  }

void DrawCommands::drawCommon(Tempest::Encoder<Tempest::CommandBuffer>& cmd, SceneGlobals::VisCamera viewId, Material::AlphaFunc func,
                              uint8_t types) {
  struct Push { uint32_t firstMeshlet; uint32_t meshletCount; } push = {};

  auto b = std::lower_bound(ord.begin(), ord.end(), func, [](const DrawCmd* l, Material::AlphaFunc f){
    return l->alpha < f;
    });
  auto e = std::upper_bound(ord.begin(), ord.end(), func, [](Material::AlphaFunc f, const DrawCmd* r){
    return f < r->alpha;
    });

  auto& view = views[viewId];
  for(auto i=b; i!=e; ++i) {
    auto& cx = **i;
    if(cx.alpha!=func)
      continue;

    if(cx.maxPayload==0 || (types & (1u<<cx.type))==0)
      continue;

    const RenderPipeline* pso = nullptr;
    switch(viewId) {
      case SceneGlobals::V_Shadow0:
      case SceneGlobals::V_Shadow1:
      case SceneGlobals::V_Vsm:
        pso = cx.pShadow;
        break;
      case SceneGlobals::V_Main:
        pso = cx.pMain;
        break;
      case SceneGlobals::V_HiZ:
      case SceneGlobals::V_Count:
        break;
      }
    if(pso==nullptr)
      continue;

    auto id  = size_t(std::distance(this->cmd.data(), &cx));
    push.firstMeshlet = cx.firstPayload;
    push.meshletCount = cx.maxPayload;

    setBindings(cmd, cx, viewId);
    cmd.setPushData(push);
    cmd.setPipeline(*pso);
    if(cx.isMeshShader())
      cmd.dispatchMeshIndirect(view.indirectCmd, sizeof(IndirectCmd)*id + sizeof(uint32_t));
    else if(cx.isIndexedMeshlet())
      cmd.drawIndexedIndirect(viewId==SceneGlobals::V_Main ? visIndicesMain : visIndicesAux,
                              view.indexedCmd, sizeof(IndexedIndirectCmd)*id);
    else
      cmd.drawIndirect(view.indirectCmd, sizeof(IndirectCmd)*id);
    }
  }

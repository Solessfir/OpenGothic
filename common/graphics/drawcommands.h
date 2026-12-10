#pragma once

#include <Tempest/RenderPipeline>
#include <Tempest/StorageBuffer>
#include <vector>

#include "sceneglobals.h"

class VisualObjects;
class DrawBuckets;
class DrawClusters;

class DrawCommands {
  public:
    enum Type : uint8_t {
      Landscape,
      Static,
      Movable,
      Animated,
      Pfx,
      Morph,
      };

    struct DrawCmd {
      const Tempest::RenderPipeline* pMain        = nullptr;
      const Tempest::RenderPipeline* pShadow      = nullptr;
      const Tempest::RenderPipeline* pVsm         = nullptr;
      const Tempest::RenderPipeline* pHiZ         = nullptr;
      Type                           type         = Type::Landscape;

      Material::AlphaFunc            alpha        = Material::Solid;
      uint32_t                       firstPayload = 0;
      uint32_t                       maxPayload   = 0;

      // bindfull only
      uint32_t                       bucketId     = 0;

      bool                           isForwardShading() const;
      bool                           isShadowmapRequired() const;
      bool                           isSceneInfoRequired() const;
      bool                           isTextureInShadowPass() const;
      bool                           isBindless() const;
      bool                           isMeshShader() const;
      bool                           isIndexedMeshlet() const;
      };

    DrawCommands(VisualObjects& owner, DrawBuckets& buckets, DrawClusters& clusters, const SceneGlobals& scene);
    ~DrawCommands();

    const DrawCmd& operator[](size_t i) const { return cmd[i]; }
    size_t   maxMeshlets() const { return maxPayload; }

    void     commit(Tempest::Encoder<Tempest::CommandBuffer>& cmd);
    uint16_t commandId(const Material& m, Type type, uint32_t bucketId);
    void     addClusters(uint16_t cmdId, uint32_t meshletCount);

    void     visibilityPass(Tempest::Encoder<Tempest::CommandBuffer>& cmd, int pass);
    void     visibilityVsm(Tempest::Encoder<Tempest::CommandBuffer>& cmd);
    void     prepareShadow(Tempest::Encoder<Tempest::CommandBuffer>& cmd, int layer, uint8_t types = AllTypes);

    void     drawHiZ(Tempest::Encoder<Tempest::CommandBuffer>& cmd);
    // Bits of Type; the level mesh and static objects never move, so a shadow map can keep them
    static constexpr uint8_t StaticTypes = (1u<<Landscape) | (1u<<Static);
    static constexpr uint8_t AllTypes    = 0xFF;

    void     drawCommon(Tempest::Encoder<Tempest::CommandBuffer>& cmd, SceneGlobals::VisCamera viewId, Material::AlphaFunc func,
                        uint8_t types = AllTypes);

    void     drawVsm(Tempest::Encoder<Tempest::CommandBuffer>& cmd);

  private:
    enum TaskLinkpackage : uint8_t {
      T_Scene      = 0,
      T_Payload    = 1,
      T_Instance   = 2,
      T_Bucket     = 3,
      T_Indirect   = 4,
      T_Clusters   = 5,
      T_Lights     = 6,
      T_HiZ        = 7,
      T_VsmPages   = 8,
      T_CmdOffsets = 9,
      };

    enum UboLinkpackage : uint8_t {
      L_Scene      = 0,
      L_Payload    = 1,
      L_Instance   = 2,
      L_Pfx        = L_Instance,
      L_Bucket     = 3,
      L_Ibo        = 4,
      L_Vbo        = 5,
      L_Diffuse    = 6,
      L_Sampler    = 7,
      L_Shadow0    = 8,
      L_Shadow1    = 9,
      L_MorphId    = 10,
      L_Morph      = 11,
      L_SceneClr   = 12,
      L_GDepth     = 13,
      L_CmdOffsets = 14,
      L_SkyIrr     = 15,
      L_InstPrev   = 16,
      L_VsmPages   = L_Shadow0,
      L_Lights     = L_Shadow1,
      };

    struct IndirectCmd {
      uint32_t vertexCount   = 0;
      uint32_t instanceCount = 0;
      uint32_t firstVertex   = 0;
      uint32_t firstInstance = 0;
      uint32_t writeOffset   = 0;
      uint32_t filterBits    = 0;
      };
    static_assert(sizeof(IndirectCmd)==24);

    struct IndexedIndirectCmd {
      uint32_t indexCount    = 0;
      uint32_t instanceCount = 1;
      uint32_t firstIndex    = 0;
      int32_t  vertexOffset  = 0;
      uint32_t firstInstance = 0;
      uint32_t maxIndexCount = 0;
      };
    static_assert(sizeof(IndexedIndirectCmd)==24);

    struct View {
      SceneGlobals::VisCamera viewport = SceneGlobals::V_Main;
      Tempest::StorageBuffer  visClusters, indirectCmd, indexedCmd, expandCmd;
      Tempest::StorageBuffer  vsmClusters;
      };

    bool                     isViewEnabled(SceneGlobals::VisCamera v) const;
    void                     prepareIndexed(Tempest::Encoder<Tempest::CommandBuffer>& cmd, SceneGlobals::VisCamera viewId,
                                            uint32_t alphaMask, uint8_t types);

    void                     setBindings(Tempest::Encoder<Tempest::CommandBuffer>& cmd, const DrawCmd& cx, SceneGlobals::VisCamera viewId);

    VisualObjects&           owner;
    DrawBuckets&             buckets;
    DrawClusters&            clusters;
    const SceneGlobals&      scene;
    size_t                   maxPayload = 0;

    std::vector<DrawCmd>     cmd;
    std::vector<DrawCmd*>    ord;
    bool                     cmdDurtyBit = false;
    View                     views[SceneGlobals::V_Count];
    Tempest::StorageBuffer   visIndicesMain;
    Tempest::StorageBuffer   visIndicesAux;

    const bool               vsmSupported;
    Tempest::StorageBuffer   vsmIndirectCmd;
  };

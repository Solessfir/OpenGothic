#pragma once

#include <Tempest/DescriptorArray>
#include <Tempest/StorageBuffer>

#include <unordered_map>

#include "material.h"
#include <unordered_map>

class StaticMesh;
class AnimMesh;

class DrawBuckets {
  public:
    DrawBuckets();

    struct Bucket {
      const StaticMesh* staticMesh = nullptr;
      const AnimMesh*   animMesh   = nullptr;
      Material          mat;
      const Tempest::Texture2d* sourceTexture = nullptr;
      uint32_t          meshletBase = 0;
      };

    class Id {
      public:
        Id() = default;
        Id(DrawBuckets& owner):owner(&owner){}
        Id(Id&& other) noexcept;
        Id& operator = (Id&& other) noexcept;
        ~Id();

        uint16_t toInt() const { return id; }

        Bucket& operator *  () { return  owner->bucketsCpu[id]; }
        Bucket* operator -> () { return &owner->bucketsCpu[id]; }

      private:
        Id(DrawBuckets* owner, size_t id);

        DrawBuckets* owner = nullptr;
        uint16_t     id    = 0;
      friend class DrawBuckets;
      };

    Id   alloc(const Material& mat, const StaticMesh& mesh, bool isLandscape = false);
    Id   alloc(const Material& mat, const AnimMesh&   mesh);
    bool replaceTexture(const Tempest::Texture2d& source, const Tempest::Texture2d& replacement);

    const Bucket& operator[](size_t i) { return bucketsCpu[i]; }

    auto ssbo() const -> const Tempest::StorageBuffer& { return bucketsGpu; }
    auto buckets() -> const std::vector<Bucket>&;

    auto& textures()      const { return desc.tex;          }
    auto& vbo()           const { return desc.vbo;          }
    auto& ibo()           const { return desc.ibo;          }
    auto& morphId()       const { return desc.morphId;      }
    auto& morph()         const { return desc.morph;        }
    auto  landscapeVbo()  const -> const Tempest::StorageBuffer&;
    auto  landscapeIbo()  const -> const Tempest::StorageBuffer&;
    auto  megaStaticVbo() const -> const Tempest::StorageBuffer& { return megaStatic.vbo;  }
    auto  megaStaticIbo() const -> const Tempest::StorageBuffer& { return megaStatic.ibo8; }
    auto  megaAnimVbo()   const -> const Tempest::StorageBuffer& { return megaAnim.vbo;    }
    auto  megaAnimIbo()   const -> const Tempest::StorageBuffer& { return megaAnim.ibo8;   }

    bool commit(Tempest::Encoder<Tempest::CommandBuffer>& cmd, uint8_t fId);

  private:
    struct MegaEntry {
      const Tempest::StorageBuffer* vbo          = nullptr;
      const Tempest::StorageBuffer* ibo8         = nullptr;
      uint32_t                      meshletBase  = 0;
      uint32_t                      meshletCount = 0;
      };

    struct MegaPool {
      Tempest::StorageBuffer                   vbo;
      Tempest::StorageBuffer                   ibo8;
      std::unordered_map<const void*,uint32_t> meshletBase;
      std::vector<MegaEntry>                   pending;
      uint32_t                                 usedMeshlets     = 0;
      uint32_t                                 capacityMeshlets = 0;
      uint32_t                                 copiedMeshlets   = 0;
      };

    void     updateBindlessArrays();
    uint32_t allocMega(MegaPool& pool, const void* key, const Tempest::StorageBuffer& vbo,
                       const Tempest::StorageBuffer& ibo8);
    void     commitMegaPool(Tempest::Encoder<Tempest::CommandBuffer>& cmd, MegaPool& pool, size_t vertStride);
    Material remapTexture(const Material& mat) const;

    enum BucketFlg : uint32_t {
      BK_SOLID = 0x1,
      BK_SKIN  = 0x2,
      BK_MORPH = 0x4,
      BK_WATER = 0x8,
      BK_CAMERA_FADE = 0x10,
      BK_FADE_MULTIPLY = 0x20,
      };

    struct BucketGpu final {
      Tempest::Vec4  bbox[2];
      Tempest::Point texAniMapDirPeriod;
      float          bboxRadius       = 0;
      float          waveMaxAmplitude = 0;
      float          alphaWeight      = 1;
      float          envMapping       = 0;
      uint32_t       flags            = 0;
      uint32_t       meshletBase      = 0;
      };
    static_assert(sizeof(BucketGpu)==64);

    struct {
      Tempest::DescriptorArray tex;
      Tempest::DescriptorArray vbo;
      Tempest::DescriptorArray ibo;
      Tempest::DescriptorArray morphId;
      Tempest::DescriptorArray morph;
      } desc;

    std::vector<Bucket>      bucketsCpu;
    std::unordered_multimap<const void*,size_t> bucketsByMesh;
    std::unordered_map<const Tempest::Texture2d*,const Tempest::Texture2d*> textureReplacements;
    const StaticMesh*        landscapeMesh   = nullptr;
    MegaPool                 megaStatic;
    MegaPool                 megaAnim;
    Tempest::StorageBuffer   bucketsGpu;
    bool                     bucketsDurtyBit = false;
  };

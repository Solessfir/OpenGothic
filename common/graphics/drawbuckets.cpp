#include "drawbuckets.h"

#include <Tempest/Vec>

#include "graphics/mesh/submesh/staticmesh.h"
#include "graphics/mesh/submesh/animmesh.h"
#include "graphics/mesh/submesh/packedmesh.h"
#include "graphics/shaders.h"

using namespace Tempest;

static size_t roundup(size_t i) {
  const size_t rounding = 1024;
  if(i%rounding!=0)
    i += rounding-i%rounding;
  return i;
  };

DrawBuckets::Id::Id(DrawBuckets* owner, size_t id):owner(owner), id(uint16_t(id)) {
  }

DrawBuckets::Id::Id(Id&& other) noexcept {
  std::swap(owner, other.owner);
  std::swap(id,    other.id);
  }

DrawBuckets::Id& DrawBuckets::Id::operator =(Id&& other) noexcept {
  std::swap(owner, other.owner);
  std::swap(id,    other.id);
  return *this;
  }

DrawBuckets::Id::~Id() {
  }


DrawBuckets::DrawBuckets() {
  }

static void copyBufferWords(Encoder<CommandBuffer>& cmd, StorageBuffer& dst,
                            const StorageBuffer& src, uint32_t dstWordOffset, uint32_t wordCount) {
  if(wordCount==0)
    return;
  struct Push {
    uint32_t dstOffset;
    uint32_t count;
    } push = {dstWordOffset, wordCount};
  cmd.setBinding(0, dst);
  cmd.setBinding(1, src);
  cmd.setPushData(push);
  cmd.setPipeline(Shaders::inst().copyBufRange);
  cmd.dispatchThreads(wordCount);
  }

DrawBuckets::Id DrawBuckets::alloc(const Material& mat, const StaticMesh& mesh, bool isLandscape) {
  const auto resolved = remapTexture(mat);
  auto range = bucketsByMesh.equal_range(&mesh);
  for(auto i=range.first; i!=range.second; ++i) {
    if(bucketsCpu[i->second].sourceTexture==mat.tex && bucketsCpu[i->second].mat==resolved)
      return Id(this, i->second);
    }

  Bucket bx;
  bx.staticMesh    = &mesh;
  bx.mat           = resolved;
  bx.sourceTexture = mat.tex;
  if(isLandscape) {
    if(landscapeMesh==nullptr)
      landscapeMesh = &mesh;
    }
  else if(Shaders::options().doBindless && mesh.morph.anim==nullptr) {
    bx.meshletBase = allocMega(megaStatic, &mesh, mesh.vbo, mesh.ibo8);
    }

  bucketsDurtyBit = true;
  bucketsByMesh.emplace(&mesh, bucketsCpu.size());
  bucketsCpu.emplace_back(std::move(bx));
  return Id(this, bucketsCpu.size()-1);
  }

DrawBuckets::Id DrawBuckets::alloc(const Material& mat, const AnimMesh& mesh) {
  const auto resolved = remapTexture(mat);
  auto range = bucketsByMesh.equal_range(&mesh);
  for(auto i=range.first; i!=range.second; ++i) {
    if(bucketsCpu[i->second].sourceTexture==mat.tex && bucketsCpu[i->second].mat==resolved)
      return Id(this, i->second);
    }

  Bucket bx;
  bx.animMesh      = &mesh;
  bx.mat           = resolved;
  bx.sourceTexture = mat.tex;
  if(Shaders::options().doBindless)
    bx.meshletBase = allocMega(megaAnim, &mesh, mesh.vbo, mesh.ibo8);

  bucketsDurtyBit = true;
  bucketsByMesh.emplace(&mesh, bucketsCpu.size());
  bucketsCpu.emplace_back(std::move(bx));
  return Id(this, bucketsCpu.size()-1);
  }

auto DrawBuckets::landscapeVbo() const -> const StorageBuffer& {
  return landscapeMesh!=nullptr ? landscapeMesh->vbo : megaStatic.vbo;
  }

auto DrawBuckets::landscapeIbo() const -> const StorageBuffer& {
  return landscapeMesh!=nullptr ? landscapeMesh->ibo8 : megaStatic.ibo8;
  }

uint32_t DrawBuckets::allocMega(MegaPool& pool, const void* key, const StorageBuffer& vbo,
                                const StorageBuffer& ibo8) {
  auto it = pool.meshletBase.find(key);
  if(it!=pool.meshletBase.end())
    return it->second;

  const uint32_t meshletCount = uint32_t(ibo8.byteSize() / (PackedMesh::MaxPrim * 4));
  const uint32_t base         = pool.usedMeshlets;
  pool.meshletBase.emplace(key, base);
  if(meshletCount>0) {
    pool.pending.push_back({&vbo, &ibo8, base, meshletCount});
    pool.usedMeshlets += meshletCount;
    }
  return base;
  }

void DrawBuckets::commitMegaPool(Encoder<CommandBuffer>& cmd, MegaPool& pool, size_t vertStride) {
  if(pool.pending.empty() && !pool.vbo.isEmpty())
    return;

  const uint32_t targetMeshlets = std::max<uint32_t>(1, pool.usedMeshlets);
  if(targetMeshlets > pool.capacityMeshlets) {
    uint32_t newCap = std::max<uint32_t>(1024, pool.capacityMeshlets*2);
    while(newCap < targetMeshlets)
      newCap *= 2;

    auto& device  = Resources::device();
    auto  newVbo  = device.ssbo(Tempest::Uninitialized, size_t(newCap) * PackedMesh::MaxVert * vertStride);
    auto  newIbo8 = device.ssbo(Tempest::Uninitialized, size_t(newCap) * PackedMesh::MaxPrim * 4);

    if(pool.copiedMeshlets>0) {
      cmd.setFramebuffer({});
      copyBufferWords(cmd, newVbo,  pool.vbo,  0, uint32_t(size_t(pool.copiedMeshlets) * PackedMesh::MaxVert * vertStride / 4));
      copyBufferWords(cmd, newIbo8, pool.ibo8, 0, uint32_t(size_t(pool.copiedMeshlets) * PackedMesh::MaxPrim));
      }

    Resources::recycle(std::move(pool.vbo));
    Resources::recycle(std::move(pool.ibo8));
    pool.vbo              = std::move(newVbo);
    pool.ibo8             = std::move(newIbo8);
    pool.capacityMeshlets = newCap;
    }

  if(!pool.pending.empty()) {
    cmd.setFramebuffer({});
    for(const auto& e : pool.pending) {
      const uint32_t vboOff = uint32_t(size_t(e.meshletBase)  * PackedMesh::MaxVert * vertStride / 4);
      const uint32_t vboCnt = uint32_t(size_t(e.meshletCount) * PackedMesh::MaxVert * vertStride / 4);
      const uint32_t iboOff = e.meshletBase  * PackedMesh::MaxPrim;
      const uint32_t iboCnt = e.meshletCount * PackedMesh::MaxPrim;
      copyBufferWords(cmd, pool.vbo,  *e.vbo,  vboOff, vboCnt);
      copyBufferWords(cmd, pool.ibo8, *e.ibo8, iboOff, iboCnt);
      }
    pool.pending.clear();
    pool.copiedMeshlets = pool.usedMeshlets;
    }
  }

const std::vector<DrawBuckets::Bucket>& DrawBuckets::buckets() {
  return bucketsCpu;
  }

Material DrawBuckets::remapTexture(const Material& mat) const {
  auto result = mat;
  // Runtime replacement of a single texture, as used by CoM's house walls.
  // Animated materials keep their frame sequence and are not redirected.
  if(mat.frames.empty()) {
    auto it = textureReplacements.find(mat.tex);
    if(it!=textureReplacements.end())
      result.tex = it->second;
    }
  return result;
  }

bool DrawBuckets::replaceTexture(const Texture2d& source, const Texture2d& replacement) {
  auto it = textureReplacements.find(&source);
  const auto* previous = it==textureReplacements.end() ? &source : it->second;
  if(previous==&replacement)
    return false;
  if(&source==&replacement)
    textureReplacements.erase(&source);
  else
    textureReplacements[&source] = &replacement;

  for(auto& b:bucketsCpu) {
    if(b.sourceTexture==&source && b.mat.frames.empty())
      b.mat.tex = &replacement;
    }
  // Rebuild descriptor arrays as well as the CPU material used by bindfull
  // rendering; changing the cached Texture2d alone leaves stale GPU bindings.
  bucketsDurtyBit = true;
  return true;
  }

void DrawBuckets::updateBindlessArrays() {
  if(!Shaders::options().doBindless)
    return;

  std::vector<const Tempest::Texture2d*>     tex;
  std::vector<const Tempest::StorageBuffer*> vbo, ibo;
  std::vector<const Tempest::StorageBuffer*> morphId, morph;
  for(auto& i:bucketsCpu) {
    tex.push_back(i.mat.tex);
    if(i.staticMesh!=nullptr) {
      ibo    .push_back(&i.staticMesh->ibo8);
      vbo    .push_back(&i.staticMesh->vbo);
      morphId.push_back(i.staticMesh->morph.index);
      morph  .push_back(i.staticMesh->morph.samples);
      } else {
      ibo    .push_back(&i.animMesh->ibo8);
      vbo    .push_back(&i.animMesh->vbo);
      morphId.push_back(nullptr);
      morph  .push_back(nullptr);
      }
    }

  // avoid shader linking stutter in vulkan
  tex    .resize(roundup(tex.size()));
  vbo    .resize(roundup(vbo.size()));
  ibo    .resize(roundup(ibo.size()));
  morphId.resize(roundup(morphId.size()));
  morph  .resize(roundup(morph.size()));

  Resources::recycle(std::move(desc.tex));
  Resources::recycle(std::move(desc.vbo));
  Resources::recycle(std::move(desc.ibo));
  Resources::recycle(std::move(desc.morphId));
  Resources::recycle(std::move(desc.morph));

  auto& device = Resources::device();
  desc.tex     = device.descriptors(tex);
  desc.vbo     = device.descriptors(vbo);
  desc.ibo     = device.descriptors(ibo);
  desc.morphId = device.descriptors(morphId);
  desc.morph   = device.descriptors(morph);
  }

bool DrawBuckets::commit(Encoder<CommandBuffer>& cmd, uint8_t fId) {
  if(!bucketsDurtyBit)
    return false;
  bucketsDurtyBit = false;

  std::vector<BucketGpu> bucket;
  for(auto& i:bucketsCpu) {
    BucketGpu bx;
    bx.texAniMapDirPeriod = i.mat.texAniMapDirPeriod;
    bx.waveMaxAmplitude   = i.mat.waveMaxAmplitude;
    bx.alphaWeight        = i.mat.alphaWeight;
    bx.envMapping         = i.mat.envMapping;
    bx.meshletBase        = i.meshletBase;
    if(i.staticMesh!=nullptr) {
      auto& bbox    = i.staticMesh->bbox.bbox;
      bx.bboxRadius = i.staticMesh->bbox.rConservative;
      bx.bbox[0]    = Vec4(bbox[0].x,bbox[0].y,bbox[0].z,0.f);
      bx.bbox[1]    = Vec4(bbox[1].x,bbox[1].y,bbox[1].z,0.f);
      if(i.staticMesh->morph.anim!=nullptr)
        bx.flags |= BK_MORPH;
      }
    else if(i.animMesh!=nullptr) {
      auto& bbox    = i.animMesh->bbox.bbox;
      bx.bboxRadius = i.animMesh->bbox.rConservative;
      bx.bbox[0]    = Vec4(bbox[0].x,bbox[0].y,bbox[0].z,0.f);
      bx.bbox[1]    = Vec4(bbox[1].x,bbox[1].y,bbox[1].z,0.f);
      bx.flags     |= BK_SKIN;
      }
    if(i.mat.alpha==Material::Solid)
      bx.flags |= BK_SOLID;
    if(i.mat.alpha==Material::Water)
      bx.flags |= BK_WATER;
    const bool canFade = i.mat.alpha==Material::AlphaTest || i.mat.alpha==Material::Transparent ||
                         i.mat.alpha==Material::Multiply || i.mat.alpha==Material::Multiply2;
    if(i.mat.cameraObstruction && canFade && !i.mat.isGhost && i.staticMesh!=nullptr &&
       i.staticMesh->morph.anim==nullptr) {
      bx.flags |= BK_CAMERA_FADE;
      if(i.mat.alpha==Material::Multiply || i.mat.alpha==Material::Multiply2)
        bx.flags |= BK_FADE_MULTIPLY;
      }
    bucket.push_back(bx);
    }

  auto& device = Resources::device();
  Resources::recycle(std::move(bucketsGpu));
  bucketsGpu = device.ssbo(bucket);

  if(Shaders::options().doBindless) {
    commitMegaPool(cmd, megaStatic, sizeof(Resources::Vertex));
    commitMegaPool(cmd, megaAnim,   sizeof(Resources::VertexA));
    }

  updateBindlessArrays();
  return true;
  }

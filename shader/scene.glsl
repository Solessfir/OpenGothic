#ifndef SCENE_GLSL
#define SCENE_GLSL

// std140, because uniform buffer
struct SceneDesc {
  mat4  viewProject;
  mat4  viewProjectInv;
  mat4  viewShadow[2];
  mat4  viewProjectLwcInv;
  mat4  viewShadowLwc[2];
  mat4  viewVirtualShadow;
  mat4  viewVirtualShadowLwc;
  mat4  viewProject2VirtualShadow;
  vec4  vsmDdx, vsmDdy;
  mat4  view;
  mat4  project;
  mat4  projectInv;
  vec3  sunDir;
  float waveAnim;
  vec3  ambient;
  float exposure;
  vec3  sunColor;
  float GSunIntensity;
  vec4  frustrum[6];
  vec3  clipInfo;
  uint  tickCount32;
  vec3  camPos;
  float isNight;
  vec2  screenResInv;
  vec2  closeupShadowSlice;
  vec3  pfxLeft;
  uint  underWater;
  vec3  pfxTop;
  float luminanceMed; // for debugging
  vec3  pfxDepth;
  float plPosY;
  ivec2 hiZTileSize;
  ivec2 screenRes;
  vec4  cloudsDir;
  float probeGridBias;
  float cameraFadeNear2;
  float cameraFadeFar2;
  float waterLevel; // around the camera, for caustics
  vec4  cameraFadeTarget;
  vec4  wind; // direction, phase, previous phase
  float waterWaves; // wave_max_amplitude of the water at waterLevel
  float mipBias;  // texture LOD bias while an upscaler reconstructs a higher resolution
  float shadowDebug; // tints the sun shadow cascades, "toggle shadowdebug"
  float padding2;
  mat4  viewProjectPrev; // previous frame, without jitter
  vec2  jitter;          // sub-pixel offset of this frame, in NDC
  vec2  padding3;
  };

struct LightSource {
  vec3  pos;
  float range;
  vec3  color;
  float padd0;
  };

struct MorphDesc {
  uint  indexOffset;
  uint  sample0;
  uint  sample1;
  uint  alpha16_intensity16;
  };

struct Instance {
  mat4x3 mat;
  float  fatness;
  uint   animPtr;
  float  wind;
  uint   padd1;
  };

struct IndirectCmd {
  uint  vertexCount;
  uint  instanceCount;
  uint  firstVertex;
  uint  firstInstance;
  uint  writeOffset;
  uint  filterBits;
  };

struct IndexedIndirectCmd {
  uint  indexCount;
  uint  instanceCount;
  uint  firstIndex;
  int   vertexOffset;
  uint  firstInstance;
  uint  maxIndexCount;
  };

struct Cluster {
  vec4  sphere;
  uint  bucketId_commandId;
  uint  firstMeshlet;
  int   meshletCount;
  uint  instanceId;
  uvec4 lod;
  };

const uint BK_SOLID = 0x1;
const uint BK_SKIN  = 0x2;
const uint BK_MORPH = 0x4;
const uint BK_WATER = 0x8;
const uint BK_CAMERA_FADE = 0x10;
const uint BK_FADE_MULTIPLY = 0x20;

struct Bucket {
  vec4  bbox[2];
  ivec2 texAniMapDirPeriod;
  float bboxRadius;
  float waveMaxAmplitude;
  float alphaWeight;
  float envMapping;
  uint  flags;
  uint  meshletBase;
  };

#endif

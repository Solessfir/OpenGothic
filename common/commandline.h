#pragma once

#include <Tempest/Platform>
#include <Tempest/Dir>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "game/constants.h"

class VersionInfo;
class GothicNotFoundException : std::logic_error {
  using logic_error::logic_error;
  };

class CommandLine {
  public:
    CommandLine(int argc,const char** argv);
    static const CommandLine& inst();

    enum GraphicBackend : uint8_t {
      Vulkan,
      DirectX12
      };
    auto                graphicsApi() const -> GraphicBackend;
    std::string         commandLine() const;
    std::string         parameterValue(std::string_view name) const;
    std::u16string_view rootPath() const;
    std::u16string      scriptPath() const;
    std::u16string      scriptPath(ScriptLang lang) const;
    std::u16string      cutscenePath() const;
    std::u16string      cutscenePath(ScriptLang lang) const;
    std::u16string_view modPath() const { return gmod; }
    std::u16string      nestedPath(const std::initializer_list<const char16_t*> &name, Tempest::Dir::FileType type) const;

    bool                isDevMode()         const { return devmode;      }
    bool                isValidationMode()  const { return isDebug;      }
    bool                isWindowMode()      const { return isWindow;     }
    bool                isRayQuery()        const { return isRQuery;     }
    GiMethod            isRtGi()            const { return isGi;         }
    bool                hasGiArg()          const { return giArg;        }
    bool                isMeshShading()     const { return isMeshSh;     }
    bool                isBindless()        const { return isBindlessSh; }
    bool                hasBindlessArg()    const { return bindlessArg;  }
    ShadowMethod        isShadowsEnabled()  const { return shadowEnable; }
    ShadowMethod        isShadowsDisabled() const { return shadowDisable; }
    bool                doStartMenu()       const { return !noMenu;      }
    Benchmark           isBenchmarkMode()   const { return isBenchmark;  }
    bool                doForceG1()         const { return forceG1;      }
    bool                doForceG2()         const { return forceG2;      }
    bool                doForceG2NR()       const { return forceG2NR;    }
    int32_t             aaPreset()          const { return aaPresetId;   }
    int32_t             taa()               const { return isTaa;        }
    int32_t             dlss()              const { return isDlss;       } // -1 when not given: the game setting decides
    int32_t             rtShadows()         const { return isRtShadows;  }
    int32_t             renderScale()       const { return scale;        }
    std::string_view    defaultSave()       const { return saveDef;      }
    // Pitch and yaw in degrees (yaw relative to the player) and zoom 0..1, for repeatable test views
    const float*        startCamera()       const { return hasCamera ? camera : nullptr; }
    // Minutes since midnight, or -1 to keep the time of the save
    int32_t             startTime()         const { return startTimeMin; }

    std::string         wrldDef;

  private:
    bool                validateGothicPath() const;

    GraphicBackend      graphics = GraphicBackend::Vulkan;
    std::u16string      gpath, gmod;
    std::u16string      gscript;
    std::u16string      gcutscene;
    std::string         saveDef;
    std::vector<std::string> arguments;
    bool                devmode       = false;
    bool                noMenu        = false;
    bool                hasCamera     = false;
    float               camera[3]     = {};
    int32_t             startTimeMin  = -1;
    Benchmark           isBenchmark   = Benchmark::None;
    bool                isWindow      = false;
    bool                isDebug       = false;
#if defined(__OSX__) || defined(__ANDROID__)
    bool                isRQuery      = false;
    bool                isMeshSh      = false;
#else
    bool                isRQuery      = true;
    bool                isMeshSh      = true;
#endif
    bool                isBindlessSh  = true;
    bool                bindlessArg   = false;
    GiMethod            isGi          = GiMethod::None;
    bool                giArg         = false;
    ShadowMethod        shadowEnable  = ShadowMethod::None;
    ShadowMethod        shadowDisable = ShadowMethod::None;
    bool                forceG1       = false;
    bool                forceG2       = false;
    bool                forceG2NR     = false;
    int32_t             aaPresetId    = -1; // -1: use the game settings
    int32_t             isTaa         = -1;
    int32_t             isDlss        = -1;
    int32_t             isRtShadows   = -1;
    int32_t             scale         = -1;
    };


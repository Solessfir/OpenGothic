#include "gamemusic.h"
#include "gothic.h"

#include <Tempest/Sound>
#include <Tempest/Log>

#include "game/definitions/musicdefinitions.h"
#include "dmusic/mixer.h"
#include "resources.h"
#include "dmusic.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdio>
#ifdef OPENGOTHIC_RECORDED_MUSIC
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <minivorbis/minivorbis.h>
#endif

#include <future>
#include <utility>

using namespace Tempest;

static constexpr uint16_t SAMPLE_RATE = 44100;

struct GameMusic::MusicSegment {
  MusicSegment() = default;

  MusicSegment(MusicSegment&& other)
    : theme(std::move(other.theme)), pat(std::move(other.pat)), sgt(std::exchange(other.sgt, nullptr)), tags(other.tags) {
    }
  MusicSegment& operator =(MusicSegment&& other) {
    std::swap(theme, other.theme);
    std::swap(sgt, other.sgt);
    std::swap(pat, other.pat);
    std::swap(tags, other.tags);
    return *this;
    }
  ~MusicSegment() {
    if(sgt != nullptr)
      DmSegment_release(sgt);
    }

  zenkit::IMusicTheme theme;
  Dx8::PatternList    pat;
  DmSegment*          sgt  = nullptr;
  Tags                tags = {};
  };

struct GameMusic::RecordedMusic : Tempest::SoundProducer {
#ifdef OPENGOTHIC_RECORDED_MUSIC
  struct Source {
    std::vector<uint8_t> bytes;
    size_t offset = 0;
    OggVorbis_File file = {};
    bool opened = false;
    int rate = 0, channels = 0;
    ~Source() { if(opened) ov_clear(&file); }
    explicit Source(const std::string& path) {
      // Resolve the KM directory explicitly: basename-only searches can pick
      // a similarly named ambient sound from a different VDF directory.
      auto* entry = Resources::vdfsIndex().resolve(path);
      if(entry==nullptr)
        throw std::runtime_error("Music file not found: "+path);
      auto input = entry->open_read();
      if(input==nullptr)
        throw std::runtime_error("Cannot read OGG music: "+path);
      input->seek(0,zenkit::Whence::END);
      bytes.resize(input->tell());
      input->seek(0,zenkit::Whence::BEG);
      if(input->read(bytes.data(),bytes.size())!=bytes.size())
        throw std::runtime_error("Incomplete OGG music: "+path);
      ov_callbacks cb = {};
      cb.read_func = [](void* dst, size_t size, size_t n, void* p) -> size_t {
        auto& s = *static_cast<Source*>(p);
        if(size==0) return 0;
        const size_t count = std::min(n,(s.bytes.size()-s.offset)/size);
        std::memcpy(dst,s.bytes.data()+s.offset,count*size);
        s.offset += count*size;
        return count;
        };
      cb.seek_func = [](void* p, ogg_int64_t offset, int mode) -> int {
        auto& s = *static_cast<Source*>(p);
        const int64_t base = mode==SEEK_SET ? 0 : mode==SEEK_CUR ? int64_t(s.offset) : mode==SEEK_END ? int64_t(s.bytes.size()) : -1;
        if(base<0 || offset < -base || offset>int64_t(s.bytes.size())-base) return -1;
        s.offset = size_t(base+offset);
        return 0;
        };
      cb.tell_func = [](void* p) -> long { return long(static_cast<Source*>(p)->offset); };
      if(ov_open_callbacks(this,&file,nullptr,0,cb)!=0)
        throw std::runtime_error("Invalid OGG music: "+path);
      opened = true;
      const auto* info = ov_info(&file,-1);
      if(info==nullptr) {
        ov_clear(&file);
        opened = false;
        throw std::runtime_error("Missing OGG music header: "+path);
        }
      rate = int(info->rate);
      channels = info->channels;
      if(rate<=0 || rate>65535 || (channels!=1 && channels!=2)) {
        ov_clear(&file);
        opened = false;
        throw std::runtime_error("Unsupported OGG music format: "+path);
        }
      uint32_t fingerprint = 2166136261u;
      for(const auto byte:bytes)
        fingerprint = (fingerprint^byte)*16777619u;
      Log::i("CoM music data: ",path," bytes=",bytes.size()," fnv1a32=",fingerprint,
             " rate=",rate," channels=",channels);
      }
    };
  std::unique_ptr<Source> source;
  double loopStart = 0;
  float gain = 0.f, target = 1.f;
  uint64_t ramp = 0;
  std::atomic<int32_t> fadeOut{-1};

  RecordedMusic(std::unique_ptr<Source> input, int loopMs, int fadeMs)
    : SoundProducer(uint16_t(input->rate),2), source(std::move(input)) {
    const double duration = ov_time_total(&source->file,-1);
    loopStart = double(loopMs)/1000.0;
    if(loopStart<0 || loopStart>=duration)
      loopStart = 0;
    ramp = uint64_t(std::max(fadeMs,0))*uint64_t(source->rate)/1000;
    if(ramp==0) gain = 1.f;
    }

  void renderSound(int16_t* out, size_t frames) override {
    if(const int ms = fadeOut.exchange(-1); ms>=0) {
      target = 0.f;
      ramp = std::max(uint64_t(1),uint64_t(ms)*uint64_t(source->rate)/1000);
      }
    size_t done = 0;
    bool sought = false;
    while(done<frames) {
      int16_t buffer[2048];
      const size_t wanted = std::min(frames-done,size_t(1024));
      int section = 0;
      const long bytes = ov_read(&source->file,reinterpret_cast<char*>(buffer),int(wanted*size_t(source->channels)*2),0,2,1,&section);
      if(bytes<=0) {
        if(bytes<0 || sought || ov_time_seek(&source->file,loopStart)!=0) {
          std::fill(out+done*2,out+frames*2,int16_t(0));
          return;
          }
        sought = true;
        continue;
        }
      sought = false;
      const size_t count = size_t(bytes)/(size_t(source->channels)*2);
      if(count==0) {
        std::fill(out+done*2,out+frames*2,int16_t(0));
        return;
        }
      for(size_t i=0; i<count; ++i) {
        if(ramp>0) {
          gain += (target-gain)/float(ramp);
          --ramp;
          }
        const size_t at = i*size_t(source->channels);
        out[(done+i)*2]   = int16_t(float(buffer[at])*gain);
        out[(done+i)*2+1] = int16_t(float(buffer[at+(source->channels==2 ? 1 : 0)])*gain);
        }
      done += count;
      }
    }
#else
  RecordedMusic() : SoundProducer(SAMPLE_RATE,2) {}
  void renderSound(int16_t* out, size_t frames) override { std::fill(out,out+frames*2,int16_t(0)); }
#endif
  };

struct GameMusic::MusicProvider : Tempest::SoundProducer {
  using Tempest::SoundProducer::SoundProducer;

  public:
    virtual void stopTheme() {
      std::lock_guard<std::recursive_mutex> guard(pendingSync);
      pendingMusic.reset();
      }

    void setEnabled(bool b) {
      if(enable == b)
        return;

      std::lock_guard<std::recursive_mutex> guard(pendingSync);
      if(b) {
        changeId.fetch_add(1);
        enable.store(true);
        } else {
        enable.store(false);
        stopTheme();
        }
      }

    bool isEnabled() const {
      return enable.load();
      }

    void playTheme(const zenkit::IMusicTheme &theme, GameMusic::Tags tags) {
      std::lock_guard<std::recursive_mutex> guard(pendingSync);
      if(pendingMusic && pendingMusic->file == theme.file && pendingMusic->vol == theme.vol && pendingTags == tags)
        return;
      changeId.fetch_add(1);

      pendingMusic = theme;
      pendingTags  = tags;
      }

  protected:
    static zenkit::MusicTransitionEffect computeTransitionEffect(Tags nextTags, Tags currTags, zenkit::MusicTransitionEffect transtype) {
      const int cur  = currTags & (Tags::Std | Tags::Fgt | Tags::Thr);
      const int next = nextTags & (Tags::Std | Tags::Fgt | Tags::Thr);

      if(next == Tags::Std) {
        if(cur == Tags::Fgt) {
          static auto ret = zenkit::MusicTransitionEffect::INTRO;
          return ret;
          }
        if(cur == Tags::Thr) {
          return zenkit::MusicTransitionEffect::GROOVE;
          }
        }
      else if(next == Tags::Fgt) {
        if(cur == Tags::Thr)
          return zenkit::MusicTransitionEffect::FILL;
        }
      else if(next == Tags::Thr) {
        if(cur == Tags::Fgt)
          return zenkit::MusicTransitionEffect::NONE;
        }

      if(transtype == zenkit::MusicTransitionEffect::UNKNOWN ||
         transtype == zenkit::MusicTransitionEffect::BREAK) {
        // note: break is default in script - idk what is wrong
        static auto ret = zenkit::MusicTransitionEffect::END;
        return ret;
        }
      return transtype;
      }

    virtual void         playSegment(MusicSegment sgt, Tags currentTags) = 0;
    virtual MusicSegment loadSegment(zenkit::IMusicTheme theme, Tags tags) = 0;

    void updateTheme() {
      pullPendingMusic();

      if(!loadFut.valid() || loadFut.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)
        return;

      try {
        auto mus  = loadFut.get();
        auto tags = mus.tags;
        playSegment(std::move(mus), currentTags);
        currentTags = tags;
        }
      catch (std::runtime_error &) {
        Log::e("unable to load sound: \"", futureMusic, "\"");
        stopTheme();
        }
      catch (std::bad_alloc &) {
        Log::e("out of memory for sound: \"", futureMusic, "\"");
        stopTheme();
        }

      futureMusic.clear();
      }

    void destroyLoader() {
      try {
        loadFut = {};
        }
      catch(...) {
        }
      }

  private:
    void pullPendingMusic() {
      if(changeId.load(std::memory_order_relaxed)==currentChgId)
        return;

      std::future<MusicSegment> prevFut;
      std::lock_guard<std::recursive_mutex> guard(pendingSync);
      currentChgId = changeId.load();
      if(!pendingMusic)
        return;

      auto theme = this->pendingMusic.value();
      auto tags  = this->pendingTags;

      if(theme.file.empty()) {
        stopTheme();
        return;
        }

      prevFut     = std::move(loadFut);
      futureMusic = theme.file;
      loadFut     = std::async(std::launch::async, [this, t = std::move(theme), tags]() {
        return this->loadSegment(t, tags);
        });
      }

    std::atomic_bool     enable{true};
    std::atomic_uint32_t changeId  = {};

    std::recursive_mutex               pendingSync;
    Tags                               pendingTags = Tags::Day;
    std::optional<zenkit::IMusicTheme> pendingMusic;

    uint32_t                           currentChgId = {};
    Tags                               currentTags = Tags::Day;
    std::future<MusicSegment>          loadFut;
    std::string                        futureMusic;
    };

struct GameMusic::OpenGothicMusicProvider : GameMusic::MusicProvider {
  using GameMusic::MusicProvider::MusicProvider;

  ~OpenGothicMusicProvider(){
    destroyLoader();
    }

  void renderSound(int16_t *out, size_t n) override {
    if(!isEnabled()) {
      std::memset(out, 0, n * sizeof(out[0]) * 2);
      return;
      }
    updateTheme();
    mix.mix(out, n);
    }

  MusicSegment loadSegment(zenkit::IMusicTheme theme, Tags tags) override {
    MusicSegment ret = {};
    ret.theme = std::move(theme);
    ret.pat   = Resources::loadDxMusic(ret.theme.file.c_str());
    ret.tags  = tags;
    return ret;
    }

  void playSegment(MusicSegment sgt, Tags currentTags) override {
    Dx8::Music m;
    m.addPattern(sgt.pat);
    m.setVolume(sgt.theme.vol);

    auto effect = computeTransitionEffect(sgt.tags, currentTags, sgt.theme.transtype);
    Dx8::DMUS_EMBELLISHT_TYPES em = computeEmbellishment(effect);
    mix.setMusic(m, em);
    }

  void stopTheme() override {
    GameMusic::MusicProvider::stopTheme();
    }

  static Dx8::DMUS_EMBELLISHT_TYPES computeEmbellishment(zenkit::MusicTransitionEffect ef) {
    switch (ef) {
      case zenkit::MusicTransitionEffect::UNKNOWN:
      case zenkit::MusicTransitionEffect::NONE:
        return Dx8::DMUS_EMBELLISHT_NORMAL;
      case zenkit::MusicTransitionEffect::GROOVE:
        return Dx8::DMUS_EMBELLISHT_NORMAL;
      case zenkit::MusicTransitionEffect::FILL:
        return Dx8::DMUS_EMBELLISHT_FILL;
      case zenkit::MusicTransitionEffect::BREAK:
        return Dx8::DMUS_EMBELLISHT_BREAK;
      case zenkit::MusicTransitionEffect::INTRO:
        return Dx8::DMUS_EMBELLISHT_INTRO;
      case zenkit::MusicTransitionEffect::END:
      case zenkit::MusicTransitionEffect::END_AND_INTO:
        return Dx8::DMUS_EMBELLISHT_END;
      }
    return Dx8::DMUS_EMBELLISHT_NORMAL;
    }

  private:
    Dx8::Mixer mix;
  };

static std::pair<DmTiming, DmEmbellishmentType> computeEmbellishmentAndTiming(const zenkit::MusicTransitionEffect effect, const zenkit::MusicTransitionType type) {
  DmEmbellishmentType embellishment = DmEmbellishment_NONE;
  switch (effect) {
    case zenkit::MusicTransitionEffect::UNKNOWN:
    case zenkit::MusicTransitionEffect::NONE:
      embellishment = DmEmbellishment_NONE;
      break;
    case zenkit::MusicTransitionEffect::GROOVE:
      embellishment = DmEmbellishment_GROOVE;
      break;
    case zenkit::MusicTransitionEffect::FILL:
      embellishment = DmEmbellishment_FILL;
      break;
    case zenkit::MusicTransitionEffect::BREAK:
      embellishment = DmEmbellishment_BREAK;
      break;
    case zenkit::MusicTransitionEffect::INTRO:
      embellishment = DmEmbellishment_INTRO;
      break;
    case zenkit::MusicTransitionEffect::END:
      embellishment = DmEmbellishment_END;
      break;
    case zenkit::MusicTransitionEffect::END_AND_INTO:
      embellishment = DmEmbellishment_END_AND_INTRO;
      break;
    }

  DmTiming timing = DmTiming_MEASURE;
  switch (type) {
    case zenkit::MusicTransitionType::UNKNOWN:
    case zenkit::MusicTransitionType::MEASURE:
      timing = DmTiming_MEASURE;
      break;
    case zenkit::MusicTransitionType::IMMEDIATE:
      timing = DmTiming_INSTANT;
      break;
    case zenkit::MusicTransitionType::BEAT:
      timing = DmTiming_BEAT;
      break;
    }

  return std::make_pair(timing, embellishment);
  }

struct GameMusic::GothicKitMusicProvider : GameMusic::MusicProvider {
  GothicKitMusicProvider(uint16_t rate, uint16_t channels) : GameMusic::MusicProvider(rate, channels) {
    /*
    Dm_setRandomNumberGenerator([](void*) -> uint32_t {
      static uint32_t seq = 0xFFFFFFFF;
      seq++;
      return seq;
      }, nullptr);
    */

    DmResult rv = DmPerformance_create(&performance, rate);
    if(rv != DmResult_SUCCESS) {
      Log::e("Unable to create DmPerformance object. Out of memory?");
      }
    }

  ~GothicKitMusicProvider() override {
    destroyLoader();
    DmPerformance_release(performance);
    }

  void renderSound(int16_t *out, size_t n) override {
    if(!isEnabled()) {
      std::memset(out, 0, n * sizeof(out[0]) * 2);
      return;
      }
    updateTheme();
    DmPerformance_renderPcm(performance, out, n * 2, DmRenderOptions(DmRender_SHORT | DmRender_STEREO));
    }

  MusicSegment loadSegment(zenkit::IMusicTheme theme, Tags tags) override {
    MusicSegment ret = {};
    ret.theme = std::move(theme);
    ret.sgt   = Resources::loadMusicSegment(ret.theme.file.c_str());
    ret.tags  = tags;
    return ret;
    }

  void playSegment(MusicSegment sgt, Tags currentTags) override {
    auto effect = computeTransitionEffect(sgt.tags, currentTags, sgt.theme.transtype);
    auto [timing, embellishment] = computeEmbellishmentAndTiming(effect, sgt.theme.transsubtype);
    DmResult rv = DmPerformance_playTransition(performance, sgt.sgt, embellishment, timing);
    if(rv != DmResult_SUCCESS) {
      Log::e("Failed to play theme: ", sgt.theme.file);
      stopTheme();
      }
    DmPerformance_setVolume(performance, sgt.theme.vol);
    }

  void stopTheme() override {
    GameMusic::MusicProvider::stopTheme();
    DmPerformance_playTransition(performance, nullptr, DmEmbellishment_NONE, DmTiming_INSTANT);
    }

  DmEmbellishmentType computeEmbellishment(Tags nextTags, Tags currTags, zenkit::MusicTransitionEffect transtype) const {
    const int cur  = currTags & (Tags::Std | Tags::Fgt | Tags::Thr);
    const int next = nextTags & (Tags::Std | Tags::Fgt | Tags::Thr);

    DmEmbellishmentType embellishment = DmEmbellishment_NONE;
    switch (transtype) {
      case zenkit::MusicTransitionEffect::UNKNOWN:
      case zenkit::MusicTransitionEffect::NONE:
        embellishment = DmEmbellishment_NONE;
        break;
      case zenkit::MusicTransitionEffect::GROOVE:
        embellishment = DmEmbellishment_GROOVE;
        break;
      case zenkit::MusicTransitionEffect::FILL:
        embellishment = DmEmbellishment_FILL;
        break;
      case zenkit::MusicTransitionEffect::BREAK:
        embellishment = DmEmbellishment_BREAK;
        break;
      case zenkit::MusicTransitionEffect::INTRO:
        embellishment = DmEmbellishment_INTRO;
        break;
      case zenkit::MusicTransitionEffect::END:
        embellishment = DmEmbellishment_END;
        break;
      case zenkit::MusicTransitionEffect::END_AND_INTO:
        embellishment = DmEmbellishment_END_AND_INTRO;
        break;
      }

    if(next == Tags::Std) {
      if(cur != Tags::Std)
        embellishment = DmEmbellishmentType::DmEmbellishment_BREAK;
      }
    else if(next == Tags::Fgt) {
      if(cur == Tags::Thr)
        embellishment = DmEmbellishmentType::DmEmbellishment_FILL;
      }
    else if(next == Tags::Thr) {
      if(cur == Tags::Fgt)
        embellishment = DmEmbellishmentType::DmEmbellishment_NONE;
      }

    return embellishment;
    }

  private:
    DmPerformance* performance = nullptr;
  };

static constexpr int PROVIDER_UNINITIALIZED = -1;
static constexpr int PROVIDER_OPENGOTHIC = 0;
// static constexpr int PROVIDER_GOTHICKIT = 1;

GameMusic *GameMusic::instance = nullptr;

GameMusic::GameMusic() {
  instance = this;
  provider = PROVIDER_UNINITIALIZED;

  Gothic::inst().onSettingsChanged.bind(this, &GameMusic::setupSettings);
  setupSettings();
  }

GameMusic::~GameMusic() {
  outgoingSound = SoundEffect();
  recordedSound = SoundEffect();
  sound = SoundEffect();
  instance = nullptr;
  Gothic::inst().onSettingsChanged.ubind(this, &GameMusic::setupSettings);
  }

GameMusic &GameMusic::inst() {
  return *instance;
  }

GameMusic::Tags GameMusic::mkTags(GameMusic::Tags daytime, GameMusic::Tags mode) {
  return Tags(daytime | mode);
  }

void GameMusic::setEnabled(bool e) {
  const bool wasEnabled = enabled;
  enabled = e;
  const bool hasMusic = zoneMusicActive || overrideTheme.has_value();
  impl->setEnabled(e && recordedImpl==nullptr && hasMusic);
  // Stop the OpenAL source as well as the legacy provider. Its streaming
  // buffer may still contain samples prepared before the provider was disabled.
  if(!e || recordedImpl!=nullptr || !hasMusic)
    sound.pause();
  else if(!wasEnabled)
    sound.play();
  if(recordedImpl!=nullptr) {
    if(!e)
      recordedSound.pause();
    else if(!wasEnabled)
      recordedSound.play();
    }
  if(!e)
    outgoingSound.pause();
  }

bool GameMusic::isEnabled() const {
  return enabled;
  }

void GameMusic::setMusic(GameMusic::Music m) {
  const char *clsTheme = "";
  switch (m) {
    case GameMusic::SysLoading:
      clsTheme = "SYS_Loading";
      break;
    }
  if(auto theme = Gothic::musicDef()[clsTheme])
    setMusic(*theme, GameMusic::mkTags(GameMusic::Std, GameMusic::Day));
  }

void GameMusic::setMusic(const zenkit::IMusicTheme &theme, Tags tags) {
  zoneMusicActive = true;
  currentMusic.theme = theme;
  currentMusic.tags  = tags;
  playCurrent();
  }

void GameMusic::clearZoneMusic() {
  zoneMusicActive = false;
  playCurrent();
  }

void GameMusic::overrideTrack(uint32_t instance) {
  if(const auto* track = Gothic::musicDef().recordedTrack(instance)) {
    overrideTheme = track->theme;
    playCurrent();
    }
  else
    Log::e("CoM music: unknown track instance ",instance);
  }

void GameMusic::clearTrackOverride() {
  overrideTheme.reset();
  playCurrent();
  }

void GameMusic::playCurrent() {
  if(!zoneMusicActive && !overrideTheme) {
    recordedSound = SoundEffect();
    outgoingSound = SoundEffect();
    recordedImpl = nullptr;
    recordedFile.clear();
    impl->setEnabled(false);
    sound.pause();
    return;
    }
  const auto& theme = overrideTheme ? *overrideTheme : currentMusic.theme;
  const auto* track = Gothic::musicDef().recordedTrack(theme.file);
  if(track!=nullptr) {
#ifdef OPENGOTHIC_RECORDED_MUSIC
    if(recordedFile==theme.file)
      return;
    try {
      auto input = std::make_unique<RecordedMusic::Source>(theme.file);
      auto producer = std::make_unique<RecordedMusic>(std::move(input),track->loopStart,track->fadeIn);
      auto* implementation = producer.get();
      auto next = device.load(std::move(producer));
      outgoingSound = SoundEffect();
      if(recordedImpl!=nullptr) {
        recordedImpl->fadeOut.store(recordedFadeOut);
        outgoingSound = std::move(recordedSound);
        }
      recordedSound = std::move(next);
      recordedImpl = implementation;
      recordedFile = theme.file;
      recordedFadeOut = track->fadeOut;
      recordedSound.setVolume(Gothic::settingsGetF("SOUND","musicVolume"));
      impl->setEnabled(false);
      sound.pause();
      if(enabled)
        recordedSound.play();
      Log::i("CoM music: playing ",theme.file);
      }
    catch(const std::exception& e) {
      Log::e("CoM music: ",e.what());
      }
#else
    Log::e("CoM OGG music requires audio/Vorbis support");
#endif
    return;
    }
  recordedSound = SoundEffect();
  outgoingSound = SoundEffect();
  recordedImpl = nullptr;
  recordedFile.clear();
  impl->playTheme(theme,currentMusic.tags);
  impl->setEnabled(enabled);
  if(enabled)
    sound.play();
  else
    sound.pause();
  }

void GameMusic::stopMusic() {
  setEnabled(false);
  }

void GameMusic::setupSettings() {
  const int   musicEnabled  = Gothic::settingsGetI("SOUND",    "musicEnabled");
  const float musicVolume   = Gothic::settingsGetF("SOUND",    "musicVolume");
  const int   providerIndex = Gothic::settingsGetI("INTERNAL", "soundProviderIndex");

  if(providerIndex != provider || musicEnabled!=isEnabled()) {
    Log::i("Switching music provider to ", providerIndex == PROVIDER_OPENGOTHIC ? "'OpenGothic'" : "'GothicKit'");
    sound = SoundEffect();

    std::unique_ptr<MusicProvider> p;
    if(providerIndex == PROVIDER_OPENGOTHIC) {
      p = std::make_unique<OpenGothicMusicProvider>(SAMPLE_RATE, 2);
      } else {
      p = std::make_unique<GothicKitMusicProvider>(SAMPLE_RATE, 2);
      }

    provider = providerIndex;
    impl = p.get();
    if(recordedImpl==nullptr)
      impl->playTheme(currentMusic.theme, currentMusic.tags);
    else
      impl->setEnabled(false);

    sound = device.load(std::move(p));
    if(recordedImpl==nullptr)
      sound.play();
    }

  setEnabled(musicEnabled != 0);
  sound.setVolume(musicVolume);
  recordedSound.setVolume(musicVolume);
  outgoingSound.setVolume(musicVolume);
  }

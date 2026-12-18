// DRAFT - not part of the build. Proposed replacement for the Hatshepsut-only
// constants found in the 001.89a audit (see ps2/drafts/README.md).
//
// One text file on the disc (LEVELS.TXT, like the Dreamcast port's
// DCLEVELS.TXT) holds a section per level:
//
//   [Levels/01_Hatshepsut.wld]
//   temple_sectors = 7 9 13 17 21 24 33 36 39 53
//   opening_sounds = Sounds/Player/WalkL.wav Sounds/Player/WalkR.wav
//
// Values are whitespace-separated; '#' starts a comment. Storage is fixed-size
// (no heap) so a profile can be parsed at level load without fragmenting RAM.
// Header-only and engine-free so it can be unit-tested on a PC:
//   g++ -std=c++17 -Wall -Wextra ps2/drafts/level-profile/test_level_profile.cpp
#pragma once

#include <cstddef>
#include <cstdlib>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <strings.h>

namespace ps2level {

constexpr std::size_t MaxPaths = 48;
constexpr std::size_t MaxPathBytes = 6144;
constexpr std::size_t MaxNumbers = 48;

// A list of paths stored back to back in one buffer.
struct PathList {
  const char* items[MaxPaths]{};
  std::size_t count = 0;

  bool Contains(const char* path) const {
    for (std::size_t i = 0; i < count; ++i) {
      if (strcasecmp(items[i], path) == 0) return true;
    }
    return false;
  }
};

struct NumberList {
  long items[MaxNumbers]{};
  std::size_t count = 0;

  bool Contains(long value) const {
    for (std::size_t i = 0; i < count; ++i) {
      if (items[i] == value) return true;
    }
    return false;
  }
};

struct LevelProfile {
  bool found = false;
  // runtime_render.cpp TempleInterior(): dark interiors drawn unlit with FX Lite.
  NumberList templeSectors;
  // PreloadHatshepsutAssets(): sounds decoded before play; extra = combat audio only.
  PathList openingSounds, extraSounds;
  // SoundData.cpp: long ambient beds capped at 11025 Hz in the PCM cache.
  PathList lowRateSounds;
  // RuntimeParticles::PreloadHatshepsutImpactTextures().
  PathList impactTextures;
  // indexed_courtyard.h UsesPalette(), room_render.cpp IndexedCutout() / shade detail.
  PathList paletteTextures, cutoutTextures, shadeDetailTextures;
  // runtime_brushes.cpp courtyard ramp: entity id, sector, floor texture.
  long rampEntity = -1, rampSector = -1;
  const char* rampTexture = nullptr;
  // room_render.cpp ps2Sector33PrewarmEntries (one-based ROOMTEX.PAK ids) and its trigger.
  NumberList prewarmPackEntries;
  long prewarmTriggerSector = -1, prewarmApproachSector = -1;
  // runtime_render.cpp pool zone: start in sector N beyond z, release past z.
  long poolStartSector = -1;
  float poolStartZ = 0, poolReleaseZ = 0, poolCaptureZMin = 0, poolCaptureZMax = 0;
  bool hasPool = false;
  // HITCH section names: "name:sector" pairs for the profiler.
  PathList profileSections;

  char storage[MaxPathBytes]{};
  std::size_t used = 0;
};

namespace detail {

inline const char* SkipSpace(const char* p, const char* end) {
  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) ++p;
  return p;
}

inline bool AddPath(LevelProfile& profile, PathList& list, const char* begin, std::size_t length) {
  if (list.count == MaxPaths || profile.used + length + 1 > MaxPathBytes) return false;
  char* copy = profile.storage + profile.used;
  std::memcpy(copy, begin, length);
  copy[length] = '\0';
  for (std::size_t i = 0; i < length; ++i) if (copy[i] == '\\') copy[i] = '/';
  profile.used += length + 1;
  list.items[list.count++] = copy;
  return true;
}

// Calls fn(begin, length) for every whitespace-separated token in [p, end).
template <typename Fn>
inline bool Tokens(const char* p, const char* end, Fn fn) {
  while ((p = SkipSpace(p, end)) < end) {
    const char* start = p;
    while (p < end && *p != ' ' && *p != '\t' && *p != '\r') ++p;
    if (!fn(start, static_cast<std::size_t>(p - start))) return false;
  }
  return true;
}

inline bool Integer(const char* token, long& out) {
  char* tail = nullptr;
  errno = 0;
  out = std::strtol(token, &tail, 10);
  return tail != token && !*tail && errno != ERANGE && out >= -2147483647L - 1 && out <= 2147483647L;
}

inline bool Numbers(NumberList& list, const char* p, const char* end) {
  return Tokens(p, end, [&](const char* s, std::size_t n) {
    char buffer[32];
    if (n >= sizeof(buffer) || list.count == MaxNumbers) return false;
    std::memcpy(buffer, s, n);
    buffer[n] = '\0';
    long value;
    if (!Integer(buffer, value)) return false;
    list.items[list.count++] = value;
    return true;
  });
}

inline bool Floats(float* out, std::size_t want, const char* p, const char* end) {
  std::size_t got = 0;
  const bool ok = Tokens(p, end, [&](const char* s, std::size_t n) {
    char buffer[32];
    if (got == want || n >= sizeof(buffer)) return false;
    std::memcpy(buffer, s, n);
    buffer[n] = '\0';
    char* tail = nullptr;
    errno = 0;
    out[got++] = std::strtof(buffer, &tail);
    if (errno == ERANGE || !std::isfinite(out[got-1])) return false;
    return *tail == '\0';
  });
  return ok && got == want;
}

}  // namespace detail

// Parses the section for `level` (e.g. "Levels/01_Hatshepsut.wld"; case and
// slash direction are ignored). Returns false on a malformed line in that
// section; `error` then names the key.
inline bool ParseLevelProfile(const char* text, std::size_t size, const char* level,
                              LevelProfile& profile, const char** error = nullptr) {
  using namespace detail;
  profile = LevelProfile{};
  const char* p = text;
  const char* const end = text + size;
  bool inSection = false;
  auto fail = [&](const char* key) {
    if (error) *error = key;
    return false;
  };
  while (p < end) {
    const char* lineEnd = static_cast<const char*>(std::memchr(p, '\n', static_cast<std::size_t>(end - p)));
    if (!lineEnd) lineEnd = end;
    const char* comment = static_cast<const char*>(std::memchr(p, '#', static_cast<std::size_t>(lineEnd - p)));
    const char* stop = comment ? comment : lineEnd;
    const char* s = SkipSpace(p, stop);
    if (s < stop && *s == '[') {
      const char* close = static_cast<const char*>(std::memchr(s, ']', static_cast<std::size_t>(stop - s)));
      inSection = false;
      if (close) {
        const std::size_t n = static_cast<std::size_t>(close - s - 1);
        bool same = std::strlen(level) == n;
        for (std::size_t i = 0; same && i < n; ++i) {
          char a = s[1 + i], b = level[i];
          if (a == '\\') a = '/';
          if (b == '\\') b = '/';
          same = (a | 0x20) == (b | 0x20) || a == b;
        }
        inSection = same;
        profile.found |= same;
      }
    } else if (inSection && s < stop) {
      const char* eq = static_cast<const char*>(std::memchr(s, '=', static_cast<std::size_t>(stop - s)));
      if (!eq) return fail("missing '='");
      const char* keyEnd = eq;
      while (keyEnd > s && (keyEnd[-1] == ' ' || keyEnd[-1] == '\t')) --keyEnd;
      const std::size_t keyLength = static_cast<std::size_t>(keyEnd - s);
      auto key = [&](const char* name) {
        return std::strlen(name) == keyLength && std::strncmp(s, name, keyLength) == 0;
      };
      const char* v = eq + 1;
      auto paths = [&](PathList& list) {
        return Tokens(v, stop, [&](const char* t, std::size_t n) { return AddPath(profile, list, t, n); });
      };
      bool ok = true;
      if (key("temple_sectors")) ok = Numbers(profile.templeSectors, v, stop);
      else if (key("opening_sounds")) ok = paths(profile.openingSounds);
      else if (key("extra_sounds")) ok = paths(profile.extraSounds);
      else if (key("low_rate_sounds")) ok = paths(profile.lowRateSounds);
      else if (key("impact_textures")) ok = paths(profile.impactTextures);
      else if (key("palette_textures")) ok = paths(profile.paletteTextures);
      else if (key("cutout_textures")) ok = paths(profile.cutoutTextures);
      else if (key("shade_detail_textures")) ok = paths(profile.shadeDetailTextures);
      else if (key("profile_sections")) ok = paths(profile.profileSections);
      else if (key("prewarm_pack_entries")) ok = Numbers(profile.prewarmPackEntries, v, stop);
      else if (key("prewarm_sectors")) {
        NumberList two;
        ok = Numbers(two, v, stop) && two.count == 2;
        if (ok) profile.prewarmApproachSector = two.items[0], profile.prewarmTriggerSector = two.items[1];
      } else if (key("ramp")) {
        PathList parts;
        ok = Tokens(v, stop, [&](const char* t, std::size_t n) { return AddPath(profile, parts, t, n); })
            && parts.count == 3;
        if (ok) {
          ok = Integer(parts.items[0], profile.rampEntity) && Integer(parts.items[1], profile.rampSector);
          profile.rampTexture = parts.items[2];
        }
      } else if (key("pool")) {
        float values[5];
        ok = Floats(values, 5, v, stop) && values[0] >= 0 && values[0] < 2147483648.0f
            && std::trunc(values[0]) == values[0] && values[3] <= values[4];
        if (ok) {
          profile.hasPool = true;
          profile.poolStartSector = static_cast<long>(values[0]);
          profile.poolStartZ = values[1];
          profile.poolReleaseZ = values[2];
          profile.poolCaptureZMin = values[3];
          profile.poolCaptureZMax = values[4];
        }
      } else {
        ok = false;
      }
      if (!ok) {
        static char badKey[40];
        const std::size_t n = keyLength < sizeof(badKey) - 1 ? keyLength : sizeof(badKey) - 1;
        std::memcpy(badKey, s, n);
        badKey[n] = '\0';
        return fail(badKey);
      }
    }
    p = lineEnd < end ? lineEnd + 1 : end;
  }
  return true;
}

}  // namespace ps2level

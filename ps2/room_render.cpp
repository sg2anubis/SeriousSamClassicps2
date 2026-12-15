#include <Engine/StdH.h>
#include <Engine/Base/Stream.h>
#include <Engine/Base/ListIterator.inl>
#include <Engine/Brushes/Brush.h>
#include <Engine/Graphics/Texture.h>
#include <Engine/Graphics/TextureEffects.h>
#include <Engine/Entities/Entity.h>
#include <Engine/World/World.h>
#include <Engine/World/WorldSettings.h>
#include <Engine/Graphics/RenderScene.h>
#include <Engine/Templates/BSP.h>
#include <Engine/Templates/BSP_internal.h>
#include <Engine/Templates/StaticArray.cpp>

#include "room_render.h"
#include "fire_pixels.h"
#include "graphics_guard.h"
#include "DataPath.h"

#include <dmaKit.h>
#include <gsInline.h>
#include <gsTexManager.h>
#include <malloc.h>
#include <fcntl.h>
#include <unistd.h>
#include <sio.h>
#include "heap_trace.h"
#include "music_stream.h"
#include <kernel.h>
#include <timer.h>
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
#include <libcdvd.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include "indexed_courtyard.h"
#if defined(SSPS2_RAMP_XGKICK) || defined(SSPS2_RAMP_LIBRW)
#include "courtyard_xgkick.h"
#elif defined(SSPS2_RAMP_READBACK)
#include "courtyard_vu1.h"
#endif

#if defined(SSPS2_RAMP_LIBRW)
static void CenterRoomTriangle(RoomVertex*, const RoomTexture&);
#include "courtyard_librw.h"
#endif

#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
#include "experiments/librw/courtyard-capture.h"
#endif

// gsKit drops the block owner on eviction without clearing GSTEXTURE::Vram.
// Read the installed texture manager's block list before a source-less bind.
struct SVramBlock {
  unsigned iStart;
  unsigned iSize;
  unsigned iUseCount;
  unsigned iUseCountPrev;
  GSTEXTURE* tex;
  SVramBlock* pNext;
  SVramBlock* pPrev;
};

extern "C" SVramBlock* __head;

bool ps2RoomVu1 = false;
static struct {
  unsigned ramp, world, batches, temple, frames, lastFrame, drawUs, maxUs;
} vuStats;
bool ps2Swizzle = true;
static unsigned fastUploads, linearUploads, alignedUploads, reducedUploads, bindUs, packetFallbacks;
void TraceUploadSummary()
{
#ifdef SSPS2_RAMP_LIBRW
  TraceRoom("SSPS2 ROOM END: mode=%s world_tri=%u ramp_tri=%u sector7_tri=%u world_batches=%u world_frames=%u draw_us=%u max_us=%u failed=%d",
            ps2RoomVu1 ? "VU1" : "EE",vuStats.world,vuStats.ramp,vuStats.temple,
            vuStats.batches,vuStats.frames,vuStats.drawUs,vuStats.maxUs,
            int(courtyard_librw::state == courtyard_xgkick::State::Failed));
#endif
  TraceRoom("SSPS2 UPLOAD END: fast=%u linear=%u aligned8k=%u reduced=%u fallback=%u bind_us=%u",
            fastUploads, linearUploads, alignedUploads, reducedUploads, packetFallbacks, bindUs);
}

bool ps2SerializePackedZoneReads = false;
bool ps2DoorChunkPriority = false;
bool ps2TraceDoorwayPack = false;
bool ps2TraceSector33Entry = false;
bool ps2Sector33Prewarm = true;
// One-based pack IDs verified against the SSAM_001.71 fixture.
unsigned ps2Sector33PrewarmEntries[32]{
    9, 15, 17, 52, 55, 20, 22, 8, 21, 1, 121, 13,
    101, 16, 102, 12, 25, 108, 23, 107, 19, 40, 53,
};

// One-based zone chunk numbers for a manifest derived from this disc.
unsigned ps2DoorChunkOrder[16]{};

namespace {

struct CameraVertex {
  float x, y, z, s, t;
};

constexpr float DegreesToRadians = 3.14159265f / 180.0f;
constexpr float HorizontalHalfTangent = 0.84f;
constexpr int MaxClippedVertices = 3 + 5 + MaxAperturePlanes;
constexpr int ForegroundDepth = 128;
constexpr int ViewModelDepth = 64512;
constexpr unsigned MaxTextureSide = 128;
constexpr unsigned TextureStagingBudget = 160 * 1024;
constexpr std::size_t RecentRegionTextures = 8;
constexpr unsigned RecentRegionFrames = 90;
unsigned roomFrame = 0;
INDEX roomTraceSector = -1;
bool roomDiagnostics = false;
bool verboseRoomDiagnostics = false;
unsigned textureRecoveries = 0;
u32 tracedDownscales[32]{};
unsigned tracedDownscaleCount = 0;
unsigned suppressedTextureReuploads = 0;
u32 tracedReuploads[128]{};
unsigned tracedReuploadCount = 0;

struct TracePlacement {
  u64 format;
  u32 filename;
  u32 vram;
  u32 clut;
  const char* source;
};
TracePlacement tracedPlacements[128]{};
unsigned tracedPlacementCount = 0;
unsigned nextTracePlacement = 0;
bool traceRoomLighting = false;
bool templeFloor = false;
struct RoomLightingSample {
  unsigned batches = 0;
  unsigned staticTint = 0;
  unsigned shadeLayer = 0;
  unsigned shadowBlend = 0;
  unsigned dark = 0;
};
RoomLightingSample roomLighting;

struct SkippedTexture {
  char name[128]{};
  unsigned frame = 0;
  INDEX sector = -1;
};
SkippedTexture skippedTextures[16]{};
unsigned nextSkippedTexture = 0;

SkippedTexture* FindSkippedTexture(const char* name)
{
  auto* end = std::end(skippedTextures);
  auto* entry = std::find_if(std::begin(skippedTextures), end, [&](const SkippedTexture& item) {
    return item.frame && std::strcmp(item.name, name) == 0;
  });
  return entry == end ? nullptr : entry;
}
// Serialized EE decode scratch. A packed source can also use its byte
// representation while downsampling, before any GRO decode begins.
alignas(128) courtyard::QuantizeScratch scratch;
unsigned textureDecodes = 0;
unsigned texturePackReads = 0;
bool timeRoomTextures = false;
RoomTextureTiming roomTextureTiming{};

unsigned TextureMicroseconds(const CTimerValue& start)
{
  return static_cast<unsigned>((_pTimer->GetHighPrecisionTimer() - start).GetSeconds() * 1000000.0 + 0.5);
}

// Inverse lookup for the linear downsampler when a packed T8 copy must shrink.
unsigned SwizzleOffset(unsigned x, unsigned y)
{
  const unsigned block = (y & ~15u) * 128 + (x & ~15u) * 2;
  const unsigned row = (((y & ~3u) >> 1) + (y & 1)) & 7;
  const unsigned lane = (x + (((y + 2) >> 2 & 1) * 4)) & 7;
  return block + row * 256 + lane * 4 + ((y >> 1) & 1) + ((x >> 2) & 2);
}

#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
struct PackedRoomTexture {
  char name[128];
  u32 width, height, psm, clutPsm, mexWidth, mexHeight, texels, palette, offset;
};

class RoomTexturePack;
// May be null during startup. Never construct the pack from a failed allocation.
RoomTexturePack* activePack = nullptr;

class RoomTexturePack {
public:
  RoomTexturePack()
  {
    constexpr u32 maxEntries = 512;
    char path[512];
    const char* executable = _fnmApplicationPath;
    const bool disc = PS2IsDiscPath(executable);
    const char* name = ps2Swizzle ? (disc ? "ROOMSWZ.PAK;1" : "ROOMSWZ.PAK")
                                  : (disc ? "ROOMTEX.PAK;1" : "ROOMTEX.PAK");
    if (!PS2BuildDataPath(executable, name, path, sizeof(path))) return;
    descriptor = open(path, O_RDONLY);
    if (descriptor < 0 && ps2Swizzle) {
      ps2Swizzle = false;
      TraceRoom("SSPS2 UPLOAD: missing swizzled pack, using linear");
      if (!PS2BuildDataPath(executable, disc ? "ROOMTEX.PAK;1" : "ROOMTEX.PAK", path, sizeof(path))) return;
      descriptor = open(path, O_RDONLY);
    }
    if (descriptor < 0) return;
    u32 header[3];
    if (!ReadAll(header, sizeof(header)) || header[0] != (ps2Swizzle ? 0x315a5753u : 0x31584554u)
        || (header[1] != 1 && header[1] != 2) || !header[2] || header[2] > maxEntries) return;
    if (header[1] == 2 && !ReadAll(zoneRange, sizeof(zoneRange))) return;
    entries.resize(header[2]);
    poolRequests.resize(header[2]);
    if (!ReadAll(entries.data(), sizeof(PackedRoomTexture) * entries.size())
        || (bytes = lseek(descriptor, 0, SEEK_END)) < 0) {
      entries.clear();
      return;
    }
    activePack = this;
    TraceRoom("SSPS2 TEXTURE PACK: %u entries, %ld bytes", header[2], bytes);
  }

  ~RoomTexturePack()
  {
    activePack = nullptr;
    ClearWarm();
    if (descriptor >= 0) close(descriptor);
  }

  void ReserveZone()
  {
    constexpr unsigned limit = 1024 * 1024;
    const unsigned size = zoneRange[1];
    if (capacity || entries.empty() || !size || size > limit || zoneRange[0] > static_cast<unsigned>(bytes)
        || size > static_cast<unsigned>(bytes) - zoneRange[0]) return;
    while (capacity < size) {
      const unsigned length = std::min(ChunkBytes, size - capacity);
      auto* data = static_cast<u32*>(memalign(128, length));
      if (!data) break;
      pages[capacity / ChunkBytes].pixels.reset(data);
      SyncDCache(data, reinterpret_cast<u8*>(data) + length);
      capacity += length;
    }
  }

  unsigned WarmZone()
  {
    ReserveZone();
    if (!capacity || lseek(descriptor, zoneRange[0], SEEK_SET) < 0) return 0;
    for (unsigned pos = 0; pos < capacity; pos += ChunkBytes) {
      if (!ReadAll(PageData(pos), std::min(ChunkBytes, capacity - pos))) return 0;
    }
    readyBytes = capacity;
    readyChunks = ChunkMask(0, readyBytes);
    return readyBytes;
  }

  bool StartAsyncZone()
  {
    constexpr unsigned sectorBytes = 2048;
    ReserveZone();
    if (async) return true;
    if (!capacity || !PS2IsDiscPath(_fnmApplicationPath)
        || zoneRange[0] % sectorBytes || capacity % sectorBytes) return false;
    sceCdlFILE file{};
    if (!sceCdInit(SCECdINIT) || !sceCdSearchFile(&file, ps2Swizzle ? "\\ROOMSWZ.PAK;1" : "\\ROOMTEX.PAK;1")
        || zoneRange[0] > file.size || capacity > file.size - zoneRange[0]) return false;
    zoneLba = file.lsn + zoneRange[0] / sectorBytes;
    readyBytes = 0;
    readyChunks = 0;
    pendingBytes = 0;
    async = true;
    return true;
  }

  void PollAsyncZone()
  {
    if (!async) return;
    if (!FinishPendingRead(false)) return;
    if (readyBytes == capacity) {
      async = false;
      return;
    }

    constexpr unsigned sectorBytes = 2048;
    const unsigned chunkCount = (capacity + ChunkBytes - 1) / ChunkBytes;
    unsigned chunk = 0;
    if (ps2DoorChunkPriority) {
      for (const unsigned oneBased : ps2DoorChunkOrder) {
        if (oneBased != 0 && oneBased <= chunkCount && !(readyChunks & (1u << (oneBased - 1)))) {
          chunk = oneBased - 1;
          break;
        }
      }
    }
    while (readyChunks & (1u << chunk)) ++chunk;
    const unsigned offset = chunk * ChunkBytes;
    const unsigned size = std::min(ChunkBytes, capacity - offset);
    auto* const data = PageData(offset);
    if (PS2MusicIdle(false) && sceCdRead(zoneLba + offset / sectorBytes, size / sectorBytes, data, &readMode)) {
      pendingOffset = offset;
      pendingBytes = size;
      if (ps2DoorChunkPriority) TraceRoom("SSPS2 DOOR PRIORITY: queued chunk %u", chunk + 1);
    }
  }

  unsigned ReadyBytes() const { return readyBytes; }

  void ClearWarm()
  {
    ClearApproach();
    if (pendingBytes != 0) sceCdSync(0);
    pendingBytes = 0;
    readyBytes = 0;
    readyChunks = 0;
    async = false;
    for (auto& page : pages) page.pixels.reset();
    capacity = 0;
  }

  bool ReclaimStaging()
  {
    if (!capacity && !approachBytes) return false;
    // Keep the highest-priority prefix. Never return a CD DMA target to malloc.
    if (!FinishPendingRead(true) && pendingBytes) return false;
    const unsigned previous = capacity + approachBytes;
    ClearApproach();
    for (unsigned i = 0; i < 2 && capacity; ++i) {
      const unsigned last = (capacity - 1) / ChunkBytes;
      pages[last].pixels.reset();
      if (readyChunks & (1u << last)) {
        readyBytes -= capacity - last * ChunkBytes;
        readyChunks &= ~(1u << last);
      }
      capacity = last * ChunkBytes;
    }
    if (readyBytes == capacity) async = false;
    TraceRoom("SSPS2 POOL PRESSURE: released=%u B retained=%u B", previous - capacity, capacity);
    return true;
  }

  void TrimBeforeTemple()
  {
    // Keep the front of the door pack. Do not interfere with an active read
    // or discard a zone that has already been filled by manual prefetch.
    if (async || pendingBytes || readyBytes) return;
    while (capacity > 512 * 1024 && ReclaimStaging()) {}
  }

  void TracePoolRequests() const
  {
    for (std::size_t i = 0; i < entries.size(); ++i) {
      if (poolRequests[i]) TraceRoom("SSPS2 POOL ASSET: %u %s", entries[i].psm, entries[i].name);
    }
  }

  bool capturePool = false;
  unsigned poolHits = 0;

  bool Load(RoomTexture& material, bool& readFromDisc)
  {
    GSTEXTURE& texture = material.texture;
    const auto entry = std::find_if(entries.begin(), entries.end(), [&](const PackedRoomTexture& item) {
      return item.name[sizeof(item.name) - 1] == 0
          && item.psm == static_cast<u32>(texture.PSM) && stricmp(item.name, material.filename) == 0;
    });
    if (entry == entries.end()) {
      TracePoolMiss(material, "no_matching_variant", 0);
      return false;
    }
    if (!entry->width || !entry->height
        || entry->width > MaxTextureSide || entry->height > MaxTextureSide
        || (entry->width & (entry->width - 1)) || (entry->height & (entry->height - 1))
        || entry->mexWidth < entry->width || entry->mexHeight < entry->height
        || entry->texels != gsKit_texture_size(entry->width, entry->height, texture.PSM)) return false;
    const unsigned paletteBytes = texture.PSM == GS_PSM_T8 ? gsKit_texture_size(16, 16, GS_PSM_CT32) : 0;
    if (entry->palette != paletteBytes || (paletteBytes && entry->clutPsm != GS_PSM_CT32)) return false;
    const unsigned size = entry->texels + paletteBytes;
    const unsigned end = static_cast<unsigned>(bytes);
    if (entry->offset > end || size > end - entry->offset) {
      TracePoolMiss(material, "invalid_pack_range", entry->offset);
      return false;
    }
    const bool inZone = capacity && entry->offset >= zoneRange[0];
    const unsigned relative = inZone ? entry->offset - zoneRange[0] : 0;
    const bool withinZone = inZone && size && relative <= capacity && size <= capacity - relative;
    const unsigned requiredChunks = withinZone ? ChunkMask(relative, size) : 0;
    const auto isReady = [&] {
      return withinZone && (readyChunks & requiredChunks) == requiredChunks;
    };
    if (!isReady()) {
      const char* reason = !capacity ? "no_zone" : !withinZone ? "outside_zone"
          : async ? "not_ready" : "zone_inactive";
      TracePoolMiss(material, reason, entry->offset);
    }
    if (!isReady() && ps2SerializePackedZoneReads && pendingBytes != 0) {
      const auto start = _pTimer->GetHighPrecisionTimer();
      if (!FinishPendingRead(true) && pendingBytes != 0) return false;
      auto elapsed = _pTimer->GetHighPrecisionTimer() - start;
      TraceRoom("SSPS2 PREFETCH: serialized packed fallback, waited %u us",
                static_cast<unsigned>(elapsed.GetSeconds() * 1000000.0));
    }
    const bool fromZone = isReady();
    const auto index = static_cast<unsigned>(entry - entries.begin());
    readFromDisc = false;
    const char* origin = "zone";
    unsigned ioUs = 0;
    const bool swizzled = ps2Swizzle && entry->psm == GS_PSM_T8 && entry->width == 128 && entry->height == 128;
    unsigned width = entry->width, height = entry->height, texels = entry->texels;
    auto* held = std::find_if(std::begin(approach), std::end(approach),
        [&](const ApproachEntry& item) { return item.pixels && item.index == index; });
    if (held != std::end(approach) && !fromZone) {
      material.pixels = std::move(held->pixels);
      approachBytes -= size;
      origin = "warm";
    } else {
      // A packed hit must not turn into a more expensive GRO inflate just
      // because the full-size retained copy cannot fit in one EE block.
      PackedPixels pixels(nullptr, free);
      while (!pixels) {
        pixels.reset(static_cast<u32*>(memalign(128, texels + paletteBytes)));
        if (pixels) break;
        // The first eight pages cover the doorway. Give up lower-priority
        // staging before reducing visible surfaces. Recheck residency on retry.
        if (capacity > 8 * ChunkBytes && ReclaimStaging()) return Load(material, readFromDisc);
        if (width <= 8 && height <= 8) {
          if (ReclaimStaging()) return Load(material, readFromDisc);
          return false;
        }
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
        texels = gsKit_texture_size(width, height, texture.PSM);
      }
      auto* output = reinterpret_cast<u8*>(pixels.get());
      const bool reduced = width != entry->width || height != entry->height;
      auto* input = reduced ? reinterpret_cast<u8*>(&scratch) : output;
      if (reduced && size > sizeof(scratch)) return false;
      if (fromZone) {
        for (unsigned done = 0; done < size;) {
          const unsigned pos = relative + done;
          const unsigned count = std::min(size - done, ChunkBytes - pos % ChunkBytes);
          std::memcpy(input + done, PageData(pos) + pos % ChunkBytes, count);
          done += count;
        }
        ++poolHits;
      } else {
        const auto start = ps2TraceSector33Entry ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
        if (lseek(descriptor, entry->offset, SEEK_SET) < 0 || !ReadAll(input, size)) return false;
        if (ps2TraceSector33Entry) ioUs = TextureMicroseconds(start);
        origin = "disc";
        readFromDisc = true;
      }
      if (reduced) {
        const unsigned stride = texture.PSM == GS_PSM_T8 ? 1 : texture.PSM == GS_PSM_CT16 ? 2 : 4;
        std::memset(output, 0, texels);
        for (unsigned y = 0; y < height; ++y) {
          const unsigned row = y * (entry->height / height) * entry->width;
          for (unsigned x = 0; x < width; ++x) {
            const unsigned pos = row + x * (entry->width / width);
            const unsigned offset = swizzled ? SwizzleOffset(pos % 128, pos / 128) : pos * stride;
            std::memcpy(output + (y * width + x) * stride, input + offset, stride);
          }
        }
        if (paletteBytes) std::memcpy(output + texels, input + entry->texels, paletteBytes);
        if (roomDiagnostics && (verboseRoomDiagnostics || tracedDownscaleCount < 32)) {
          if (!verboseRoomDiagnostics) tracedDownscales[tracedDownscaleCount++] = material.filename.GetHash();
          TraceRoom("SSPS2 PACK REDUCED: %.100s %ux%u to %ux%u", entry->name,
                    entry->width, entry->height, width, height);
        }
      }
      material.pixels = std::move(pixels);
    }
    auto* source = material.pixels.get();
    if (capturePool) poolRequests[index] = true;
    if (ps2TraceDoorwayPack) {
      TraceRoom("SSPS2 DOOR PACK: %u PSM %u %u B %s %s",
                index + 1, entry->psm, size, origin, entry->name);
    }
    if (ps2TraceSector33Entry) {
      TraceRoom("SSPS2 ENTRY PACK: %u PSM %u %u B %u us %s %s",
                index + 1, entry->psm, size, ioUs, origin, entry->name);
    }

    material.swizzled = swizzled && width == 128 && height == 128;
    if (swizzled && !material.swizzled) ++reducedUploads;
    material.uploadSource = readFromDisc ? "pack" : origin;
    material.pixelBytes = texels + paletteBytes;
    material.mexWidth = entry->mexWidth;
    material.mexHeight = entry->mexHeight;
    texture.Width = width;
    texture.Height = height;
    texture.Filter = GS_FILTER_LINEAR;
    texture.Mem = source;
    if (paletteBytes) {
      texture.ClutPSM = entry->clutPsm;
      texture.Clut = reinterpret_cast<u32*>(reinterpret_cast<u8*>(source) + texels);
    }
    return true;
  }

  void PrewarmApproach()
  {
    if (pendingBytes || async) return;
    constexpr unsigned budget = 256 * 1024;
    while (approachCursor < sizeof(approach) / sizeof(approach[0])) {
      const unsigned slot = approachCursor++;
      const unsigned key = ps2Sector33PrewarmEntries[slot];
      if (!key || key > entries.size()) return;
      const auto& entry = entries[key - 1];
      const unsigned end = static_cast<unsigned>(bytes);
      if (entry.offset > end || entry.texels > end - entry.offset
          || entry.palette > end - entry.offset - entry.texels) continue;
      const unsigned size = entry.texels + entry.palette;
      if (!size || size > budget - approachBytes) continue;
      const auto start = _pTimer->GetHighPrecisionTimer();
      auto pixels = ReadPackedPixels(entry, size);
      if (!pixels) return;
      approach[slot].index = key - 1;
      approach[slot].pixels = std::move(pixels);
      approachBytes += size;
      if (!roomDiagnostics || verboseRoomDiagnostics) {
        const unsigned elapsed = TextureMicroseconds(start);
        TraceRoom("SSPS2 APPROACH PREWARM: %u, %u B, %u us, retained %u B, %s",
                  key, size, elapsed, approachBytes, entry.name);
      } else if (approachCursor % 8 == 0 || !ps2Sector33PrewarmEntries[approachCursor % 32]) {
        TraceRoom("SSPS2 APPROACH PREWARM: slot=%u retained=%u B", approachCursor, approachBytes);
      }
      return;
    }
  }

  void ClearApproach()
  {
    if (approachCursor && RoomDiagnosticsEnabled())
      TraceRoom("SSPS2 APPROACH CLEAR: unused=%u B", approachBytes);
    for (auto& item : approach) item.pixels.reset();
    approachCursor = approachBytes = 0;
  }

  bool Idle(bool wait) { return FinishPendingRead(wait) || !pendingBytes; }
private:
  using PackedPixels = std::unique_ptr<u32, decltype(&free)>;

  struct ApproachEntry {
    unsigned index = 0;
    PackedPixels pixels{nullptr, free};
  };

  PackedPixels ReadPackedPixels(const PackedRoomTexture& entry, unsigned size) const
  {
    PackedPixels pixels(static_cast<u32*>(memalign(128, size)), free);
    if (!pixels || lseek(descriptor, entry.offset, SEEK_SET) < 0 || !ReadAll(pixels.get(), size)) {
      pixels.reset();
    }
    return pixels;
  }

  static constexpr unsigned ChunkBytes = 64 * 1024;

  static unsigned ChunkMask(unsigned offset, unsigned size)
  {
    const unsigned first = offset / ChunkBytes;
    const unsigned last = (offset + size - 1) / ChunkBytes;
    return ((1u << (last - first + 1)) - 1u) << first;
  }

  bool FinishPendingRead(bool wait)
  {
    if (pendingBytes == 0) return true;
    if (sceCdSync(wait ? 0 : 1) != 0) return false;
    const unsigned completed = pendingBytes;
    pendingBytes = 0;
    const int error = sceCdGetError();
    if (error != SCECdErNO) {
      async = false;
      TraceRoom("SSPS2 PREFETCH: async read error %d", error);
      return false;
    }
    auto* const data = PageData(pendingOffset);
    InvalidDCache(data, data + completed);
    readyChunks |= ChunkMask(pendingOffset, completed);
    readyBytes += completed;
    return true;
  }

  bool ReadAll(void* destination, std::size_t size) const
  {
    auto* output = static_cast<u8*>(destination);
    while (size != 0) {
      const auto count = read(descriptor, output, size);
      if (count <= 0) return false;
      output += count;
      size -= count;
    }
    return true;
  }

  void TracePoolMiss(const RoomTexture& material, const char* reason, unsigned offset)
  {
    if (!roomDiagnostics || !capturePool) return;
    const auto* name = static_cast<const char*>(material.filename);
    for (const auto& miss : poolMisses) {
      if (miss.reason == reason && miss.psm == static_cast<u32>(material.texture.PSM)
          && std::strcmp(miss.name, name) == 0) return;
    }
    auto& record = poolMisses[nextPoolMiss++ % (sizeof(poolMisses) / sizeof(poolMisses[0]))];
    record.reason = reason;
    record.psm = material.texture.PSM;
    std::snprintf(record.name, sizeof(record.name), "%s", name);
    TraceRoom("SSPS2 POOL MISS: %s psm=%u off=%u zone=%u+%u ready=%u pending=%u chunks=%x %.100s",
              reason, record.psm, offset, zoneRange[0], capacity, readyBytes, pendingBytes,
              readyChunks, name);
  }
  struct PoolMiss {
    const char* reason = nullptr;
    u32 psm = 0;
    char name[128]{};
  };
  PoolMiss poolMisses[32]{};
  unsigned nextPoolMiss = 0;

  int descriptor = -1;
  std::vector<PackedRoomTexture> entries;
  long bytes = 0;
  unsigned zoneRange[2]{};
  struct Page { PackedPixels pixels{nullptr, free}; };
  Page pages[1024 * 1024 / ChunkBytes]{};
  unsigned capacity = 0;

  u8* PageData(unsigned offset) const
  {
    return reinterpret_cast<u8*>(pages[offset / ChunkBytes].pixels.get());
  }

  sceCdRMode readMode{4, SCECdSpinNom, SCECdSecS2048, 0};
  unsigned zoneLba = 0;
  unsigned readyBytes = 0;
  unsigned readyChunks = 0;
  unsigned pendingOffset = 0;
  unsigned pendingBytes = 0;
  bool async = false;
  std::vector<bool> poolRequests;
  ApproachEntry approach[32]{};
  unsigned approachCursor = 0;
  unsigned approachBytes = 0;
};

RoomTexturePack& GetRoomTexturePack()
{
  static RoomTexturePack pack;
  return pack;
}
#endif

#ifdef SSPS2_CAPTURE_ROOM_TEXTURES
void ExportRoomTexture(const RoomTexture& material)
{
  const GSTEXTURE& texture = material.texture;
  const auto* name = static_cast<const char*>(material.filename);
  const unsigned texels = gsKit_texture_size(texture.Width, texture.Height, texture.PSM);
  const unsigned header[] = {static_cast<unsigned>(std::strlen(name)), texture.Width, texture.Height,
      static_cast<unsigned>(texture.PSM), static_cast<unsigned>(texture.ClutPSM),
      static_cast<unsigned>(material.mexWidth), static_cast<unsigned>(material.mexHeight),
      texels, material.pixelBytes - texels};
  std::FILE* file = std::fopen("host:room-texels.bin", "ab");
  if (!file) return;
  fwrite(header, sizeof(header), 1, file);
  fwrite(name, 1, header[0], file);
  fwrite(material.pixels.get(), 1, material.pixelBytes, file);
  fclose(file);
}
#endif

// These color palettes contain the original cutout mask. The general
// fallback quantizer is opaque, so a pack miss must decode them as CT32.
static bool IndexedCutout(const CTFileName& name)
{
  return stricmp(name, "Textures/Levels/Hatshepsut/ColumnArtwork01.tex") == 0
      || stricmp(name, "Textures/Levels/Hatshepsut/StormyTopMap.tex") == 0
      || stricmp(name, "Models/Plants/Ivy01/Ivy01.tex") == 0;
}

void DecodeTexture(RoomTexture& material, bool preserveAlpha)
{
  const bool firstDecode = material.texture.Width == 0;
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  auto& pack = GetRoomTexturePack();
  bool readFromDisc = false;
  if (pack.Load(material, readFromDisc)) {
    if (readFromDisc) ++texturePackReads;
    return;
  }
#endif
  if (!material.shadeDetail && material.texture.PSM == GS_PSM_T8 && IndexedCutout(material.filename)) {
    preserveAlpha = true;
    material.texture.PSM = GS_PSM_CT32;
    material.texture.Clut = nullptr;
  }
  material.swizzled = false;
  material.uploadSource = "decode";
  ++textureDecodes;
  if (roomDiagnostics && roomTraceSector == 7) {
    static unsigned loggedChamberDecodes = 0;
    if (loggedChamberDecodes < 16) {
      TraceRoom("SSPS2 CHAMBER DECODE: psm=%u %.110s", unsigned(material.texture.PSM),
                static_cast<const char*>(material.filename));
      ++loggedChamberDecodes;
    }
  }
  const auto fallbackStart = timeRoomTextures || ps2TraceSector33Entry ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
  CTFileStream source;
  source.Open_t(material.filename);
  const auto headerStart = timeRoomTextures ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
  if (timeRoomTextures) roomTextureTiming.openUs += TextureMicroseconds(fallbackStart);
  source.ExpectID_t("TVER");
  INDEX version;
  source >> version;
  if (version != 3 && version != 4) throw "room texture requires version 3 or 4";
  source.ExpectID_t("TDAT");
  CTextureDiskInfo info{};
  ReadTextureDiskInfo_t(source, version, info);
  if (info.firstMip < 0 || info.firstMip >= 24 || info.frameCount < 1
      || info.width <= 0 || info.height <= 0) {
    throw "invalid room texture dimensions or frame count";
  }
  const unsigned width = info.width >> info.firstMip;
  const unsigned height = info.height >> info.firstMip;
  if (!width || !height || width > 1024 || height > 1024
      || (width & (width - 1)) || (height & (height - 1))) {
    throw "unsupported room texture size";
  }
  source.ExpectID_t("FRMS");
  if (timeRoomTextures) roomTextureTiming.inputUs += TextureMicroseconds(headerStart);
  const bool alpha = (info.flags & TEX_ALPHACHANNEL) != 0;
  if (version == 3 && info.frameSize < static_cast<SLONG>(width * height * sizeof(UWORD))) {
    throw "truncated version 3 room texture frame";
  }

  auto& texture = material.texture;
  material.mexWidth = info.width;
  material.mexHeight = info.height;
  texture.Width = Min(width, MaxTextureSide);
  texture.Height = Min(height, MaxTextureSide);
  const bool quantizeColor = texture.PSM == GS_PSM_T8 && !material.shadeDetail;
  texture.Filter = GS_FILTER_LINEAR;
  static_assert(MaxTextureSide <= courtyard::QuantizeScratch::Side);

  // Allocate just the retained format. Retry smaller sizes with the CLUT
  // included, so conversion never requires a second contiguous EE block.
  const int decodeFormat = texture.PSM;
  const unsigned clutBytes = (material.shadeDetail || quantizeColor) ? gsKit_texture_size(16, 16, GS_PSM_CT32) : 0;
  const unsigned initialWidth = texture.Width;
  const unsigned initialHeight = texture.Height;
  unsigned bytes;
  while (true) {
    bytes = gsKit_texture_size(texture.Width, texture.Height, decodeFormat);
    material.pixels.reset(static_cast<u32*>(memalign(128, bytes + clutBytes)));
    if (material.pixels) break;
    if (texture.Width <= 8 && texture.Height <= 8) {
      const auto heap = mallinfo();
      TraceRoom("SSPS2 ROOM ALLOCATION: %s needs %u B; heap %u B used, %u B free, %u B top",
                static_cast<const char*>(material.filename), bytes + clutBytes,
                static_cast<unsigned>(heap.uordblks), static_cast<unsigned>(heap.fordblks),
                static_cast<unsigned>(heap.keepcost));
      throw "could not allocate decoded room texture";
    }
    // Preserve the authored UV scale while fitting a smaller image into a
    // fragmented EE heap. This also keeps alpha-tested surfaces drawable.
    texture.Width = Max(1u, texture.Width / 2);
    texture.Height = Max(1u, texture.Height / 2);
  }
  bool traceDownscale = texture.Width != initialWidth || texture.Height != initialHeight;
  if (traceDownscale && roomDiagnostics && !verboseRoomDiagnostics) {
    const auto key = material.filename.GetHash();
    auto* const end = tracedDownscales + tracedDownscaleCount;
    traceDownscale = tracedDownscaleCount < sizeof(tracedDownscales) / sizeof(tracedDownscales[0])
        && std::find(tracedDownscales, end, key) == end;
    if (traceDownscale) tracedDownscales[tracedDownscaleCount++] = key;
  }
  if (traceDownscale) {
    const auto heap = mallinfo();
    HeapSample("texture-fail",roomTraceSector,false);
    TraceRoom("SSPS2 ROOM ALLOCATION: %.105s reduced %ux%u to %ux%u reason=ee_alloc_fail heap_free=%u heap_top=%u",
              static_cast<const char*>(material.filename), initialWidth, initialHeight,
              static_cast<unsigned>(texture.Width), static_cast<unsigned>(texture.Height),
              static_cast<unsigned>(heap.fordblks), static_cast<unsigned>(heap.keepcost));
  }
  const unsigned sourceBytes = gsKit_texture_size_ee(texture.Width, texture.Height, decodeFormat);
  if (sourceBytes < bytes) {
    // The GS allocation can be larger than its linear DMA payload.
    std::memset(reinterpret_cast<u8*>(material.pixels.get()) + sourceBytes, 0, bytes - sourceBytes);
  }
  material.pixelBytes = bytes + clutBytes;
  texture.Mem = material.pixels.get();
  if (material.shadeDetail) {
    texture.ClutPSM = GS_PSM_CT32;
    auto* palette = reinterpret_cast<u32*>(reinterpret_cast<u8*>(material.pixels.get()) + bytes);
    for (unsigned i = 0; i < 256; ++i) palette[courtyard::ClutSlot(i)] = std::min(i, 128u) << 24;
    texture.Clut = palette;
    if (firstDecode) TraceRoom("SSPS2 DETAIL: %s indexed alpha uses %u bytes",
                               static_cast<const char*>(material.filename), material.pixelBytes);
  }
  const unsigned stepX = width / texture.Width;
  const unsigned stepY = height / texture.Height;
  const unsigned sourcePixelBytes = version == 3 ? 2 : (alpha ? 4 : 3);
  ULONG rgba[1024];
  UWORD packed[1024];
  for (unsigned y = 0; y < texture.Height; ++y) {
    const auto rowStart = timeRoomTextures ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
    if (version == 4) {
      ReadTextureV4Pixels_t(source, rgba, width, alpha);
    } else {
      source.Read_t(packed, width * sizeof(UWORD));
    }
    if (timeRoomTextures) roomTextureTiming.inputUs += TextureMicroseconds(rowStart);
    for (unsigned x = 0; x < texture.Width; ++x) {
      const unsigned index = x * stepX;
      const ULONG pixel = version == 4 ? rgba[index] : DecodeTextureV3Pixel(packed[index], alpha);
      const unsigned destination = y * texture.Width + x;
      if (material.shadeDetail) {
        // GS ALPHA darkens the destination with a source-alpha mask.
        // The palette stores every opacity the GS can use.
        const int luma = (54 * (pixel & 0xffu) + 183 * ((pixel >> 8) & 0xffu)
                         + 19 * ((pixel >> 16) & 0xffu)) >> 8;
        reinterpret_cast<u8*>(material.pixels.get())[destination] = std::max(0, 128 - luma);
      } else if (preserveAlpha) {
        const ULONG opacity = alpha ? ((pixel >> 24) + 1u) / 2u : 0x80u;
        material.pixels.get()[destination] = (pixel & 0x00ffffffu) | (opacity << 24);
      } else {
        auto* const texels = quantizeColor ? scratch.input : reinterpret_cast<u16*>(material.pixels.get());
        texels[destination] = ((pixel >> 3) & 0x001f) | ((pixel >> 6) & 0x03e0)
                            | ((pixel >> 9) & 0x7c00) | 0x8000;
      }
    }
    if (stepY > 1 && y + 1 < texture.Height) {
      const auto seekStart = timeRoomTextures ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
      source.Seek_t((stepY - 1) * width * sourcePixelBytes, CTStream::SD_CUR);
      if (timeRoomTextures) roomTextureTiming.inputUs += TextureMicroseconds(seekStart);
    }
  }
  if (quantizeColor) {
    texture.ClutPSM = GS_PSM_CT32;
    auto* const indices = reinterpret_cast<u8*>(material.pixels.get());
    auto* const palette = reinterpret_cast<u32*>(indices + bytes);
    std::memset(palette, 0, clutBytes);
    courtyard::Quantize(scratch, texture.Width * texture.Height, indices, palette);
    texture.Clut = palette;
    if (firstDecode) TraceRoom("COURTYARD CLUT: %s vram=%u direct=%u", static_cast<const char*>(material.filename),
              material.pixelBytes, gsKit_texture_size(texture.Width, texture.Height, GS_PSM_CT16));
  }
  if (timeRoomTextures) roomTextureTiming.fallbackUs += TextureMicroseconds(fallbackStart);
#ifdef SSPS2_CAPTURE_ROOM_TEXTURES
  if (firstDecode) ExportRoomTexture(material);
#endif
  if (firstDecode && (!roomDiagnostics || verboseRoomDiagnostics)) TraceRoom("SSPS2 ROOM: texture %s %ux%u", static_cast<const char*>(material.filename),
        static_cast<unsigned>(texture.Width), static_cast<unsigned>(texture.Height));
  if (ps2TraceSector33Entry) {
    TraceRoom("SSPS2 ENTRY DECODE: %u us %s", TextureMicroseconds(fallbackStart),
              static_cast<const char*>(material.filename));
  }
}

float ClipDistance(const CameraVertex& v, int plane, float nearClip,
                   float horizontalHalfTangent, float verticalHalfTangent)
{
  switch (plane) {
    case 0: return v.z - nearClip;
    case 1: return v.z * horizontalHalfTangent + v.x;
    case 2: return v.z * horizontalHalfTangent - v.x;
    case 3: return v.z * verticalHalfTangent + v.y;
    default: return v.z * verticalHalfTangent - v.y;
  }
}

CameraVertex Interpolate(const CameraVertex& a, const CameraVertex& b, float t)
{
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
          a.s + (b.s - a.s) * t, a.t + (b.t - a.t) * t};
}

int ClipTriangle(CameraVertex* vertices, float nearClip, float horizontalHalfTangent, float verticalHalfTangent,
                 const CameraPlane* aperture, int apertureCount)
{
  if (!apertureCount) {
    const auto inView = [&](const CameraVertex& v) {
      return v.z >= nearClip && std::fabs(v.x) <= v.z * horizontalHalfTangent
          && std::fabs(v.y) <= v.z * verticalHalfTangent;
    };
    if (inView(vertices[0]) && inView(vertices[1]) && inView(vertices[2])) return 3;
  }
  int count = 3;
  for (int plane = 0; plane < 5 + apertureCount; ++plane) {
    const auto distanceToPlane = [&](const CameraVertex& v) {
      if (plane < 5) return ClipDistance(v, plane, nearClip, horizontalHalfTangent, verticalHalfTangent);
      const auto& clip = aperture[plane - 5];
      return (FLOAT3D(v.x, v.y, v.z) % clip.normal) - clip.offset;
    };
    float distances[MaxClippedVertices];
    int inside = 0;
    for (int i = 0; i < count; ++i) {
      distances[i] = distanceToPlane(vertices[i]);
      inside += distances[i] >= 0;
    }
    if (inside == count) continue;
    if (inside == 0) return 0;

    CameraVertex output[MaxClippedVertices];
    int used = 0;
    CameraVertex last = vertices[count - 1];
    float previous = distances[count - 1];
    for (int i = 0; i < count; ++i) {
      const CameraVertex current = vertices[i];
      const float distance = distances[i];
      if ((distance >= 0) != (previous >= 0)) {
        output[used++] = Interpolate(last, current, previous / (previous - distance));
      }
      if (distance >= 0) output[used++] = current;
      last = current;
      previous = distance;
    }
    for (int i = 0; i < used; ++i) vertices[i] = output[i];
    count = used;
  }
  return count;
}

void AddPortals(CBrushSector& source, const RoomBrushTransform& transform,
                const std::vector<INDEX>& allowed,
                std::vector<RoomPortal>& portals)
{
  FOREACHINSTATICARRAY(source.bsc_abpoPolygons, CBrushPolygon, polygon) {
    if (!(polygon->bpo_ulFlags & BPOF_PORTAL) || !(polygon->bpo_ulFlags & BPOF_PASSABLE)) continue;
    const INDEX edges = polygon->bpo_abpePolygonEdges.Count();
    if (edges < 3 || edges > MaxPortalEdges) continue;
    RoomPortal portal{};
    portal.edges.reserve(edges);
    portal.from = source.bsc_iInWorld;
    portal.center = FLOAT3D(0, 0, 0);
    const FLOAT3D normal = DOUBLEtoFLOAT(polygon->bpo_pbplPlane->GetPreciseRelative());
    portal.inward = normal * transform.rotation;
    FOREACHINSTATICARRAY(polygon->bpo_abpePolygonEdges, CBrushPolygonEdge, edge) {
      CBrushVertex *a, *b;
      edge->GetVertices(a, b);
      const auto start = DOUBLEtoFLOAT(a->GetPreciseRelative()) * transform.rotation + transform.position;
      const auto end = DOUBLEtoFLOAT(b->GetPreciseRelative()) * transform.rotation + transform.position;
      portal.edges.push_back({start, end, FLOAT3D(0, 0, 0)});
      portal.center += start;
    }
    portal.center /= static_cast<float>(edges);
    if (source.bsc_bspBSPTree.TestSphere(FLOATtoDOUBLE(portal.center + portal.inward * 0.1f), 0.01) <= 0) {
      portal.inward = -portal.inward;
    }
    bool convex = true;
    for (auto& edge : portal.edges) {
      edge.inward = (portal.inward * (edge.end - edge.start)).SafeNormalize();
      if (((portal.center - edge.start) % edge.inward) < 0) edge.inward = -edge.inward;
      for (const auto& other : portal.edges) {
        if (((other.start - edge.start) % edge.inward) < -0.005f) convex = false;
      }
    }
    if (!convex) continue;
    FOREACHDSTOFSRC(polygon->bpo_rsOtherSideSectors, CBrushSector, bsc_rdOtherSidePortals, next)
      if (next == &source || next->bsc_pbmBrushMip != source.bsc_pbmBrushMip
          || (next->bsc_ulFlags & BSCF_HIDDEN) || !next->bsc_bspBSPTree.bt_pbnRoot
          || (!allowed.empty() && std::find(allowed.begin(), allowed.end(), next->bsc_iInWorld) == allowed.end())) {
        continue;
      }
      if (next->bsc_bspBSPTree.TestSphere(FLOATtoDOUBLE(portal.center - portal.inward * 0.1f), 0.01) <= 0) {
        continue;
      }
      portal.to = next->bsc_iInWorld;
      portals.push_back(portal);
    ENDFOR
  }
}

int PortalAperture(const RoomPortal& portal, const CameraTransform& camera, CameraPlane* planes)
{
  const auto center = portal.center - camera.eye;
  planes[0] = {camera.ToCamera(-portal.inward), center % -portal.inward};
  int count = 1;
  // At the seam the opening fills the view and its edge planes collapse to the portal plane.
  if (fabsf(planes[0].offset) < 0.005f) return count;
  for (const auto& edge : portal.edges) {
    auto normal = (edge.start - camera.eye) * (edge.end - camera.eye);
    if ((center % normal) < 0) normal = -normal;
    planes[count++] = {camera.ToCamera(normal), 0};
  }
  return count;
}

bool PortalMightBeVisible(const RoomPortal& portal, const CameraTransform& camera,
                          float horizontal, float vertical,
                          const CameraPlane* parent, int parentCount)
{
  // Near a seam the eye can be inside the opening before the active sector changes.
  if (fabsf((portal.center - camera.eye) % portal.inward) < 0.12f) return true;
  FLOAT3D corners[MaxPortalEdges];
  unsigned outside = (1u << 5) - 1u;
  for (std::size_t i = 0; i < portal.edges.size(); ++i) {
    const auto corner = camera.ToCamera(portal.edges[i].start - camera.eye);
    corners[i] = corner;
    unsigned mask = 0;
    const CameraVertex vertex{corner(1), corner(2), corner(3), 0, 0};
    for (int plane = 0; plane < 5; ++plane) {
      if (ClipDistance(vertex, plane, 0, horizontal, vertical) < 0) mask |= 1u << plane;
    }
    outside &= mask;
  }
  if (outside != 0) return false;

  for (int plane = 0; plane < parentCount; ++plane) {
    const auto& clip = parent[plane];
    if (std::all_of(corners, corners + portal.edges.size(), [&](const FLOAT3D& corner) {
      return (corner % clip.normal) - clip.offset < -0.0001f;
    })) return false;
  }
  return true;
}

// Returns the whole number of texture repeats to subtract from one polygon so
// its coordinates start in [0, 1). REPEAT wrap makes the shift invisible. The
// GS keeps only part of the S and T mantissa, so large repeat counts lose the
// fractional precision it samples with. PCSX2 computes these in full floats.
struct UvMode {
  unsigned texelCap;  // largest |coordinate| in texels; 0 leaves triangles whole
  bool recenter;
  bool centered;      // shift toward the middle so coordinates can go negative
  const char* label;
};

// Hardware A/B sweep, cycled with the D-pad. Mode 0 is the default. Sony
// documents a GS texel range of about +/-2047 for STQ coordinates, so 1920
// stays inside it. Smaller caps split far more triangles: 512 raises the
// courtyard from about 750 to 10,000 triangles on the EE path.
constexpr UvMode UvModes[] = {
  // +-1920 is the default: clean on a real PS2 and the fewest extra triangles.
  {1920, true, true, "UV +-1920"},
  {1920, true, false, "UV 1920"},
  {1024, true, false, "UV 1024"},
  {512, true, false, "UV 512"},
  {0, true, false, "UV WHOLE+SHIFT"},
  {0, false, false, "UV ORIGINAL"},
};
constexpr int UvModeCount = sizeof(UvModes) / sizeof(UvModes[0]);
int uvMode = 0;
#if defined(SSPS2_RAMP_LIBRW)
constexpr UvMode librwRampMode{1024, true, false, "LIBRW UV 1024"};
#endif

template <typename Vertex>
void RecenterRepeats(Vertex* vertices, int count, float width, float height, const UvMode& mode, unsigned clamp = 0)
{
  if (!mode.recenter || clamp == (BPTF_CLAMPU | BPTF_CLAMPV)) return;
  float minS = vertices[0].s, minT = vertices[0].t, maxS = minS, maxT = minT;
  for (int i = 1; i < count; ++i) {
    minS = std::min(minS, vertices[i].s);
    minT = std::min(minT, vertices[i].t);
    maxS = std::max(maxS, vertices[i].s);
    maxT = std::max(maxT, vertices[i].t);
  }
  const float shiftS = mode.centered ? floorf((minS + maxS) * 0.5f / width + 0.5f) * width
                                     : floorf(minS / width) * width;
  const float shiftT = mode.centered ? floorf((minT + maxT) * 0.5f / height + 0.5f) * height
                                     : floorf(minT / height) * height;
  for (int i = 0; i < count; ++i) {
    if (!(clamp & BPTF_CLAMPU)) vertices[i].s -= shiftS;
    if (!(clamp & BPTF_CLAMPV)) vertices[i].t -= shiftT;
  }
}

bool roomUsedVu1Projection = false;

bool IsCourtyardRampFloor(const DrawSurface& surface)
{
  return !surface.alphaTest &&
      stricmp(surface.material->filename, "Textures/Levels/Hatshepsut/Floor1.tex") == 0;
}

// Largest edge span, in repeats, that keeps a recentered piece under the
// mode's texel cap. Recentering leaves up to one repeat of offset.
// Edge spans bound the triangle's extent, since a triangle's range in s or t
// is the largest difference between two of its corners.
float MaxRepeatsFor(const GSTEXTURE& texture, const UvMode& mode)
{
  if (!mode.texelCap) return 0.0f;
  const unsigned side = std::max(texture.Width, texture.Height);
  // A centered piece reaches half its span plus half a repeat on each side.
  const float reach = static_cast<float>(mode.texelCap) / side;
  return std::max(1.0f, mode.centered ? 2.0f * reach - 1.0f : reach - 1.0f);
}

constexpr int MaxSubdivisionDepth = 10;

RoomVertex Interpolate(const RoomVertex& a, const RoomVertex& b, float t)
{
  return {a.point + (b.point - a.point) * t, a.s + (b.s - a.s) * t, a.t + (b.t - a.t) * t};
}

// Splits a triangle along its longest edge in texture repeats
// until no edge spans more than maxRepeats. The GS interpolates S,
// T and Q with less precision than PCSX2. A long polygon that covers dozens of
// repeats then samples the wrong texels toward its far end. Camera-space
// midpoints are exact because position and mapping are both affine.
template <typename Vertex, typename Emit>
void SubdivideByRepeats(const Vertex* corners, float width, float height, float maxRepeats,
                        Emit& emit)
{
  struct Pending { Vertex v[3]; int depth; };
  Pending stack[MaxSubdivisionDepth + 2];
  int top = 0;
  stack[top++] = {{corners[0], corners[1], corners[2]}, 0};
  while (top) {
    Pending item = stack[--top];
    int longest = -1;
    float span = maxRepeats;
    if (maxRepeats > 0.0f && item.depth < MaxSubdivisionDepth) {
      for (int edge = 0; edge < 3; ++edge) {
        const auto& a = item.v[edge];
        const auto& b = item.v[(edge + 1) % 3];
        const float edgeSpan = std::max(fabsf(a.s - b.s) / width, fabsf(a.t - b.t) / height);
        if (edgeSpan > span) {
          span = edgeSpan;
          longest = edge;
        }
      }
    }
    if (longest < 0) {
      emit(item.v);
      continue;
    }
    const int next = (longest + 1) % 3;
    const int opposite = (longest + 2) % 3;
    const auto middle = Interpolate(item.v[longest], item.v[next], 0.5f);
    stack[top++] = {{item.v[longest], middle, item.v[opposite]}, item.depth + 1};
    stack[top++] = {{middle, item.v[next], item.v[opposite]}, item.depth + 1};
  }
}

void TraceRampRepeats(const DrawSurface& surface)
{
  static bool traced = false;
  if (traced || surface.mesh.empty()) return;
  traced = true;
  const auto& material = *surface.material;
  float minS = 1e30f, maxS = -1e30f, minT = 1e30f, maxT = -1e30f;
  for (const auto& vertex : surface.mesh) {
    minS = std::min(minS, vertex.s / material.mexWidth);
    maxS = std::max(maxS, vertex.s / material.mexWidth);
    minT = std::min(minT, vertex.t / material.mexHeight);
    maxT = std::max(maxT, vertex.t / material.mexHeight);
  }
  // Repeats are printed in thousandths to avoid relying on float printf.
  TraceRoom("SSPS2 RAMP UV: %ux%u mex=%dx%d s=[%d,%d] t=[%d,%d] milli-repeats, %u vertices, recenter=%d",
            static_cast<unsigned>(material.texture.Width), static_cast<unsigned>(material.texture.Height),
            static_cast<int>(material.mexWidth), static_cast<int>(material.mexHeight),
            static_cast<int>(minS * 1000), static_cast<int>(maxS * 1000),
            static_cast<int>(minT * 1000), static_cast<int>(maxT * 1000),
            static_cast<unsigned>(surface.mesh.size()),
            UvModes[uvMode].recenter ? 1 : 0);
}

bool UsesTexture(const std::vector<RoomMesh>& meshes, const RoomTexture* material)
{
  for (const auto& mesh : meshes) {
    for (const auto& surface : mesh.surfaces) {
      if (surface.material == material) return true;
    }
  }
  return false;
}

} // namespace

void BeginRoomFrame(INDEX sector, bool sampleLighting, bool unlitTemple)
{
  templeFloor = unlitTemple;
  roomUsedVu1Projection = false;
  if (sector != roomTraceSector) {
    tracedReuploadCount = 0;
    tracedDownscaleCount = 0;
  }
  roomTraceSector = sector;
  ++roomFrame;
  HeapContext(roomFrame,long(sector));
  GuardFrame(roomFrame,long(sector));
  traceRoomLighting = sampleLighting;
  if (traceRoomLighting) roomLighting = {};
}

void TraceRoomLighting(COLOR ambient, bool effectsLite, unsigned flareSources)
{
  TraceRoom("SSPS2 LIGHT STATE: rf=%u sector=%ld fx=%s authored_ambient=%08x batches=%u static_tint=%u shade_layers=%u shadow_blend=%u dark_modulation=%u lmap_tex=0 flare_sources=%u floor=%u",
            roomFrame, static_cast<long>(roomTraceSector), effectsLite ? "LITE" : "FULL",
            static_cast<unsigned>(ambient), roomLighting.batches, roomLighting.staticTint,
            roomLighting.shadeLayer, roomLighting.shadowBlend, roomLighting.dark, flareSources, templeFloor ? 64u : 0u);
}

void TraceSkippedTexture(const char* name, const char* reason)
{
  if (!roomDiagnostics || FindSkippedTexture(name)) return;
  auto& entry = skippedTextures[nextSkippedTexture++ % (sizeof(skippedTextures) / sizeof(skippedTextures[0]))];
  std::snprintf(entry.name, sizeof(entry.name), "%s", name);
  entry.frame = roomFrame;
  entry.sector = roomTraceSector;
  TraceRoom("SSPS2 TEX POP: rf=%u sector=%ld event=draw_skipped reason=%s %.110s",
            roomFrame, static_cast<long>(roomTraceSector), reason, name);
}

void EnableRoomDiagnostics(bool verbose)
{
  roomDiagnostics = true;
  verboseRoomDiagnostics = verbose;
}

bool RoomDiagnosticsVerbose()
{
  return verboseRoomDiagnostics;
}

bool RoomDiagnosticsEnabled()
{
  return roomDiagnostics;
}

bool ReclaimPackedRoomStaging()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  return activePack && activePack->ReclaimStaging();
#else
  return false;
#endif
}

void TrimPackedRoomZone()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  if (activePack) activePack->TrimBeforeTemple();
#endif
}

void ReservePackedRoomZone()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  GetRoomTexturePack().ReserveZone();
#endif
}

bool PS2ZoneIdle(bool wait)
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  return GetRoomTexturePack().Idle(wait);
#else
  return true;
#endif
}

bool StartAsyncPackedRoomZone()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  return GetRoomTexturePack().StartAsyncZone();
#else
  return false;
#endif
}

void PollAsyncPackedRoomZone()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  GetRoomTexturePack().PollAsyncZone();
#endif
}

unsigned ReadyPackedRoomZoneBytes()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  return GetRoomTexturePack().ReadyBytes();
#else
  return 0;
#endif
}

unsigned PrefetchPackedRoomZone()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  return GetRoomTexturePack().WarmZone();
#else
  return 0;
#endif
}

void ClearPackedRoomPrefetch()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  GetRoomTexturePack().ClearWarm();
#endif
}

void ServiceSector33Prewarm()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  GetRoomTexturePack().PrewarmApproach();
#endif
}

void ClearSector33Prewarm()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  GetRoomTexturePack().ClearApproach();
#endif
}

void CapturePoolTextureRequests(bool capture)
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  GetRoomTexturePack().capturePool = capture;
#endif
}

void TracePoolTextureRequests()
{
#ifdef SSPS2_USE_ROOM_TEXTURE_PACK
  auto& pack = GetRoomTexturePack();
  pack.TracePoolRequests();
  TraceRoom("SSPS2 POOL ZONE HITS: %u", pack.poolHits);
#endif
}

void BeginRoomTextureTiming(bool sample)
{
  timeRoomTextures = sample;
  roomTextureTiming = {};
}

RoomTextureTiming GetRoomTextureTiming()
{
  return roomTextureTiming;
}

unsigned RoomTextureDecodes()
{
  return textureDecodes;
}

unsigned RoomTexturePackReads()
{
  return texturePackReads;
}

bool RoomUsedVu1Projection()
{
  return roomUsedVu1Projection;
}

std::size_t CacheCourtyardRamp(std::vector<DrawSurface>& surfaces, std::size_t bytesAvailable)
{
#if defined(SSPS2_RAMP_LIBRW)
  const auto& mode = librwRampMode;
#else
  const auto& mode = UvModes[0];
#endif
  std::size_t cachedBytes = 0;
  for (auto& surface : surfaces) {
    if (!IsCourtyardRampFloor(surface) || surface.mesh.empty() || !surface.centeredMesh.empty()) continue;
    auto& material = *surface.material;
    if (!material.texture.Width) DecodeTexture(material, false);
    const auto width = material.mexWidth;
    const auto height = material.mexHeight;
    const float maxRepeats = MaxRepeatsFor(material.texture, mode);
    const float texelsPerS = material.texture.Width / width;
    const float texelsPerT = material.texture.Height / height;
    std::vector<RoomVertex> baked;
    bool fits = true;
    const auto emit = [&](RoomVertex* corners) {
      if (!fits) return;
      RecenterRepeats(corners, 3, width, height, mode);
      for (int i = 0; i < 3; ++i) {
        if (fabsf(corners[i].s) * texelsPerS > mode.texelCap
            || fabsf(corners[i].t) * texelsPerT > mode.texelCap) {
          fits = false;
          return;
        }
      }
      if (baked.size() + 3 > (bytesAvailable - cachedBytes) / sizeof(RoomVertex)) {
        fits = false;
        return;
      }
      baked.insert(baked.end(), corners, corners + 3);
    };
    for (std::size_t i = 0; fits && i < surface.mesh.size(); i += 3) {
      SubdivideByRepeats(surface.mesh.data() + i, width, height, maxRepeats, emit);
    }
    const auto bytes = baked.capacity() * sizeof(RoomVertex);
    if (!fits || bytes > bytesAvailable - cachedBytes) continue;
    if (baked.empty()) continue;
    static bool traced = false;
    if (!traced) {
      TraceRoom("SSPS2 RAMP CACHE: %u -> %u triangles, bounded to %u texels (%s)",
                static_cast<unsigned>(surface.mesh.size() / 3),
                static_cast<unsigned>(baked.size() / 3), mode.texelCap, mode.centered ? "centered" : "nonnegative");
      traced = true;
    }
    surface.centeredMesh = std::move(baked);
    cachedBytes += bytes;
  }
  return cachedBytes;
}

void CycleUvMode(int direction)
{
  uvMode = (uvMode + direction + UvModeCount) % UvModeCount;
  TraceRoom("SSPS2 UV MODE: %s", UvModes[uvMode].label);
}

const char* UvModeLabel()
{
  return UvModes[uvMode].label;
}

namespace {
// Only the game thread appends. A submitted buffer stays immutable until
// the kernel reports the writer dormant, including on the failure path.
constexpr std::size_t TraceLogBytes = 16 * 1024;
alignas(64) char buffers[2][TraceLogBytes];
alignas(64) unsigned char writerStack[8192];
char* traceLog = buffers[0];
std::size_t traceLogUsed = 0;
bool traceLogDirty = false;
const char* traceLogPath = nullptr;
TraceLogWriter usbTraceWriter = nullptr;
unsigned droppedUsbBytes = 0, droppedLines = 0, busySaves = 0;
int writerId = -1;
bool pending = false;
const char* retryReason = nullptr;
struct Batch {
  TraceLogWriter write;
  const char* data;
  std::size_t size;
  const char* reason;
  unsigned frame;
  long sector;
  unsigned mainUs;
  unsigned ioUs;
  bool ok;
} batch{};

unsigned ElapsedUs(u64 start)
{
  u32 sec, us;
  TimerBusClock2USec(GetTimerSystemTime() - start, &sec, &us);
  return sec * 1000000u + us;
}

void WriteBatch()
{
  const auto start = GetTimerSystemTime();
  batch.ok = batch.write(batch.data, batch.size);
  batch.ioUs = ElapsedUs(start);
}

void UsbWorker(void*)
{
  WriteBatch();
  ExitThread();
}

void AppendTraceLog(const char* line)
{
  const std::size_t length = std::min(std::strlen(line), TraceLogBytes / 4);
  if (traceLogUsed + length + 1 > TraceLogBytes) {
    const void* newline = std::memchr(traceLog + traceLogUsed / 2, '\n', traceLogUsed - traceLogUsed / 2);
    const auto keep = newline ? static_cast<const char*>(newline) + 1 : traceLog + traceLogUsed;
    const auto dropped = static_cast<std::size_t>(keep - traceLog);
    droppedUsbBytes += dropped;
    droppedLines += std::count(traceLog, traceLog + dropped, '\n');
    traceLogUsed -= dropped;
    std::memmove(traceLog, keep, traceLogUsed);
  }
  std::memcpy(traceLog + traceLogUsed, line, length);
  traceLogUsed += length;
  traceLog[traceLogUsed++] = '\n';
  traceLogDirty = true;
}
} // namespace

void TraceRoom(const char* format, ...)
{
  char line[256];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  sio_puts(line);
  AppendTraceLog(line);
}

void SetTraceLogFile(const char* path)
{
  traceLogPath = path;
}

void SetUsbTraceLogWriter(TraceLogWriter writer)
{
  usbTraceWriter = writer;
}

unsigned TakeSuppressedTextureReuploads()
{
  const unsigned count = suppressedTextureReuploads;
  suppressedTextureReuploads = 0;
  return count;
}

unsigned TakeTextureRecoveries()
{
  const unsigned count = textureRecoveries;
  textureRecoveries = 0;
  return count;
}

void TraceExitStage(const char* stage)
{
  if (!roomDiagnostics) return;
  TraceRoom("SSPS2 EXIT: stage=%s", stage);
}

bool EnableAsyncTrace()
{
  if (!usbTraceWriter) return false;
  ee_thread_t th{};
  th.func = reinterpret_cast<void*>(UsbWorker);
  th.stack = writerStack;
  th.stack_size = sizeof(writerStack);
  th.gp_reg = &_gp;
  th.initial_priority = 96;
  writerId = CreateThread(&th);
  return writerId >= 0;
}

namespace {
bool SaveCard()
{
  if (!traceLogPath) return false;
  FILE* file = std::fopen(traceLogPath, "wb");
  if (!file) {
    sio_puts("SSPS2 LOG: cannot open card snapshot");
    return false;
  }
  // Preserve the failed batch before any lines collected during its write.
  const bool saved = (!batch.size || std::fwrite(batch.data, 1, batch.size, file) == batch.size)
                  && std::fwrite(traceLog, 1, traceLogUsed, file) == traceLogUsed;
  traceLogDirty = std::fclose(file) != 0 || !saved;
  if (traceLogDirty) sio_puts("SSPS2 LOG: memory card write failed");
  return !traceLogDirty;
}

bool FinishBatch(bool async)
{
  if (!batch.ok) {
    usbTraceWriter = nullptr;
    retryReason = nullptr;
    TraceRoom("SSPS2 LOG: USB write failed, saving both buffers to card");
    return SaveCard();
  }
  const auto bytes = static_cast<unsigned>(batch.size);
  batch.size = 0;
  if (batch.reason) {
    TraceRoom("SSPS2 USB WRITE: mode=%s rf=%u sector=%ld bytes=%u main_us=%u io_us=%u dropped_bytes=%u dropped_lines=%u busy=%u reason=%s",
              async ? "async" : "sync", batch.frame, batch.sector, bytes,
              batch.mainUs, batch.ioUs, droppedUsbBytes, droppedLines, busySaves, batch.reason);
  }
  return true;
}

bool CollectWriter()
{
  if (!pending) return true;
  ee_thread_status_t status{};
  if (ReferThreadStatus(writerId, &status) < 0 || status.status != THS_DORMANT) return false;
  pending = false;
  FinishBatch(true);
  return true;
}
} // namespace

void TraceLogSummary()
{
  TraceRoom("SSPS2 LOGGER END: dropped_bytes=%u dropped_lines=%u busy=%u pending=%u",
            droppedUsbBytes, droppedLines, busySaves, pending ? 1u : 0u);
}

void PreserveRun(const char* reason)
{
  if (!RoomDiagnosticsEnabled() || !usbTraceWriter) return;
  while (!CollectWriter()) usleep(1000);
  retryReason=nullptr;
  TraceRoom("SSPS2 RUN SAVE: %s frame=%u sector=%ld",reason,roomFrame,long(roomTraceSector));
  if (usbTraceWriter) {
    FlushTraceLog("boundary");
    while (!CollectWriter()) usleep(1000);
  }
}
bool PS2UsbPending() { return pending; }
void ServiceTraceLog()
{
  if (!CollectWriter() || !usbTraceWriter) return;
  const auto reason = retryReason;
  retryReason = nullptr;
  if (reason || traceLogUsed >= TraceLogBytes - 2048) FlushTraceLog(reason ? reason : "capacity");
}

bool FlushTraceLog(const char* reason)
{
  if (!reason && writerId >= 0) {
    // Exit and caught errors wait for this specific invocation. Never
    // recycle a live stack or rely on an old completion semaphore.
    while (!CollectWriter()) usleep(1000);
    DeleteThread(writerId);
    writerId = -1;
    TraceRoom("SSPS2 USB: worker drained");
  }
  if (!traceLogDirty) return true;
  if (!usbTraceWriter) return SaveCard();
  if (pending) {
    ++busySaves;
    retryReason = reason;
    return false;
  }
  const auto start = GetTimerSystemTime();
  batch = {usbTraceWriter, traceLog, traceLogUsed, reason,
           static_cast<unsigned>(roomFrame), static_cast<long>(roomTraceSector), 0, 0, false};
  traceLog = traceLog == buffers[0] ? buffers[1] : buffers[0];
  traceLogUsed = 0;
  traceLogDirty = false;
  if (reason && writerId >= 0) {
    if (StartThread(writerId, nullptr) >= 0) {
      pending = true;
      batch.mainUs = ElapsedUs(start);
      return true;
    }
    DeleteThread(writerId);
    writerId = -1;
    TraceRoom("SSPS2 USB: worker start failed, switching to sync");
  }
  WriteBatch();
  batch.mainUs = ElapsedUs(start);
  return FinishBatch(false);
}

namespace {
RoomVideoMode roomVideoMode = RoomVideoMode::Standard;
}

void SetRoomVideoMode(RoomVideoMode mode)
{
  roomVideoMode = mode;
}

RoomGraphics InitRoomGraphics(int oneshotBytes, int persistentBytes)
{
  GSGLOBAL* const gs = gsKit_init_global_custom(oneshotBytes, persistentBytes);
  if (!gs) throw "could not allocate GS state";
  RoomGraphics context(gs, gsKit_deinit_global);
  if (roomVideoMode == RoomVideoMode::HalfResolution) {
    gs->Width /= 2;
    gs->Height /= 2;
  } else if (roomVideoMode == RoomVideoMode::Progressive480) {
    gs->Mode = GS_MODE_DTV_480P;
    gs->Interlace = GS_NONINTERLACED;
    gs->Field = GS_FRAME;
    gs->Width = 640;
    gs->Height = 448;
  }
  TraceRoom("SSPS2 VIDEO: %ux%u framebuffer, %s output",
            static_cast<unsigned>(gs->Width), static_cast<unsigned>(gs->Height),
            gs->Mode == GS_MODE_DTV_480P ? "480p" : gs->Mode == GS_MODE_PAL ? "576i" : "480i");
  gs->PSM = GS_PSM_CT16;
  gs->PSMZ = GS_PSMZ_16;
  gs->ZBuffering = GS_SETTING_ON;
  gs->PrimAlphaEnable = GS_SETTING_OFF;
  dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
              D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
  dmaKit_chan_init(DMA_CHANNEL_GIF);
  gsKit_init_screen(gs);
  if (roomVideoMode == RoomVideoMode::HalfResolution) {
    // Match the standard display width. gsKit's integer magnification would
    // otherwise make the half-width framebuffer fill more of the TV raster.
    const int standardWidth = gs->Width * 2;
    const int displayWidth = gs->DW / standardWidth * standardWidth;
    gs->StartX += (gs->DW - displayWidth) / 2;
    gs->DW = displayWidth;
    gs->MagH = displayWidth / gs->Width - 1;
    gsKit_set_display_offset(gs, 0, 0);
  }
  gsKit_mode_switch(gs, GS_ONESHOT);
  gsKit_set_test(gs, GS_ATEST_OFF);
  gsKit_set_test(gs, GS_ZTEST_ON);
  gsKit_set_clamp(gs, GS_CMODE_REPEAT);
#ifdef SSPS2_VU1_BUFFER_TEST
  courtyard_librw::ReservePressureTexture(gs);
#endif
  // Align the free pool once. Do not realign individual live gsKit blocks.
  gs->CurrentPointer = (gs->CurrentPointer + 8191u) & ~8191u;
  gs->PrimFogEnable = GS_SETTING_OFF;
  gsKit_TexManager_init(gs);
  gsKit_TexManager_setmode(gs, ETM_INLINE);
  return context;
}

CameraTransform MakeRoomCamera(GSGLOBAL* gs, const FLOAT3D& eye, float heading, float pitch)
{
  const float yaw = heading * DegreesToRadians;
  pitch *= DegreesToRadians;
  return {eye,
          {cosf(yaw), 0, sinf(yaw)},
          {-sinf(yaw) * sinf(pitch), cosf(pitch), cosf(yaw) * sinf(pitch)},
          {sinf(yaw) * cosf(pitch), sinf(pitch), -cosf(yaw) * cosf(pitch)},
          (gs->Width * 0.5f) / HorizontalHalfTangent};
}

namespace {

RoomTexture* FindRoomTexture(const CTFileName& name,
                             std::vector<std::unique_ptr<RoomTexture>>& materials, bool preserveAlpha,
                             bool shadeDetail = false)
{
#if defined(SSPS2_COURTYARD_DIRECT16)
  const auto format = shadeDetail ? GS_PSM_T8 : preserveAlpha ? GS_PSM_CT32 : GS_PSM_CT16;
  if (stricmp(name, "Textures/Levels/Hatshepsut/Floor1.tex") == 0) {
    TraceRoom("SSPS2 TEXTURE DIAGNOSTIC: ramp uses direct 16-bit color");
  }
#else
  const bool cutout = preserveAlpha && IndexedCutout(name);
  const auto format = shadeDetail || cutout ? GS_PSM_T8 : preserveAlpha ? GS_PSM_CT32 :
      (courtyard::UsesPalette(name) ? GS_PSM_T8 : GS_PSM_CT16);
#endif
  const auto existing = std::find_if(materials.begin(), materials.end(),
      [&](const std::unique_ptr<RoomTexture>& m) {
        return m->filename == name && m->shadeDetail == shadeDetail
            && (m->texture.PSM == format || (preserveAlpha && m->texture.PSM == GS_PSM_CT32));
      });
  if (existing != materials.end()) return existing->get();
  auto material = std::make_unique<RoomTexture>();
  material->filename = name;
  material->texture.PSM = format;
  material->shadeDetail = shadeDetail;
  materials.push_back(std::move(material));
  return materials.back().get();
}

} // namespace

RoomTexture* FindOrDecodeTexture(const CTFileName& name,
                                 std::vector<std::unique_ptr<RoomTexture>>& materials,
                                 bool preserveAlpha)
{
  auto* material = FindRoomTexture(name, materials, preserveAlpha);
  if (!material->HasPixels() && !material->texture.Vram) DecodeTexture(*material, preserveAlpha);
  return material;
}

RoomTexture* FindRoomFireTexture(CTextureData& source, RoomScene& scene)
{
  return FindRoomTexture(source.GetName(), scene.materials, true);
}

bool UpdateRoomFireTexture(RoomTexture& material, CTextureData& source)
{
  const auto tick = _pTimer->CurrentTick();
  if (material.pixels && material.effectTick == tick) return true;

  GuardStage("fire-refresh",8);
#if defined(SSPS2_GPU_GUARD) && defined(SSPS2_RAMP_LIBRW)
  if (ps2RoomVu1 && !courtyard_xgkick::WaitIdle()) GuardStop("FIRE_PATH1");
#endif
  auto& texture = material.texture;
  if (!texture.Width) {
    texture.Width = source.GetPixWidth();
    texture.Height = source.GetPixHeight();
    texture.Filter = GS_FILTER_LINEAR;
    material.mexWidth = source.GetWidth();
    material.mexHeight = source.GetHeight();
    material.pixelBytes = gsKit_texture_size(texture.Width, texture.Height, texture.PSM);
    TraceRoom("SSPS2 FIRE: animated %s at %ux%u",
              static_cast<const char*>(source.GetName()), texture.Width, texture.Height);
  }
  const auto skip = [&](const char* stage, unsigned bytes) {
    if (!material.fireFailureLogged) {
      const auto heap = mallinfo();
      TraceRoom("SSPS2 FIRE: skipped %s bytes=%u free=%u top=%u %.96s", stage, bytes,
                heap.fordblks, heap.keepcost, static_cast<const char*>(source.GetName()));
      material.fireFailureLogged = true;
    }
    return false;
  };
  if (!material.pixels) {
    material.pixels = fire_pixels::Acquire(material.pixelBytes, [](unsigned bytes) {
      return static_cast<u32*>(memalign(128, bytes));
    }, ReclaimPackedRoomStaging);
    if (!material.pixels) return skip("upload", material.pixelBytes);
    std::memset(material.pixels.get(), 0, material.pixelBytes);
    texture.Mem = material.pixels.get();
    if (roomDiagnostics && material.effectTick < 0) {
      TraceRoom("SSPS2 FIRE: upload=%s bytes=%u",
                material.pixels.get_deleter() == fire_pixels::Release ? "slot" : "heap",
                material.pixelBytes);
    }
  } else {
    dmaKit_wait_fast();
  }

  auto& effect = *source.td_ptegEffect;
  if (!source.td_pulFrames) {
    // FreeMemory uses free on PS2. Avoid fatal AllocMemory for optional FX.
    const unsigned bytes = texture.Width * texture.Height * sizeof(ULONG);
    ULONG* frame;
    do {
      frame = static_cast<ULONG*>(malloc(bytes));
    } while (!frame && ReclaimPackedRoomStaging());
    if (!frame) {
      material.pixels.reset();
      texture.Mem = nullptr;
      return skip("frame", bytes);
    }
    source.td_slFrameSize = bytes;
    source.td_pulFrames = frame;
  }
  if (effect.teg_updTexture.LastUpdateTime() != tick) {
    effect.Animate();
    effect.Render(source.td_iFirstMipLevel, texture.Width, texture.Height);
  }
  const bool alpha = (source.td_ptdBaseTexture->td_ulFlags & TEX_ALPHACHANNEL) != 0;
  for (unsigned i = 0; i < texture.Width * texture.Height; ++i) {
    const ULONG pixel = source.td_pulFrames[i];
    const ULONG opacity = alpha ? ((pixel >> 24) + 1u) / 2u : 0x80u;
    material.pixels.get()[i] = (pixel & 0x00ffffffu) | (opacity << 24);
  }
  material.uploadSource = "effect";
  material.effectTick = tick;
  material.effectUploadPending = true;
  GuardStage("fire-ready",16);
  return true;
}

std::vector<DrawSurface> LoadSurfaces(CBrushSector& room, const RoomBrushTransform& transform,
                                      std::vector<std::unique_ptr<RoomTexture>>& materials,
                                      RoomTextureName textureName, bool deferTextures,
                                      BrushLayers layers)
{
  std::vector<DrawSurface> surfaces;
  auto* owner = room.bsc_pbmBrushMip->bm_pbrBrush->br_penEntity;
  const auto* world = owner ? owner->GetWorld() : nullptr;
  const bool background = layers == BrushLayers::Background;
  const unsigned layerCount = world && layers != BrushLayers::Base ? 3 : 1;
  // Reuse a bounded plan on the single EE room-loading thread. Group
  // counts by surface index, since growing surfaces invalidates pointers.
  // Flush in order on overflow. No limit on room size or layer count.
  struct Job { CBrushPolygon* polygon; unsigned target, layer; };
  static Job jobs[256];
  static unsigned counts[256];
  unsigned used = 0, batches = 0, base = 0;
  auto flush = [&]() {
    if (!used) return;
    ++batches;
    for (unsigned i=0; i<used; ++i) {
      const auto& job = jobs[i];
      auto* polygon = job.polygon;
      auto* surface = &surfaces[job.target];
      auto& count = counts[job.target - base];
      if (count) {
        surface->mesh.reserve(surface->mesh.size() + count);
        count = 0;
      }
      const unsigned layerIndex = job.layer;
      const auto& layer = polygon->bpo_abptTextures[layerIndex];
      const auto& style = surface->style;
      CMappingVectors basis;
      basis.FromPlane_DOUBLE(polygon->bpo_pbplPlane->GetPreciseRelative());
      CMappingVectors mapped;
      const bool engineMapping = background || layerIndex || style.clamp;
      if (engineMapping) layer.GetMapping().MakeMappingVectors(basis, mapped);
      for (INDEX element = 0; element + 2 < polygon->bpo_aiTriangleElements.Count(); element += 3) {
        for (int i = 0; i < 3; ++i) {
          const INDEX index = polygon->bpo_aiTriangleElements[element + i];
          const FLOAT3D point = DOUBLEtoFLOAT(polygon->bpo_apbvxTriangleVertices[index]->GetPreciseRelative());
          float s, t;
          if (engineMapping) {
            const FLOAT3D offset = point - mapped.mv_vO;
            s = (offset % mapped.mv_vU) * 1024.0f;
            t = (offset % mapped.mv_vV) * 1024.0f;
          } else {
            MEX2D uv;
            layer.GetMapping().GetTextureCoordinates(basis, point, uv);
            s = uv(1);
            t = uv(2);
          }
          surface->mesh.push_back({point * transform.rotation + transform.position, s, t});
        }
      }
    }
    used = 0;
  };
  for (unsigned layerIndex = 0; layerIndex < layerCount; ++layerIndex) {
    FOREACHINSTATICARRAY(room.bsc_abpoPolygons, CBrushPolygon, polygon) {
      const ULONG flags = polygon->bpo_ulFlags;
      const bool skyPortal = background && (flags & BPOF_TRANSLUCENT);
      if ((flags & BPOF_INVISIBLE) || ((flags & BPOF_PORTAL) && !skyPortal)
          || polygon->bpo_aiTriangleElements.Count() < 3) continue;
      const auto& layer = polygon->bpo_abptTextures[layerIndex];
      const auto* name = textureName(layer);
      if (!name) continue;
      const unsigned blend = world ? world->wo_atbTextureBlendings[layer.s.bpt_ubBlend].tb_ubBlendingType : 0;
      const bool shadeDetail = blend == STXF_BLEND_SHADE && layerIndex
        && stricmp(*name, "Textures/Levels/Hatshepsut/Rocks01.tex") == 0;
      const bool alpha = blend == STXF_BLEND_ALPHA || shadeDetail;
      if (layerIndex && !alpha && blend != STXF_BLEND_ADD) continue;
      const unsigned shadow = polygon->bpo_ulFlags & BPOF_FULLBRIGHT
          ? 0 : polygon->bpo_bppProperties.bpp_ubShadowBlend;
      BrushMaterialStyle style{world, layer.s.bpt_colColor, layerIndex, layer.s.bpt_ubBlend,
                                    layer.s.bpt_ubScroll, layer.s.bpt_ubFlags & 3u, shadow};
#ifdef SSPS2_ROOM_STATIC_SHADOWS
      if (!background && layers == BrushLayers::Layered && !layerIndex && world
          && world->wo_atbTextureBlendings[polygon->bpo_bppProperties.bpp_ubShadowBlend].tb_ubBlendingType
              == STXF_BLEND_SHADE) {
        COLOR shade;
        if (polygon->bpo_smShadowMap.SampleStaticLighting(shade)) {
          // Round the low-resolution shade to limit material splits.
          style.staticShade = (shade & 0xf8f8f800u) | CT_OPAQUE;
        }
      }
#endif
      RoomTexture* const material = FindRoomTexture(*name, materials, alpha, shadeDetail);
      if (!deferTextures && !material->HasPixels() && !material->texture.Vram) DecodeTexture(*material, alpha);
      auto surface = std::find_if(surfaces.begin(), surfaces.end(), [&](const DrawSurface& s) {
        return s.material == material && s.style == style;
      });
      if (surface == surfaces.end()) {
        surfaces.push_back({material, {}, {}});
        surface = surfaces.end() - 1;
        surface->style = style;
      }
      const unsigned target = unsigned(surface - surfaces.begin());
      if (used == 256 || target - base >= 256) flush();
      if (!used) base = target & ~255u;
      jobs[used++] = {&*polygon, target, layerIndex};
      counts[target-base] += (polygon->bpo_aiTriangleElements.Count() / 3) * 3;
    }
  }
  flush();
  if (roomDiagnostics && room.bsc_iInWorld == 7) {
    unsigned vertices=0, capacity=0;
    for (const auto& item : surfaces) {
      vertices += item.mesh.size();
      capacity += item.mesh.capacity();
    }
    TraceRoom("SSPS2 MESH PLAN: sector=7 batches=%u surfaces=%u vertices=%u spare_bytes=%u",
              batches,unsigned(surfaces.size()),vertices,unsigned((capacity-vertices)*sizeof(RoomVertex)));
  }
  return surfaces;
}

void EnsureRoomQueueSpace(GSGLOBAL* gs, std::size_t bytes)
{
  const auto* queue = gs->CurQueue;
  const auto end = reinterpret_cast<std::uintptr_t>(queue->pool_max[queue->dbuf]);
  const auto cursor = reinterpret_cast<std::uintptr_t>(queue->pool_cur);
  // Keep room for gsKit's DMA tags, state packets and finish marker.
  if (end - cursor < bytes + 512) {
    const auto start = timeRoomTextures ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
    gsKit_queue_exec(gs);
    if (timeRoomTextures) roomTextureTiming.drainsUs += TextureMicroseconds(start);
  }
}

namespace {

constexpr int VerticesPerBatch = 192;

void SetSurfaceAlphaTest(GSGLOBAL* gs, bool enabled)
{
  EnsureRoomQueueSpace(gs, 0);
  // gsKit selects RGBA texture sampling with PrimAlphaEnable. Use source
  // replacement blending so pixels that pass the alpha test stay opaque.
  gs->PrimAlphaEnable = enabled ? GS_SETTING_ON : GS_SETTING_OFF;
  if (enabled) {
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 2, 2, 0x80), GS_SETTING_OFF);
    gs->Test->ATST = 5;  // greater than or equal
    gs->Test->AREF = 0x40;
    gs->Test->AFAIL = 0;  // keep both color and depth
  }
  gsKit_set_test(gs, enabled ? GS_ATEST_ON : GS_ATEST_OFF);
}

struct TextureBindSource {
  const void* pixels;
  const void* palette;
  u32 vram;
  u32 vramClut;
};

void TraceTextureUpload(RoomTexture& material, bool uploaded, const TextureBindSource& before)
{
  const auto& tex = material.texture;
  // Width and height are powers of two, each at most 1024.
  const u64 format = (static_cast<u64>(tex.PSM) << 28)
      | (static_cast<u64>(tex.ClutPSM) << 22)
      | (static_cast<u32>(tex.Width) << 11) | static_cast<u32>(tex.Height);
  if (uploaded && material.tracedVram == tex.Vram && material.tracedClut == tex.VramClut
      && material.tracedFormat == format && material.tracedSource == material.uploadSource) return;
  material.tracedVram = tex.Vram;
  material.tracedClut = tex.VramClut;
  material.tracedFormat = format;
  material.tracedSource = material.uploadSource;
  if (uploaded) {
    const TracePlacement placement{format, material.filename.GetHash(), tex.Vram, tex.VramClut,
                                   material.uploadSource};
    const auto* end = tracedPlacements + tracedPlacementCount;
    if (std::find_if(static_cast<const TracePlacement*>(tracedPlacements), end, [&](const auto& old) {
      return old.filename == placement.filename && old.format == placement.format
          && old.vram == placement.vram && old.clut == placement.clut && old.source == placement.source;
    }) != end) return;
    constexpr unsigned capacity = sizeof(tracedPlacements) / sizeof(tracedPlacements[0]);
    tracedPlacements[nextTracePlacement++ % capacity] = placement;
    tracedPlacementCount = std::min(tracedPlacementCount + 1, capacity);
  }
  TraceRoom("SSPS2 TEX BIND: %s rf=%u sec=%ld src=%s psm=%u cpsm=%u %ux%u tbw=%u tbp=%x cbp=%x pre=%x/%x mem=%p clut=%p owns=%u %.84s",
            uploaded ? "queued" : "failed", roomFrame, static_cast<long>(roomTraceSector),
            material.uploadSource, tex.PSM, tex.ClutPSM, tex.Width, tex.Height, tex.TBW,
            tex.Vram / 256, tex.VramClut / 256, before.vram / 256, before.vramClut / 256,
            before.pixels, before.palette, material.pixels ? 1u : 0u,
            static_cast<const char*>(material.filename));
}

void TraceTextureSource(RoomTexture& material, bool uploaded, const TextureBindSource& before)
{
  const auto& tex = material.texture;
  const bool indexed = tex.PSM == GS_PSM_T8 || tex.PSM == GS_PSM_T4;
  const bool missingPalette = indexed && !before.palette && !tex.VramClut;
  if ((!tex.Vram || before.pixels) && !missingPalette) return;
  if (!verboseRoomDiagnostics && !missingPalette && !uploaded) return;
  const unsigned outcome = missingPalette ? 3u : uploaded ? 2u : 1u;
  const u64 state = (static_cast<u64>(tex.Vram) << 32)
      | (static_cast<u64>(tex.VramClut) << 2) | outcome;
  if (state == material.tracedSourceState) return;
  material.tracedSourceState = state;
  const char* result = missingPalette ? "missing_clut" : uploaded ? "queued_null_texels" : "resident_no_ee_copy";
  TraceRoom("SSPS2 TEX SOURCE: rf=%u sector=%ld result=%s psm=%u queued=%u pre=%x/%x post=%x/%x mem=%p clut=%p %.85s",
            roomFrame, static_cast<long>(roomTraceSector), result, tex.PSM, uploaded ? 1u : 0u,
            before.vram / 256, before.vramClut / 256, tex.Vram / 256, tex.VramClut / 256,
            before.pixels, before.palette, static_cast<const char*>(material.filename));
}

bool HasGsTextureBlock(const GSTEXTURE& texture)
{
  for (const auto* block = __head; block; block = block->pNext) {
    if (block->tex == &texture) return block->iStart == texture.Vram;
  }
  return false;
}

bool IsPaletteTexture(const GSTEXTURE& texture)
{
  return texture.PSM == GS_PSM_T8 || texture.PSM == GS_PSM_T4;
}

// gsKit owns residency, CLUTs, GIF tags and DMA references. Rewrite only the
// matching host-to-local transfer in the not-yet-submitted inline packet.
// The payload size is unchanged and TEX0 continues to use PSMT8.
bool SetUploadFormat(u64* begin, u64* end, const GSTEXTURE& tex)
{
  const auto first = reinterpret_cast<std::uintptr_t>(begin);
  const auto last = reinterpret_cast<std::uintptr_t>(end);
  if (last < first || last - first > 1024 || (last - first) % 16) return false;
  for (auto* q = begin; end - q >= 8; q += 2) {
    if (q[1] != GS_BITBLTBUF || q[3] != GS_TRXPOS || q[5] != GS_TRXREG || q[7] != GS_TRXDIR
        || q[4] != GS_SETREG_TRXREG(128, 128) || q[6] != 0
        || ((q[0] >> 56) & 63) != GS_PSM_T8 || ((q[0] >> 32) & 0x3fff) != tex.Vram / 256) continue;
    q[0] = GS_SETREG_BITBLTBUF(0, 0, 0, tex.Vram / 256, 1, GS_PSM_CT32);
    q[4] = GS_SETREG_TRXREG(64, 64);
    return true;
  }
  return false;
}

bool BindRoomTextureImpl(GSGLOBAL* gs, RoomTexture& material)
{
  auto& texture = material.texture;
  material.lastUsed = roomFrame;
  EnsureRoomQueueSpace(gs, 0);
  const bool effectRefresh = material.effectUploadPending;
  if (effectRefresh) {
    GuardStage("fire-bind",32);
#if defined(SSPS2_GPU_GUARD) && defined(SSPS2_RAMP_LIBRW)
    if (ps2RoomVu1 && !courtyard_xgkick::WaitIdle()) GuardStop("BIND_PATH1");
#endif
    gsKit_TexManager_invalidate(gs, &texture);
    material.effectUploadPending = false;
  }
  const bool needsSource = !texture.Mem || (IsPaletteTexture(texture) && !texture.Clut);
  if (needsSource && texture.Vram
      && (!HasGsTextureBlock(texture) || (IsPaletteTexture(texture) && !texture.VramClut))) {
    const unsigned staleTbp = texture.Vram / 256;
    gsKit_TexManager_free(gs, &texture);
    gsKit_TexManager_invalidate(gs, &texture);
    if (roomDiagnostics) ++textureRecoveries;
    if (verboseRoomDiagnostics) {
      TraceRoom("SSPS2 TEX RECOVER: rf=%u sector=%ld old_tbp=%x %.105s",
                roomFrame, static_cast<long>(roomTraceSector), staleTbp,
                static_cast<const char*>(material.filename));
    }
  }
  if (!texture.Vram && needsSource) {
    DecodeTexture(material, texture.PSM == GS_PSM_CT32);
    if (!texture.Mem || (IsPaletteTexture(texture) && !texture.Clut)) {
      TraceSkippedTexture(material.filename, "missing_upload_source");
      throw "room texture has no upload source";
    }
  }
  const TextureBindSource before{texture.Mem, texture.Clut, texture.Vram, texture.VramClut};
  if (roomDiagnostics && !before.pixels && !before.vram) {
    TraceRoom("SSPS2 TEX SOURCE: rf=%u sector=%ld result=prebind_null_texels %.100s",
              roomFrame, static_cast<long>(roomTraceSector), static_cast<const char*>(material.filename));
  }
  const auto start = timeRoomTextures ? _pTimer->GetHighPrecisionTimer() : CTimerValue();
  auto* packet = static_cast<u64*>(gs->CurQueue->pool_cur);
  const bool eligible = texture.PSM == GS_PSM_T8 && texture.Width == 128 && texture.Height == 128;
  const auto uploadStart = roomDiagnostics && eligible ? GetTimerSystemTime() : 0;
  const bool uploaded = gsKit_TexManager_bind(gs, &texture) != 0;
  if (uploaded && eligible) {
    if (material.swizzled && SetUploadFormat(packet, static_cast<u64*>(gs->CurQueue->pool_cur), texture)) {
      ++fastUploads;
    } else {
      if (material.swizzled) {
        // Unexpected gsKit layout. Restore linear indices before DMA.
        if (!texture.Mem) throw "swizzled texture upload has no source";
        auto* dst = reinterpret_cast<u8*>(texture.Mem);
        auto* tmp = reinterpret_cast<u8*>(&scratch);
        std::memcpy(tmp, dst, 16384);
        for (unsigned i = 0; i < 16384; ++i) dst[i] = tmp[SwizzleOffset(i % 128, i / 128)];
        SyncDCache(dst, dst + 16384);
        material.swizzled = false;
        ++packetFallbacks;
      }
      ++linearUploads;
    }
    if (!(texture.Vram & 8191)) ++alignedUploads;
    if (roomDiagnostics) {
      bindUs += ElapsedUs(uploadStart);
      if (fastUploads + linearUploads == 1) TraceRoom("SSPS2 FIRST UPLOAD: fast=%u linear=%u", fastUploads, linearUploads);
    }
  }
  if (timeRoomTextures) {
    roomTextureTiming.bindUs += TextureMicroseconds(start);
    roomTextureTiming.uploads += uploaded;
  }
  if (roomDiagnostics) {
    const auto* name = static_cast<const char*>(material.filename);
    if (texture.Vram) {
      if (auto* skipped = FindSkippedTexture(name)) {
        if (verboseRoomDiagnostics) TraceRoom("SSPS2 TEX POP: rf=%u sector=%ld event=bound_after_skip from_sector=%ld waitFrames=%u %.100s",
                  roomFrame, static_cast<long>(roomTraceSector), static_cast<long>(skipped->sector),
                  roomFrame - skipped->frame, name);
        skipped->frame = 0;
      }
      if (verboseRoomDiagnostics && uploaded && !effectRefresh && material.tracedVram) {
        const u32 key = material.filename.GetHash();
        const auto* end = tracedReuploads + tracedReuploadCount;
        if (tracedReuploadCount < sizeof(tracedReuploads) / sizeof(tracedReuploads[0])
            && std::find(static_cast<const u32*>(tracedReuploads), end, key) == end) {
          tracedReuploads[tracedReuploadCount++] = key;
          TraceRoom("SSPS2 TEX POP: rf=%u sector=%ld event=reupload old_tbp=%x new_tbp=%x %.100s",
                    roomFrame, static_cast<long>(roomTraceSector), material.tracedVram / 256,
                    texture.Vram / 256, name);
        } else {
          ++suppressedTextureReuploads;
        }
      }
    } else {
      TraceSkippedTexture(name, "gs_bind_failed");
    }
    TraceTextureSource(material, uploaded, before);
    if ((verboseRoomDiagnostics && uploaded) || !texture.Vram) TraceTextureUpload(material, uploaded, before);
  }
  if (!texture.Vram) throw "room texture could not be uploaded to the GS";
  if (effectRefresh) GuardStage("fire-bound",64);
  return uploaded;
}

void SubmitRoomVertices(GSGLOBAL* gs, GSTEXTURE& texture, int count,
                        const GSPRIMSTQPOINT* vertices)
{
  EnsureRoomQueueSpace(gs, count * sizeof(*vertices));
  gsKit_prim_list_triangle_goraud_texture_stq_3d(gs, &texture, count, vertices);
}

} // namespace

static void WriteGsRegister(GSGLOBAL* gs, u64 reg, u64 value)
{
  EnsureRoomQueueSpace(gs, 32);
  auto* packet = reinterpret_cast<u64*>(gsKit_heap_alloc(gs, 1, 16, GIF_AD));
  *packet++ = GIF_TAG_AD(1);
  *packet++ = GIF_AD;
  *packet++ = value;
  *packet++ = reg;
}

void SetRoomDepthWrite(GSGLOBAL* gs, bool enabled)
{
  WriteGsRegister(gs, GS_ZBUF_1 + gs->PrimContext,
                  GS_SETREG_ZBUF(gs->ZBuffer / 8192, gs->PSMZ, !enabled));
}

static void SetBrushClamp(GSGLOBAL* gs, unsigned clamp)
{
  gs->Clamp->WMS = clamp & BPTF_CLAMPU ? GS_CMODE_CLAMP : GS_CMODE_REPEAT;
  gs->Clamp->WMT = clamp & BPTF_CLAMPV ? GS_CMODE_CLAMP : GS_CMODE_REPEAT;
  WriteGsRegister(gs, GS_CLAMP_1 + gs->PrimContext,
      GS_SETREG_CLAMP(gs->Clamp->WMS, gs->Clamp->WMT, 0, 0, 0, 0));
}

static u32 BrushModulation(const BrushMaterialStyle& style)
{
  COLOR color = style.tint;
  if (style.world) {
    color = MulColors(color, style.world->wo_atbTextureBlendings[style.blend].tb_colMultiply);
    if (style.shadowBlend) {
      const COLOR shadow = style.world->wo_atbTextureBlendings[style.shadowBlend].tb_colMultiply;
      color = MulColors(color, shadow | CT_OPAQUE);
    }
  }
  UBYTE r, g, b, a;
  ColorToRGBA(color, r, g, b, a);
  UBYTE sr, sg, sb;
  ColorToRGB(style.staticShade, sr, sg, sb);
  return ((r * sr + 127u) / 255u) | (((g * sg + 127u) / 255u) << 8)
      | (((b * sb + 127u) / 255u) << 16) | (((a + 1u) / 2) << 24);
}

bool BindRoomTexture(GSGLOBAL* gs, RoomTexture& material)
{
  return BindRoomTextureImpl(gs, material);
}

unsigned RoomDepthValue(RoomDepth layer, float nearClip, float reciprocalZ)
{
  const unsigned base = layer == RoomDepth::Background ? 1
      : layer == RoomDepth::ViewModel ? ViewModelDepth : ForegroundDepth;
  const unsigned limit = layer == RoomDepth::Background ? ForegroundDepth - 1
      : layer == RoomDepth::ViewModel ? 65535 : ViewModelDepth - 1;
  return base + static_cast<unsigned>(Clamp(nearClip * reciprocalZ, 0.0f, 1.0f) * (limit - base));
}

static void SampleBrushLighting(const DrawSurface& surface, u32 modulation)
{
  ++roomLighting.batches;
  roomLighting.staticTint += surface.style.staticShade != 0xffffffffu;
  roomLighting.shadeLayer += surface.material->shadeDetail;
  roomLighting.shadowBlend += surface.style.shadowBlend != 0;
  roomLighting.dark += (modulation & 0x00f0f0f0u) == 0;
}

#ifdef SSPS2_RAMP_LIBRW
static void CenterRoomTriangle(RoomVertex* triangle, const RoomTexture& material)
{
  RecenterRepeats(triangle, 3, material.mexWidth, material.mexHeight, UvModes[0]);
}

// librw's no-clip program can only consume triangles wholly inside every
// plane. Leave partial triangles and UV subdivision to the original EE path.
// Single-threaded projection scratch, reused immediately by EE clipping.
// No per-surface allocations or second transform for rejected batches.
static FLOAT3D roomCamera[3 * courtyard_librw::MaxTriangles];
static unsigned SelectRoomTriangles(const DrawSurface& surface, const CameraTransform& camera,
    float nearClip, float halfX, float halfY, const CameraPlane* aperture, int planes,
    courtyard_librw::TriangleMask& selected, bool& cached)
{
  const auto& material = *surface.material;
  const auto& mesh = surface.mesh;
  unsigned count = 0;
  if (mesh.size() < 18 || mesh.size() > 3 * selected.size() ||
      !material.texture.Width || !material.texture.Height ||
      material.mexWidth <= 0 || material.mexHeight <= 0) return 0;
  cached = true;
  const float limit = MaxRepeatsFor(material.texture, UvModes[0]);
  for (unsigned i=0; i<mesh.size(); i+=3) {
    bool inside = true;
    for (unsigned j=0; j<3; ++j) {
      const auto& v = mesh[i+j];
      const auto& next = mesh[i+(j+1)%3];
      auto& p = roomCamera[i+j];
      p = camera.ToCamera(v.point - camera.eye);
      if (!inside) continue;
      if (!(p(3)>nearClip && fabsf(p(1))<p(3)*halfX && fabsf(p(2))<p(3)*halfY &&
            fabsf(v.s-next.s)<limit*material.mexWidth &&
            fabsf(v.t-next.t)<limit*material.mexHeight)) { inside=false; continue; }
      for (int k=0; k<planes; ++k) {
        if ((p % aperture[k].normal) <= aperture[k].offset) { inside=false; break; }
      }
    }
    if (inside) { selected.set(i/3); ++count; }
  }
  return count;
}
#endif

static unsigned ProjectRoomImpl(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture, int apertureCount,
                     RoomDepth layer, float nearClip, RoomOutput output, bool courtyardRamp, bool staticRoom = false)
{
  const float horizontalHalfTangent = (gs->Width * 0.5f) / camera.focal;
  const float verticalHalfTangent = (gs->Height * 0.5f) / camera.focal;
  int depthBase = ForegroundDepth;
  int depthMax = ViewModelDepth - 1;
  if (layer == RoomDepth::Background) {
    depthBase = 1;
    depthMax = ForegroundDepth - 1;
  } else if (layer == RoomDepth::ViewModel) {
    depthBase = ViewModelDepth;
    depthMax = 65535;
  }
  const int depthRange = depthMax - depthBase;
  unsigned triangles = 0;
  GSPRIMSTQPOINT batch[VerticesPerBatch];
  for (auto& surface : surfaces) {
    RoomTexture& material = *surface.material;
    if (surface.mesh.empty()) continue;
    const unsigned trianglesBeforeSurface = triangles;
    const auto& style = surface.style;
    u32 modulation = BrushModulation(style);
    const unsigned blend = style.world ? style.world->wo_atbTextureBlendings[style.blend].tb_ubBlendingType
                                       : style.blend;
    const bool alphaBlend = blend == STXF_BLEND_ALPHA || material.shadeDetail;
    const bool addBlend = blend == STXF_BLEND_ADD;
    // The PS2 base pass samples static shading and has no lightmap texture.
    // Limit attenuation after tint and shadow multiplication, keeping alpha
    // and brighter channels intact. Leave decals, sky and additive fire alone.
    if (templeFloor && layer == RoomDepth::World && style.world && !style.layer
        && !alphaBlend && !addBlend) {
      modulation = (modulation & 0xff000000u)
          | std::max(modulation & 255u, 64u)
          | (std::max((modulation >> 8) & 255u, 64u) << 8)
          | (std::max((modulation >> 16) & 255u, 64u) << 16);
    }
    if ((alphaBlend && !(modulation >> 24)) || (addBlend && !(modulation & 0x00ffffffu))) continue;
    bool styleBound = false;
    const auto bindStyle = [&] {
      if (styleBound) return;
      styleBound = true;
      if (style.clamp) SetBrushClamp(gs, style.clamp);
      if (alphaBlend || addBlend) {
        SetRoomDepthWrite(gs, false);
        gs->PrimAlphaEnable = GS_SETTING_ON;
        gsKit_set_primalpha(gs, alphaBlend ? GS_SETREG_ALPHA(0, 1, 0, 1, 0)
                                         : GS_SETREG_ALPHA(0, 2, 2, 1, 0x80), GS_SETTING_OFF);
      }
    };
    int used = 0;
    bool bound = false;
    const bool useCourtyard = courtyardRamp && IsCourtyardRampFloor(surface)
        && !style.scroll && !style.clamp && !alphaBlend && !addBlend;
    const bool useBaked = useCourtyard && uvMode == 0 && !surface.centeredMesh.empty();
    const auto& mesh = useBaked ? surface.centeredMesh : surface.mesh;
#if defined(SSPS2_RAMP_LIBRW)
    const auto& mode = useCourtyard && uvMode == 0 ? librwRampMode : UvModes[uvMode];
#else
    const auto& mode = UvModes[uvMode];
#endif
#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
    CaptureCourtyardSurface(camera, surface, layer, useBaked);
#endif
#if defined(SSPS2_RAMP_XGKICK)
    if (useCourtyard && (useBaked || UvModes[uvMode].texelCap == 0)
        && courtyard_xgkick::state != courtyard_xgkick::State::Failed
        && mesh.size() <= courtyard_xgkick::MaxVertices) {
      BindRoomTexture(gs, material);
      bound = true;
      TraceRampRepeats(surface);
      if (courtyard_xgkick::DrawMesh(gs, material, mesh, camera, nearClip, depthBase, depthRange, modulation)
          == courtyard_xgkick::Projection::Drawn) {
        roomUsedVu1Projection = true;
        if (useBaked) {
          static bool traced = false;
          if (!traced) {
            TraceRoom("SSPS2 XGKICK: projected cached centered ramp (%u vertices)",
                      static_cast<unsigned>(mesh.size()));
            traced = true;
          }
        }
        triangles += mesh.size() / 3;
        if (traceRoomLighting && layer == RoomDepth::World) SampleBrushLighting(surface, modulation);
        continue;
      }
    }
#elif defined(SSPS2_RAMP_LIBRW)
    courtyard_librw::TriangleMask librwDrawn;
    courtyard_librw::TriangleMask selected;
    bool roomCached = false;
    const bool world = ps2RoomVu1 && staticRoom && output == RoomOutput::Immediate &&
        uvMode == 0 && !surface.alphaTest && !style.layer && !style.scroll && !style.clamp &&
        !alphaBlend && !addBlend && courtyard_librw::state != courtyard_xgkick::State::Failed &&
        SelectRoomTriangles(surface, camera, nearClip, horizontalHalfTangent, verticalHalfTangent,
                            aperture, apertureCount, selected, roomCached) >= 6;
    if (ps2RoomVu1 && (useBaked || world)) {
      const auto oldWidth = material.texture.Width, oldHeight = material.texture.Height;
      const float oldMexW = material.mexWidth, oldMexH = material.mexHeight;
      BindRoomTexture(gs, material);
      bound = true;
      if (useBaked) TraceRampRepeats(surface);
      // A reloaded texture may have changed dimensions under memory pressure.
      const bool unchanged = oldWidth == material.texture.Width && oldHeight == material.texture.Height &&
          oldMexW == material.mexWidth && oldMexH == material.mexHeight;
      const auto start = _pTimer->GetHighPrecisionTimer();
      const unsigned count = world && !unchanged ? 0 : courtyard_librw::Draw(gs, material, surface, camera,
          nearClip, horizontalHalfTangent, verticalHalfTangent, depthBase, depthRange, modulation,
          librwDrawn, world ? &selected : nullptr);
      if (world && count) {
        const unsigned us = TextureMicroseconds(start);
        vuStats.drawUs += us;
        vuStats.maxUs = std::max(vuStats.maxUs,us);
        ++vuStats.batches;
        if (vuStats.batches == 1 || (roomTraceSector == 7 && !vuStats.temple))
          TraceRoom("SSPS2 ROOM VU1: frame=%u sector=%ld triangles=%u us=%u",
                    roomFrame,long(roomTraceSector),count,us);
        vuStats.world += count;
        if (roomTraceSector == 7) vuStats.temple += count;
        if (vuStats.lastFrame != roomFrame) { ++vuStats.frames; vuStats.lastFrame=roomFrame; }
      } else if (useBaked) vuStats.ramp += count;
      if (count) {
        roomUsedVu1Projection = true;
        triangles += count;
        if (count == mesh.size() / 3) {
          if (traceRoomLighting && layer == RoomDepth::World) SampleBrushLighting(surface, modulation);
          continue;
        }
      }
    }
#elif defined(SSPS2_RAMP_READBACK)
    FLOAT3D transformed[courtyard_vu1::MaxVertices];
    const bool useVu = useCourtyard && courtyard_vu1::Transform(mesh, camera, transformed);
#endif
    const auto submit = [&]() {
      if (!bound) {
        bindStyle();
        BindRoomTexture(gs, material);
        if (surface.alphaTest) SetSurfaceAlphaTest(gs, true);
        bound = true;
      }
#if defined(SSPS2_RAMP_XGKICK)
      if (!useCourtyard || !courtyard_xgkick::Draw(gs, material.texture, used, batch))
#endif
        SubmitRoomVertices(gs, material.texture, used, batch);
      used = 0;
    };
    float invWidth = 0.0f;
    float invHeight = 0.0f;
    float maxRepeats = 0.0f;
    const CMappingDefinition* scroll = style.scroll && style.world
        ? &style.world->wo_attTextureTransformations[style.scroll].tt_mdTransformation : nullptr;
    for (std::size_t element = 0; element < mesh.size(); element += 3) {
#if defined(SSPS2_RAMP_LIBRW)
      if (element / 3 < librwDrawn.size() && librwDrawn[element / 3]) continue;
#endif
      CameraVertex vertices[MaxClippedVertices];
      for (int i = 0; i < 3; ++i) {
        const auto& vertex = mesh[element + i];
#if defined(SSPS2_RAMP_READBACK)
        const FLOAT3D v = useVu ? transformed[element + i] : camera.ToCamera(vertex.point - camera.eye);
#elif defined(SSPS2_RAMP_LIBRW)
        const FLOAT3D v = roomCached ? roomCamera[element+i] : camera.ToCamera(vertex.point - camera.eye);
#else
        const FLOAT3D v = camera.ToCamera(vertex.point - camera.eye);
#endif
        const float s = scroll ? vertex.s * scroll->md_fUoS + vertex.t * scroll->md_fUoT
                                 - scroll->md_fUOffset * 1024.0f : vertex.s;
        const float t = scroll ? vertex.s * scroll->md_fVoS + vertex.t * scroll->md_fVoT
                                 - scroll->md_fVOffset * 1024.0f : vertex.t;
        vertices[i] = {v(1), v(2), v(3), s, t};
      }
      const int count = ClipTriangle(vertices, nearClip, horizontalHalfTangent,
                                     verticalHalfTangent, aperture, apertureCount);
      if (count < 3) continue;
      if (invWidth == 0.0f) {
        if (!material.texture.Width) DecodeTexture(material, material.texture.PSM == GS_PSM_CT32);
        invWidth = 1.0f / material.mexWidth;
        invHeight = 1.0f / material.mexHeight;
        // Clamped axes cannot produce repeated coordinates outside the GS limit.
        maxRepeats = useBaked || style.clamp == (BPTF_CLAMPU | BPTF_CLAMPV)
            ? 0.0f : MaxRepeatsFor(material.texture, mode);
        if (courtyardRamp) TraceRampRepeats(surface);
      }
      const auto emit = [&](CameraVertex* corners) {
        if (!useBaked) {
          RecenterRepeats(corners, 3, material.mexWidth, material.mexHeight, mode, style.clamp);
        }
        GSPRIMSTQPOINT projected[3];
        for (int i = 0; i < 3; ++i) {
          const auto& v = corners[i];
          const float q = 1.0f / v.z;
          const float x = gs->Width * 0.5f + camera.focal * v.x * q;
          const float y = gs->Height * 0.5f - camera.focal * v.y * q;
          const int depth = depthBase + static_cast<int>(Clamp(nearClip * q, 0.0f, 1.0f) * depthRange);
          projected[i].xyz2 = vertex_to_XYZ2(gs, x, y, depth);
          projected[i].rgbaq = color_to_RGBAQ(modulation & 0xff, (modulation >> 8) & 0xff,
                                             (modulation >> 16) & 0xff, modulation >> 24, q);
          projected[i].stq = vertex_to_STQ(v.s * q * invWidth, v.t * q * invHeight);
        }
        for (const auto& vertex : projected) {
          if (output == RoomOutput::Immediate) {
            batch[used++] = vertex;
          } else {
            surface.vertices.push_back(vertex);
          }
        }
        if (output == RoomOutput::Immediate && used == VerticesPerBatch) submit();
        ++triangles;
      };
      for (int i = 1; i + 1 < count; ++i) {
        CameraVertex corners[3] = {vertices[0], vertices[i], vertices[i + 1]};
        const float spanS = std::max({corners[0].s, corners[1].s, corners[2].s})
                          - std::min({corners[0].s, corners[1].s, corners[2].s});
        const float spanT = std::max({corners[0].t, corners[1].t, corners[2].t})
                          - std::min({corners[0].t, corners[1].t, corners[2].t});
        if (maxRepeats > 0.0f && (spanS * invWidth > maxRepeats || spanT * invHeight > maxRepeats)) {
          SubdivideByRepeats(corners, material.mexWidth, material.mexHeight, maxRepeats, emit);
        } else {
          emit(corners);
        }
      }
    }
    if (used != 0) submit();
    if (traceRoomLighting && layer == RoomDepth::World && triangles > trianglesBeforeSurface) {
      SampleBrushLighting(surface, modulation);
    }
    if (bound && surface.alphaTest) SetSurfaceAlphaTest(gs, false);
    if (styleBound) {
      if (style.clamp) SetBrushClamp(gs, 0);
      if (alphaBlend || addBlend) {
        SetRoomDepthWrite(gs, true);
        gs->PrimAlphaEnable = GS_SETTING_OFF;
      }
    }
  }
  return triangles;
}

unsigned ProjectRoom(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces,
                     const CameraPlane* aperture, int apertureCount,
                     RoomDepth layer, float nearClip, RoomOutput output)
{
  return ProjectRoomImpl(gs, camera, surfaces, aperture, apertureCount, layer, nearClip, output, false);
}

unsigned ProjectCourtyardRamp(GSGLOBAL* gs, const CameraTransform& camera, std::vector<DrawSurface>& surfaces)
{
  return ProjectRoomImpl(gs, camera, surfaces, nullptr, 0, RoomDepth::World, 0.12f,
                         RoomOutput::Immediate, true);
}

unsigned DrawRoomSurfaces(GSGLOBAL* gs, std::vector<DrawSurface>& surfaces)
{
  unsigned uploads = 0;
  for (auto& surface : surfaces) {
    if (surface.vertices.empty()) continue;
    auto& texture = surface.material->texture;
    uploads += BindRoomTexture(gs, *surface.material);
    if (surface.alphaTest) SetSurfaceAlphaTest(gs, true);
    for (std::size_t offset = 0; offset < surface.vertices.size(); offset += VerticesPerBatch) {
      const auto count = std::min(surface.vertices.size() - offset, std::size_t(VerticesPerBatch));
      SubmitRoomVertices(gs, texture, count, surface.vertices.data() + offset);
    }
    if (surface.alphaTest) SetSurfaceAlphaTest(gs, false);
  }
  return uploads;
}

unsigned TextureBytes(const RoomScene& scene)
{
  unsigned bytes = 0;
  for (const auto& m : scene.materials) {
    if (m->pixels) bytes += m->pixelBytes;
  }
  return bytes;
}

void ReleaseUploadedRoomTextures(std::vector<std::unique_ptr<RoomTexture>>& materials, unsigned budget)
{
  unsigned bytes = 0;
  // Releasing a reserved slot cannot make more heap available.
  const auto onHeap = [](const RoomTexture& m) {
    return m.pixels && m.pixels.get_deleter() != fire_pixels::Release;
  };
  for (const auto& material : materials) if (onHeap(*material)) bytes += material->pixelBytes;
  if (bytes <= budget) return;
  // Keep recently used copies in EE RAM so that GS evictions need not
  // reopen and decode assets from the much slower disc or host filesystem.
  // Usually only one or two copies need eviction. Avoid temporary heap
  // storage and retain the original tie order when timestamps match.
  bool drained = false;
  while (bytes > budget) {
    RoomTexture* material = nullptr;
    for (const auto& candidate : materials) {
      if (onHeap(*candidate) && !candidate->keepFont && candidate->lastUsed &&
          (!material || candidate->lastUsed < material->lastUsed)) material = candidate.get();
    }
    if (!material) break;
    if (!drained) {
      dmaKit_wait_fast();
      drained = true;
    }
    bytes -= material->pixelBytes;
    material->texture.Mem = nullptr;
    material->texture.Clut = nullptr;
    material->pixels.reset();
  }
}

void ReleaseUploadedRoomTextures(RoomScene& scene)
{
  ReleaseUploadedRoomTextures(scene.materials, TextureStagingBudget);
}

void LoadRoomRegion(GSGLOBAL* gs, const CBrushArchive& archive, const RoomBrushTransform& transform,
                    INDEX center, bool usePortals, RoomScene& scene, RoomTextureName textureName,
                    bool deferTextures)
{
  scene.portals.clear();
  std::vector<INDEX> sectors{center};
  if (usePortals) {
    size_t direct = 1;
    for (size_t i = 0; i < direct; ++i) {
      const size_t first = scene.portals.size();
      AddPortals(*archive.ba_apbsc[sectors[i]], transform, {}, scene.portals);
      for (size_t p = first; p < scene.portals.size(); ++p) {
        const INDEX sector = scene.portals[p].to;
        if (std::find(sectors.begin(), sectors.end(), sector) == sectors.end()) sectors.push_back(sector);
      }
      if (i == 0) direct = sectors.size();
    }
    for (size_t i = direct; i < sectors.size(); ++i) {
      AddPortals(*archive.ba_apbsc[sectors[i]], transform, sectors, scene.portals);
    }
  }
  scene.meshes.erase(std::remove_if(scene.meshes.begin(), scene.meshes.end(), [&](const RoomMesh& mesh) {
    return std::find(sectors.begin(), sectors.end(), mesh.sector) == sectors.end();
  }), scene.meshes.end());
  // Keep a small set of recently sampled textures across portal boundaries.
  // Their EE copies still compete for the normal staging budget.
  const auto inUse = [&](const RoomTexture* material) {
    return UsesTexture(scene.meshes, material) || UsesTexture(scene.background, material)
        || UsesTexture(scene.models, material);
  };
  std::vector<RoomTexture*> recent;
  if (deferTextures) {
    for (const auto& material : scene.materials) {
      if (material->lastUsed && roomFrame - material->lastUsed <= RecentRegionFrames
          && (material->pixels || material->texture.Vram) && !inUse(material.get())) {
        recent.push_back(material.get());
      }
    }
    std::stable_sort(recent.begin(), recent.end(), [](const RoomTexture* left, const RoomTexture* right) {
      return left->lastUsed > right->lastUsed;
    });
    if (recent.size() > RecentRegionTextures) recent.resize(RecentRegionTextures);
  }
  scene.materials.erase(
      std::remove_if(scene.materials.begin(), scene.materials.end(), [&](const std::unique_ptr<RoomTexture>& m) {
        if (inUse(m.get()) || std::find(recent.begin(), recent.end(), m.get()) != recent.end()) return false;
        gsKit_TexManager_free(gs, &m->texture);
        return true;
      }), scene.materials.end());
  for (const INDEX sector : sectors) {
    const auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(),
                                   [&](const RoomMesh& item) { return item.sector == sector; });
    if (mesh == scene.meshes.end()) {
      scene.meshes.push_back({sector, LoadSurfaces(*archive.ba_apbsc[sector], transform, scene.materials,
          textureName, deferTextures, usePortals ? BrushLayers::Layered : BrushLayers::Base)});
    }
  }
  if (usePortals) {
    TraceRoom("SSPS2 REGION: sector %ld, %lu sectors, %lu textures, %u texture bytes",
          static_cast<long>(center), static_cast<unsigned long>(scene.meshes.size()),
          static_cast<unsigned long>(scene.materials.size()), TextureBytes(scene));
  }
}

unsigned ProjectRoomRegion(GSGLOBAL* gs, const CameraTransform& camera, INDEX center,
                           RoomScene& scene, unsigned& throughPortal, RoomOutput output)
{
  throughPortal = 0;
  scene.visibleSectors.clear();
  for (auto& mesh : scene.meshes) {
    for (auto& surface : mesh.surfaces) surface.vertices.clear();
  }
  const auto project = [&](INDEX sector, const CameraPlane* planes, int count) {
    auto mesh = std::find_if(scene.meshes.begin(), scene.meshes.end(),
                             [&](const RoomMesh& room) { return room.sector == sector; });
    if (mesh == scene.meshes.end()) return 0u;
    if (std::find(scene.visibleSectors.begin(), scene.visibleSectors.end(), sector)
        == scene.visibleSectors.end()) scene.visibleSectors.push_back(sector);
    return ProjectRoomImpl(gs, camera, mesh->surfaces, planes, count, RoomDepth::World, 0.12f, output, false, true);
  };
  const unsigned origin = project(center, nullptr, 0);
  const float horizontal = gs->Width * 0.5f / camera.focal;
  const float vertical = gs->Height * 0.5f / camera.focal;
  for (const auto& door : scene.portals) {
    if (door.from != center || !PortalMightBeVisible(door, camera, horizontal, vertical, nullptr, 0)) continue;
    CameraPlane aperture[MaxAperturePlanes];
    const int count = PortalAperture(door, camera, aperture);
    throughPortal += project(door.to, aperture, count);
    for (const auto& next : scene.portals) {
      if (next.from != door.to || next.to == center
          || !PortalMightBeVisible(next, camera, horizontal, vertical, aperture, count)) continue;
      const int nextCount = PortalAperture(next, camera, aperture + count);
      throughPortal += project(next.to, aperture, count + nextCount);
    }
  }
  return origin + throughPortal;
}

unsigned DrawMeshes(GSGLOBAL* gs, std::vector<RoomMesh>& meshes)
{
  unsigned uploads = 0;
  for (auto& mesh : meshes) uploads += DrawRoomSurfaces(gs, mesh.surfaces);
  return uploads;
}

#if defined(SSPS2_CAPTURE_LIBRW_COURTYARD)
#include "experiments/librw/courtyard-capture.inl"
#endif

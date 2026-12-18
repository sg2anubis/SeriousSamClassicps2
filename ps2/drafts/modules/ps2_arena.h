// DRAFT - not part of the build. Fixed-memory allocators for the PS2 port.
//
// LinearArena       bump allocator, 64-byte aligned by default; mark/rewind; high-water mark.
// DoubleEndedArena  one block, persistent data from the front (level lifetime) and
//                   transient data from the back (region/room lifetime), reset separately.
// PingPongRing      two halves for per-frame DMA packets: the CPU fills one half while
//                   DMA reads the other. Flip() waits for the half it is about to reuse.
//
// None of these call malloc after construction. Memory comes from a caller
// buffer (a static array, or one memalign at boot), so they cannot fragment
// the newlib heap. Header-only, engine-free, PC-testable:
//   g++ -std=c++17 -Wall -Wextra -Werror ps2/drafts/modules/test_ps2_arena.cpp
//
// EE notes:
// - DMA source addresses must be 16-byte (qword) aligned. 64 bytes matches the EE
//   data cache line, so a flush or invalidate never touches a neighbour.
// - Packets written through the cache need SyncDCache(begin, end) before DMA reads
//   them. Alternatively, write through the uncached-accelerated alias
//   (address | 0x30000000) and skip the flush. PingPongRing::Close() does the flush
//   when PS2_ARENA_EE is defined.
// - Scratchpad (0x70000000, 16 KiB) can back a PingPongRing of two 8 KiB halves for
//   SPR->VIF1 transfers. Scratchpad is not cached, so no flush is needed: construct
//   it with flushOnClose=false.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>

#if defined(PS2_ARENA_EE)
#include <kernel.h>  // SyncDCache
#endif

namespace ps2 {

constexpr std::size_t CacheLine = 64;
constexpr std::size_t Qword = 16;

constexpr std::size_t AlignUp(std::size_t value, std::size_t align) {
  return (value + align - 1) & ~(align - 1);
}

inline bool IsPowerOfTwo(std::size_t value) { return value && !(value & (value - 1)); }

// ---------------------------------------------------------------------------
class LinearArena {
public:
  LinearArena() = default;
  LinearArena(void* memory, std::size_t bytes) { Reset(memory, bytes); }

  void Reset(void* memory, std::size_t bytes) {
    const auto start = reinterpret_cast<std::uintptr_t>(memory);
    const auto aligned = AlignUp(start, CacheLine);
    base = reinterpret_cast<std::uint8_t*>(aligned);
    capacity = bytes > aligned - start ? bytes - (aligned - start) : 0;
    used = peak = 0;
    failures = 0;
  }

  // Returns nullptr when full; never throws, never calls malloc.
  void* Allocate(std::size_t bytes, std::size_t align = CacheLine) {
    if (!IsPowerOfTwo(align)) return nullptr;
    const std::size_t offset = AlignUp(reinterpret_cast<std::uintptr_t>(base) + used, align)
        - reinterpret_cast<std::uintptr_t>(base);
    if (offset > capacity || bytes > capacity - offset) {
      ++failures;
      return nullptr;
    }
    used = offset + bytes;
    if (used > peak) peak = used;
    return base + offset;
  }

  // Typed helper. Only for trivially destructible types: Rewind() never runs destructors.
  template <typename T, typename... Args>
  T* New(Args&&... args) {
    static_assert(std::is_trivially_destructible<T>::value, "arena objects are never destroyed");
    void* p = Allocate(sizeof(T), alignof(T) > Qword ? alignof(T) : Qword);
    return p ? new (p) T(static_cast<Args&&>(args)...) : nullptr;
  }

  template <typename T>
  T* NewArray(std::size_t count) {
    static_assert(std::is_trivially_destructible<T>::value, "arena objects are never destroyed");
    if (count && sizeof(T) > static_cast<std::size_t>(-1) / count) return nullptr;
    void* p = Allocate(sizeof(T) * count, alignof(T) > Qword ? alignof(T) : Qword);
    return p ? new (p) T[count]() : nullptr;
  }

  using Marker = std::size_t;
  Marker Mark() const { return used; }
  void Rewind(Marker marker) { if (marker <= used) used = marker; }
  void Clear() { used = 0; }

  std::size_t Used() const { return used; }
  std::size_t Peak() const { return peak; }
  std::size_t Capacity() const { return capacity; }
  std::size_t Free() const { return capacity - used; }
  unsigned Failures() const { return failures; }
  bool Owns(const void* p) const {
    const auto* b = static_cast<const std::uint8_t*>(p);
    return b >= base && b < base + capacity;
  }

private:
  std::uint8_t* base = nullptr;
  std::size_t capacity = 0, used = 0, peak = 0;
  unsigned failures = 0;
};

// ---------------------------------------------------------------------------
class DoubleEndedArena {
public:
  DoubleEndedArena() = default;
  DoubleEndedArena(void* memory, std::size_t bytes) { Reset(memory, bytes); }

  void Reset(void* memory, std::size_t bytes) {
    const auto start = reinterpret_cast<std::uintptr_t>(memory);
    const auto aligned = AlignUp(start, CacheLine);
    const std::size_t usable = bytes > aligned - start ? bytes - (aligned - start) : 0;
    base = reinterpret_cast<std::uint8_t*>(aligned);
    capacity = usable & ~(CacheLine - 1);
    front = 0;
    back = capacity;
    peakTogether = 0;
    failures = 0;
  }

  // Level-lifetime data (brush meshes, texture tables).
  void* AllocateFront(std::size_t bytes, std::size_t align = CacheLine) {
    if (!IsPowerOfTwo(align)) return nullptr;
    const auto addr = reinterpret_cast<std::uintptr_t>(base) + front;
    const std::size_t offset = front + ((-addr) & (align - 1));
    if (offset > back || bytes > back - offset) return Fail();
    front = offset + bytes;
    Track();
    return base + offset;
  }

  // Region-lifetime data (portals, visible-sector lists, per-room batches).
  void* AllocateBack(std::size_t bytes, std::size_t align = CacheLine) {
    if (!IsPowerOfTwo(align) || bytes > back) return Fail();
    const auto pad = (reinterpret_cast<std::uintptr_t>(base) + back - bytes) & (align - 1);
    if (pad > back - bytes) return Fail();
    const std::size_t offset = back - bytes - pad;
    if (offset < front) return Fail();
    back = offset;
    Track();
    return base + offset;
  }

  void ResetBack() { back = capacity; }    // on every region/room swap
  void ResetAll() { front = 0; back = capacity; }  // on level change

  std::size_t FrontUsed() const { return front; }
  std::size_t BackUsed() const { return capacity - back; }
  std::size_t Free() const { return back - front; }
  std::size_t Capacity() const { return capacity; }
  std::size_t Peak() const { return peakTogether; }
  unsigned Failures() const { return failures; }

private:
  void* Fail() { ++failures; return nullptr; }
  void Track() {
    const std::size_t together = front + (capacity - back);
    if (together > peakTogether) peakTogether = together;
  }

  std::uint8_t* base = nullptr;
  std::size_t capacity = 0, front = 0, back = 0, peakTogether = 0;
  unsigned failures = 0;
};

// ---------------------------------------------------------------------------
// Two halves. Frame N writes half N&1 while DMA may still read half (N-1)&1.
// Before Flip() hands a half back to the CPU it calls wait(user, half), which
// on the EE should wait for the DMA that read it (for example
// dmaKit_wait(DMA_CHANNEL_VIF1, 0) or a per-half completion flag set by a DMA
// interrupt). On a PC test it just records the call.
class PingPongRing {
public:
  using WaitFn = void (*)(void* user, unsigned half);

  PingPongRing() = default;
  PingPongRing(void* memory, std::size_t bytes, WaitFn wait = nullptr, void* user = nullptr,
               bool flushOnClose = true) {
    Reset(memory, bytes, wait, user, flushOnClose);
  }

  void Reset(void* memory, std::size_t bytes, WaitFn waitFn = nullptr, void* userData = nullptr,
             bool flush = true) {
    const auto start = reinterpret_cast<std::uintptr_t>(memory);
    const auto aligned = AlignUp(start, CacheLine);
    const std::size_t usable = bytes > aligned - start ? bytes - (aligned - start) : 0;
    half = (usable / 2) & ~(CacheLine - 1);
    base = reinterpret_cast<std::uint8_t*>(aligned);
    wait = waitFn;
    user = userData;
    flushOnClose = flush;
    current = 0;
    used = 0;
    open = false;
    peak = 0;
    overflows = 0;
  }

  // Starts the next frame's half. Waits for DMA that may still read it.
  void Flip() {
    current ^= 1u;
    if (wait) wait(user, current);
    used = 0;
    open = true;
  }

  // Qword-granular packet space in the current half.
  void* Allocate(std::size_t bytes, std::size_t align = Qword) {
    if (!open || !IsPowerOfTwo(align)) return nullptr;
    if (!base || !half || bytes > half - used) {
      ++overflows;
      return nullptr;
    }
    // The half itself may only be 64-byte aligned. Pad from its real address.
    const auto addr = reinterpret_cast<std::uintptr_t>(Half(current)) + used;
    const auto mask = (align < Qword ? Qword : align) - 1;
    const std::size_t offset = used + ((-addr) & mask);
    const std::size_t size = AlignUp(bytes, Qword);
    if (offset > half || size > half - offset) {
      ++overflows;
      return nullptr;
    }
    used = offset + size;
    if (used > peak) peak = used;
    return Half(current) + offset;
  }

  struct Span {
    void* data;
    std::size_t bytes;
    unsigned qwords() const { return static_cast<unsigned>(bytes / Qword); }
  };

  // Ends the frame's writes and returns what to send. Flushes the data cache on the EE.
  Span Close() {
    open = false;
    std::uint8_t* begin = Half(current);
#if defined(PS2_ARENA_EE)
    if (flushOnClose && used) SyncDCache(begin, begin + AlignUp(used, CacheLine) - 1);
#endif
    return {begin, used};
  }

  unsigned CurrentHalf() const { return current; }
  std::size_t HalfBytes() const { return half; }
  std::size_t Used() const { return used; }
  std::size_t Peak() const { return peak; }
  unsigned Overflows() const { return overflows; }

private:
  std::uint8_t* Half(unsigned index) const { return base + index * half; }

  std::uint8_t* base = nullptr;
  std::size_t half = 0, used = 0, peak = 0;
  WaitFn wait = nullptr;
  void* user = nullptr;
  unsigned current = 0, overflows = 0;
  bool open = false, flushOnClose = true;
};

}  // namespace ps2

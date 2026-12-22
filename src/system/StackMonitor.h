#pragma once

#include <cstdint>

#include <Arduino.h>

// Stack high-water mark: the free RAM between the heap and the stack is
// painted at start-up, the lowest overwritten word shows the deepest the stack
// has been (interrupts included).
//
// paint() must come after everything that allocates from the heap during
// start-up (LovyanGFX allocates its DMA buffers in tft.begin()): the heap grows
// into the low end of the painted area, so only the part above the current end
// of the heap counts (see start()).
namespace StackMonitor
{
extern "C" uint32_t __StackTop;
// The current end of the heap. newlib's sbrk() isn't declared in strict C++
// mode, so the C library's _sbrk is bound under another name.
extern "C" void *heapEnd(int increment) __asm__("_sbrk");

constexpr uint32_t PAINT = 0xA5A5A5A5;
// Clear of the end of the heap, and of the stack in use right now.
constexpr uint32_t HEAP_MARGIN = 256;
constexpr uint32_t STACK_MARGIN = 128;

inline uint32_t *low = nullptr;
inline uint32_t *high = nullptr;

inline uint32_t *aboveHeap()
{
  auto *heap = reinterpret_cast<uint32_t *>((reinterpret_cast<uint32_t>(heapEnd(0)) + 3u + HEAP_MARGIN) & ~3u);
  return heap > low ? heap : low;
}

inline void paint()
{
  low = reinterpret_cast<uint32_t *>((reinterpret_cast<uint32_t>(heapEnd(0)) + 3u + HEAP_MARGIN) & ~3u);
  high = reinterpret_cast<uint32_t *>(__get_MSP() - STACK_MARGIN);
  for (uint32_t *p = low; p < high; ++p)
  {
    *p = PAINT;
  }
}

// Bytes between the end of the heap and the top of the stack.
inline uint32_t total() { return reinterpret_cast<uint32_t>(&__StackTop) - reinterpret_cast<uint32_t>(aboveHeap()); }

// The most stack used since paint().
inline uint32_t usedMax()
{
  uint32_t *p = aboveHeap();
  while (p < high && *p == PAINT)
  {
    ++p;
  }
  return reinterpret_cast<uint32_t>(&__StackTop) - reinterpret_cast<uint32_t>(p);
}
} // namespace StackMonitor

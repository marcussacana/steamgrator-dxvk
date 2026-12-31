#pragma once

#include <any>
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <malloc.h>
#include <unordered_map>
#include <vector>

#include "d3d11_include.h"

namespace dxvk {

  /**
   * \brief Cached shadows of mapped resources
   *
   * GPU memory is uncached on the Switch 2. An unaligned access to it is a fault that can not be
   * caught, and games write to mapped resources at any alignment. So Map gives the game a cached
   * copy, and Unmap writes it back with aligned accesses.
   *
   * Buffers keep the copy between maps, as reading uncached memory back every time is too slow.
   * Callers hold the context lock.
   */
  class D3D11MapShadow {
    constexpr static size_t Chunk = 64;
    constexpr static size_t KeepBytes = size_t(64) << 20;  // shadows of unmapped buffers kept, both copies

    struct Shadow {
      uint8_t* base  = nullptr;  // allocation
      uint8_t* data  = nullptr;  // what the game sees: base + (gpu & 63), same alignment as gpu
      uint8_t* clean = nullptr;  // buffers: the contents the resource has, or nullptr
      uint8_t* gpu   = nullptr;
      size_t   size  = 0;
      bool     mapped = false;
      bool     writeBack = false;
      bool     pending = false;   // unmapped, changes not in the resource yet
      std::any keepAlive;         // owner of gpu while pending
      bool     full = false;      // write everything back (DISCARD, images), not only changed chunks
      uint64_t lastUse = 0;
    };

  public:

    ~D3D11MapShadow() {
      for (auto& e : m_shadows)
        release(e.second);
    }

    /**
     * \brief After a successful Map: replaces pData with a cached shadow
     * \param [in] key Buffer cookie, or 0 for images (one shadow per map)
     * \param [in] sub Subresource (images)
     */
    void map(uint64_t key, const void* res, UINT sub, D3D11_MAP type, size_t size, D3D11_MAPPED_SUBRESOURCE* m) {
      if (!m || !m->pData || !size)
        return;

      uint64_t id = key ? key : imageId(res, sub);
      auto gpu = reinterpret_cast<uint8_t*>(m->pData);
      auto prev = m_shadows.find(id);
      if (prev != m_shadows.end() && prev->second.mapped)  // mapped twice without Unmap: settle the first
        unmap(id);  // (may erase or trim entries: take the reference after it)

      Shadow& s = m_shadows[id];

      if (s.pending && (type != D3D11_MAP_WRITE_NO_OVERWRITE || s.size != size || s.gpu != gpu))
        writePending(s);

      bool keep = key && s.base && s.size == size && (reinterpret_cast<uintptr_t>(s.gpu) & (Chunk - 1))
                                                      == (reinterpret_cast<uintptr_t>(gpu) & (Chunk - 1));
      if (!keep) {
        release(s);
        s.size = size;
        s.base = static_cast<uint8_t*>(_aligned_malloc(size + Chunk, Chunk));
        s.data = s.base + (reinterpret_cast<uintptr_t>(gpu) & (Chunk - 1));
        s.clean = key ? static_cast<uint8_t*>(std::malloc(size)) : nullptr;
        if (!s.base || (key && !s.clean)) {  // no memory: let the game have the resource itself
          release(s);
          m_shadows.erase(id);
          return;
        }
        m_kept += key ? 2 * size : 0;
      }

      // READ and WRITE wait for the GPU, which may have written since the last map. With NO_OVERWRITE
      // the shadow is still good, unless it is new or the resource moved.
      if (type != D3D11_MAP_WRITE_DISCARD && (type != D3D11_MAP_WRITE_NO_OVERWRITE || !keep || s.gpu != gpu)) {
        copyFromUncached(s.data, gpu, size);
        if (s.clean)
          std::memcpy(s.clean, s.data, size);
      }

      s.gpu = gpu;
      s.mapped = true;
      s.writeBack = type != D3D11_MAP_READ;
      s.lastUse = ++m_clock;
      m_mapped += 1;
      s.full = type == D3D11_MAP_WRITE_DISCARD || !s.clean;
      m->pData = s.data;
    }

    /**
     * \brief Before Unmap: copies the shadow to the resource
     * \param [in] owner If set, partial updates of a buffer wait for flush. Keeps the memory alive until then.
     */
    void unmap(uint64_t key, const void* res, UINT sub, std::any owner = {}) {
      if (!m_mapped)
        return;
      unmap(key ? key : imageId(res, sub), std::move(owner));
    }

    /**
     * \brief Writes the waiting updates. Must run before the draws that use them leave the context.
     */
    void flush() {
      if (m_pending.empty())
        return;
      for (uint64_t id : m_pending) {
        auto it = m_shadows.find(id);
        if (it != m_shadows.end())
          writePending(it->second);
      }
      m_pending.clear();
    }

    /**
     * \brief Same for one buffer, before its memory is replaced or written by someone else
     */
    void flush(uint64_t key) {
      if (m_pending.empty())
        return;
      auto it = m_shadows.find(key);
      if (it != m_shadows.end())
        writePending(it->second);
    }

    bool active() const {
      return m_mapped != 0;
    }

  private:

    std::unordered_map<uint64_t, Shadow> m_shadows;
    std::vector<uint64_t> m_pending;  // may hold ids already written
    size_t   m_kept   = 0;
    uint32_t m_mapped = 0;
    uint64_t m_clock  = 0;

    static uint64_t imageId(const void* res, UINT sub) {
      // high bit set: never a cookie
      return (uint64_t(1) << 63) | ((uint64_t(reinterpret_cast<uintptr_t>(res)) << 12) ^ sub);
    }

    void unmap(uint64_t id, std::any owner = {}) {
      auto it = m_shadows.find(id);
      if (it == m_shadows.end() || !it->second.mapped)
        return;

      Shadow& s = it->second;

      if (s.writeBack) {
        if (s.full) {
          copyToUncached(s.gpu, s.data, s.size);
          if (s.clean)
            std::memcpy(s.clean, s.data, s.size);
        } else if (owner.has_value()) {
          if (!s.pending)
            m_pending.push_back(id);
          s.pending = true;
          s.keepAlive = std::move(owner);
        } else {
          writeChanges(s);
        }
      }

      s.mapped = false;
      m_mapped -= 1;

      if (!s.clean) {  // images: no shadow kept
        release(s);
        m_shadows.erase(it);
      } else if (m_kept > KeepBytes) {
        trim();
      }
    }

    void writeChanges(Shadow& s) {
      alignas(Chunk) uint8_t buf[2 * Chunk];
      uint8_t* tmp = buf + (reinterpret_cast<uintptr_t>(s.gpu) & (Chunk - 1));
      for (size_t i = 0; i < s.size; i += Chunk) {
        size_t n = std::min(Chunk, s.size - i);
        if (differs(s.data + i, s.clean + i, n)) {
          // The game may have it mapped again and be writing: clean must match what the resource got
          std::memcpy(tmp, s.data + i, n);
          copyToUncached(s.gpu + i, tmp, n);
          std::memcpy(s.clean + i, tmp, n);
        }
      }
    }

    void writePending(Shadow& s) {
      if (!s.pending)
        return;
      writeChanges(s);
      s.pending = false;
      s.keepAlive.reset();
    }

    // Drop the least recently used unmapped buffer shadows until under KeepBytes.
    void trim() {
      while (m_kept > KeepBytes) {
        auto victim = m_shadows.end();
        for (auto it = m_shadows.begin(); it != m_shadows.end(); it++) {
          if (!it->second.mapped && !it->second.pending && it->second.clean && (victim == m_shadows.end() || it->second.lastUse < victim->second.lastUse))
            victim = it;
        }
        if (victim == m_shadows.end())
          return;
        release(victim->second);
        m_shadows.erase(victim);
      }
    }

    void release(Shadow& s) {
      if (s.clean)
        m_kept -= 2 * s.size;
      if (s.base)
        _aligned_free(s.base);
      std::free(s.clean);
      s = Shadow();
    }

    // No memcmp for whole chunks: on ARM64EC it is a checked call into ucrtbase, once per 64 bytes
    static bool differs(const uint8_t* a, const uint8_t* b, size_t n) {
      if (n != Chunk)
        return std::memcmp(a, b, n) != 0;
      uint64_t x[Chunk / 8], y[Chunk / 8], diff = 0;
      std::memcpy(x, a, Chunk);
      std::memcpy(y, b, Chunk);
      for (size_t i = 0; i < Chunk / 8; i++)
        diff |= x[i] ^ y[i];
      return diff != 0;
    }

    // Volatile, or the compiler turns the loops into memcpy, which may do unaligned accesses
    static void copyToUncached(uint8_t* dst, const uint8_t* src, size_t n) {
      auto d = reinterpret_cast<uintptr_t>(dst);
      auto s = reinterpret_cast<uintptr_t>(src);
      if (!((d ^ s) & 7)) {
        for (; n && (d & 7); d++, s++, n--)
          *reinterpret_cast<volatile uint8_t*>(d) = *reinterpret_cast<const uint8_t*>(s);
        for (; n >= 8; d += 8, s += 8, n -= 8)
          *reinterpret_cast<volatile uint64_t*>(d) = *reinterpret_cast<const uint64_t*>(s);
      }
      for (; n; d++, s++, n--)
        *reinterpret_cast<volatile uint8_t*>(d) = *reinterpret_cast<const uint8_t*>(s);
    }

    static void copyFromUncached(uint8_t* dst, const uint8_t* src, size_t n) {
      auto d = reinterpret_cast<uintptr_t>(dst);
      auto s = reinterpret_cast<uintptr_t>(src);
      if (!((d ^ s) & 7)) {
        for (; n && (s & 7); d++, s++, n--)
          *reinterpret_cast<uint8_t*>(d) = *reinterpret_cast<const volatile uint8_t*>(s);
        for (; n >= 8; d += 8, s += 8, n -= 8)
          *reinterpret_cast<uint64_t*>(d) = *reinterpret_cast<const volatile uint64_t*>(s);
      }
      for (; n; d++, s++, n--)
        *reinterpret_cast<uint8_t*>(d) = *reinterpret_cast<const volatile uint8_t*>(s);
    }

  };

}

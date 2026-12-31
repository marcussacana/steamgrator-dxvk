#include <cstdio>
#include <cstring>

#include "dxvk_shader_cache.h"
#include "dxvk_shader_spill.h"

#include "../util/log/log.h"
#include "../util/util_env.h"
#include "../util/util_string.h"

namespace dxvk {

  DxvkShaderSpill::DxvkShaderSpill(
          std::string               directory,
          std::string               fileName,
          size_t                    memoryLimit,
          size_t                    segmentSize)
  : m_directory(std::move(directory)),
    m_path(m_directory + env::PlatformDirSlash + fileName),
    m_memoryLimit(memoryLimit),
    m_segmentSize(segmentSize),
    m_failed(m_directory.empty() || fileName.empty()) {
    // A killed process leaves its file behind
    if (!m_failed)
      removeFile();
  }


  DxvkShaderSpill::~DxvkShaderSpill() {
    if (m_file) {
      m_file = util::File();
      removeFile();
    }
  }


  DxvkShaderSpill::Entry DxvkShaderSpill::store(const void* code, size_t size) {
    auto bytes = reinterpret_cast<const uint8_t*>(code);

    Entry entry;
    entry.size = uint32_t(size);

    { std::unique_lock lock(m_mutex);
      size_t need = sizeof(Header) + size;

      bool spill = !m_failed
        && m_memoryUsed + size > m_memoryLimit
        && need <= m_segmentSize;

      if (spill && m_current != ~0u && m_segments[m_current].data.size() + need > m_segmentSize)
        spill = flushSegmentLocked();

      if (spill && m_current == ~0u)
        spill = beginSegmentLocked();

      if (spill) {
        auto& segment = m_segments[m_current];

        Header header = { Magic, ++m_nextId, entry.size, 0u };
        auto headerBytes = reinterpret_cast<const char*>(&header);

        entry.segment = m_current;
        entry.offset = uint32_t(segment.data.size());
        entry.id = header.id;

        segment.data.insert(segment.data.end(), headerBytes, headerBytes + sizeof(header));
        segment.data.insert(segment.data.end(), bytes, bytes + size);
        segment.live += 1u;

        m_live += 1u;
        return entry;
      }

      m_memoryUsed += size;
    }

    entry.data.assign(bytes, bytes + size);
    return entry;
  }


  bool DxvkShaderSpill::load(Entry& entry) {
    if (entry.segment == ~0u)
      return true;

    std::vector<uint8_t> data(sizeof(Header) + entry.size);

    std::unique_lock lock(m_mutex);
    auto& segment = m_segments[entry.segment];

    if (!segment.data.empty()) {
      std::memcpy(data.data(), segment.data.data() + entry.offset, data.size());
    } else {
      if (!m_file.read(uint64_t(entry.segment) * m_segmentSize + entry.offset, data.size(), data.data())) {
        Logger::err(str::format("Shader queue: failed to read ", m_path));
        return false;
      }
    }

    Header header;
    std::memcpy(&header, data.data(), sizeof(header));

    if (header.magic != Magic || header.id != entry.id || header.size != entry.size) {
      Logger::err(str::format("Shader queue: wrong data in ", m_path));
      return false;
    }

    // From here on this is one shader being converted, not a waiting one
    dropLocked(entry);
    m_memoryUsed += entry.size;
    lock.unlock();

    data.erase(data.begin(), data.begin() + sizeof(Header));
    entry.data = std::move(data);
    return true;
  }


  void DxvkShaderSpill::release(Entry& entry) {
    std::unique_lock lock(m_mutex);

    if (entry.segment != ~0u)
      dropLocked(entry);
    else
      m_memoryUsed -= entry.size;

    lock.unlock();
    entry = Entry();
  }


  size_t DxvkShaderSpill::segmentCount() {
    std::unique_lock lock(m_mutex);
    return m_segments.size();
  }


  bool DxvkShaderSpill::openLocked() {
    if (m_file)
      return true;

    auto flags = util::FileFlags(
      util::FileFlag::AllowRead,
      util::FileFlag::AllowWrite,
      util::FileFlag::Truncate,
      util::FileFlag::Exclusive);

    if (!m_file.open(m_path, flags)) {
      env::createDirectory(m_directory);

      if (!m_file.open(m_path, flags)) {
        Logger::warn(str::format("Shader queue: cannot create ", m_path, ", keeping everything in memory"));
        m_failed = true;
        return false;
      }
    }

    if (!m_logged)
      Logger::info(str::format("Shader queue: over ", m_memoryLimit >> 20u, " MiB waiting, the rest goes to ", m_path));

    m_logged = true;
    return true;
  }


  bool DxvkShaderSpill::beginSegmentLocked() {
    if (!openLocked())
      return false;

    uint32_t count = uint32_t(m_segments.size());
    uint32_t start = m_nextSegment;

    for (uint32_t i = 0u; i < count && m_current == ~0u; i++) {
      uint32_t index = (start + i) % count;

      if (!m_segments[index].live)
        m_current = index;
    }

    if (m_current == ~0u) {
      m_current = count;
      m_segments.emplace_back();
    }

    m_nextSegment = m_current + 1u;
    m_segments[m_current].data.reserve(m_segmentSize);
    return true;
  }


  bool DxvkShaderSpill::flushSegmentLocked() {
    auto& segment = m_segments[m_current];

    // Everything in it was read already, fill it again
    if (!segment.live) {
      segment.data.clear();
      return true;
    }

    // Always whole segments, so that the file has no holes
    segment.data.resize(m_segmentSize);

    bool status = m_file.write(uint64_t(m_current) * m_segmentSize, m_segmentSize, segment.data.data());
    m_current = ~0u;

    if (!status) {
      // The segment stays in memory until it is read
      Logger::warn(str::format("Shader queue: failed to write ", m_path, ", keeping the rest in memory"));
      m_failed = true;
      return false;
    }

    segment.data = std::vector<char>();

    return true;
  }


  void DxvkShaderSpill::dropLocked(Entry& entry) {
    auto& segment = m_segments[entry.segment];
    segment.live -= 1u;

    if (!segment.live && entry.segment != m_current)
      segment.data = std::vector<char>();

    entry.segment = ~0u;

    if (!(--m_live)) {
      m_segments.clear();
      m_current = ~0u;
      m_nextSegment = 0u;

      m_file = util::File();
      removeFile();
    }
  }


  void DxvkShaderSpill::removeFile() {
#ifdef _WIN32
    DeleteFileW(str::topath(m_path.c_str()).c_str());
#else
    std::remove(m_path.c_str());
#endif
  }


  DxvkShaderSpill& DxvkShaderSpill::getInstance() {
    // Never destroyed, shaders may outlive any static object
    static DxvkShaderSpill* s_instance = [] {
      auto paths = DxvkShaderCache::getDefaultFilePaths();
      return new DxvkShaderSpill(paths.directory,
        paths.binFile.empty() ? std::string() : paths.binFile + ".queue");
    } ();

    return *s_instance;
  }

}

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../util/thread.h"
#include "../util/util_file.h"

namespace dxvk {

  /**
   * \brief Shader code waiting for conversion
   *
   * Games may create thousands of shaders long before the workers get to
   * them. What is over the memory limit waits in a temporary file, whose
   * segments are used again once everything in them was read.
   */
  class DxvkShaderSpill {

  public:

    static constexpr size_t DefaultMemoryLimit = size_t(100u) << 20u;
    static constexpr size_t DefaultSegmentSize = size_t(1u) << 20u;

    struct Entry {
      std::vector<uint8_t> data;
      uint32_t segment = ~0u;
      uint32_t offset = 0u;
      uint32_t size = 0u;
      uint32_t id = 0u;
    };

    DxvkShaderSpill(
            std::string               directory,
            std::string               fileName,
            size_t                    memoryLimit = DefaultMemoryLimit,
            size_t                    segmentSize = DefaultSegmentSize);

    ~DxvkShaderSpill();

    Entry store(const void* code, size_t size);

    /// Brings the code back into entry.data. Can only fail on a read error.
    bool load(Entry& entry);

    void release(Entry& entry);

    /// Segments in the file, for tests
    size_t segmentCount();

    static DxvkShaderSpill& getInstance();

  private:

    struct Header {
      uint32_t magic;
      uint32_t id;
      uint32_t size;
      uint32_t reserved;
    };

    static constexpr uint32_t Magic = 0x51485353u; // SSHQ

    struct Segment {
      uint32_t live = 0u;
      /// Only set while the segment is not in the file
      std::vector<char> data;
    };

    std::string           m_directory;
    std::string           m_path;
    size_t                m_memoryLimit;
    size_t                m_segmentSize;

    dxvk::mutex           m_mutex;
    util::File            m_file;
    std::vector<Segment>  m_segments;
    uint32_t              m_current = ~0u;
    uint32_t              m_nextSegment = 0u;
    uint32_t              m_nextId = 0u;
    uint64_t              m_live = 0u;
    size_t                m_memoryUsed = 0u;
    bool                  m_failed = false;
    bool                  m_logged = false;

    bool openLocked();

    bool beginSegmentLocked();

    bool flushSegmentLocked();

    void dropLocked(Entry& entry);

    void removeFile();

  };

}

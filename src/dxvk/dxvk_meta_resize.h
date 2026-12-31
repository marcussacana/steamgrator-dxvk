#pragma once

#include <array>

#include "dxvk_include.h"
#include "dxvk_descriptor.h"
#include "dxvk_pipelayout.h"

namespace dxvk {

  class DxvkDevice;

  /**
   * \brief Region of a resize operation
   *
   * A texel center \c p of the destination level reads
   * the source at \c p * scale + bias, in source texels.
   */
  struct DxvkImageResizeRegion {
    VkOffset3D dstOffset = { };
    VkExtent3D dstExtent = { };
    std::array<float, 2> scale = { };
    std::array<float, 2> bias = { };
    std::array<float, 2> lo = { };
    std::array<float, 2> hi = { };
    /// Keep the destination where the source position is outside of lo and hi
    bool keepOutside = false;
  };


  /**
   * \brief Push data layout for the resize shader
   */
  struct DxvkMetaResizePushConstants {
    VkDeviceAddress blockVa = 0u;
    std::array<float, 2> scale = { };
    std::array<float, 2> bias = { };
    std::array<float, 2> lo = { };
    std::array<float, 2> hi = { };
    VkOffset2D dstOffset = { };
    VkExtent2D dstExtent = { };
    uint32_t samplerIndex = 0u;
    uint32_t isSrgb = 0u;
    uint32_t isOldSrgb = 0u;
    uint32_t keepOutside = 0u;
  };


  /**
   * \brief Pipelines that resize block-compressed images
   */
  class DxvkMetaResizeObjects {

  public:

    DxvkMetaResizeObjects(DxvkDevice* device);
    ~DxvkMetaResizeObjects();

    /**
     * \brief Queries the block type that the shader writes for a format
     *
     * \param [in] format Image format
     * \returns 1 to 7 for BC1 to BC7, 0 if the format is not supported
     */
    static uint32_t getMode(VkFormat format);

    /**
     * \brief Queries linear and sRGB formats with the block type of a format
     */
    static std::pair<VkFormat, VkFormat> getFormats(VkFormat format);

    const DxvkPipelineLayout* getLayout() const {
      return m_layout;
    }

    VkPipeline getPipeline(uint32_t mode);

  private:

    DxvkDevice* m_device = nullptr;

    const DxvkPipelineLayout* m_layout = nullptr;

    dxvk::mutex m_mutex;
    std::array<VkPipeline, 8> m_pipelines = { };

  };

}

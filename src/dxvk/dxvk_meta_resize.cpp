#include "dxvk_device.h"
#include "dxvk_meta_resize.h"

#include <dxvk_resize_bc.h>

namespace dxvk {

  DxvkMetaResizeObjects::DxvkMetaResizeObjects(DxvkDevice* device)
  : m_device(device) {
    std::array<DxvkDescriptorSetLayoutBinding, 2> bindings = {{
      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u, VK_SHADER_STAGE_COMPUTE_BIT },
      { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u, VK_SHADER_STAGE_COMPUTE_BIT },
    }};

    m_layout = m_device->createBuiltInPipelineLayout(DxvkPipelineLayoutFlag::UsesSamplerHeap,
      VK_SHADER_STAGE_COMPUTE_BIT, sizeof(DxvkMetaResizePushConstants), bindings.size(), bindings.data());
  }


  DxvkMetaResizeObjects::~DxvkMetaResizeObjects() {
    auto vk = m_device->vkd();

    for (auto pipeline : m_pipelines)
      vk->vkDestroyPipeline(vk->device(), pipeline, nullptr);
  }


  uint32_t DxvkMetaResizeObjects::getMode(VkFormat format) {
    switch (format) {
      case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
      case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        return 1u;

      case VK_FORMAT_BC3_UNORM_BLOCK:
      case VK_FORMAT_BC3_SRGB_BLOCK:
        return 3u;

      case VK_FORMAT_BC4_UNORM_BLOCK:
        return 4u;

      case VK_FORMAT_BC5_UNORM_BLOCK:
        return 5u;

      case VK_FORMAT_BC7_UNORM_BLOCK:
      case VK_FORMAT_BC7_SRGB_BLOCK:
        return 7u;

      default:
        return 0u;
    }
  }


  std::pair<VkFormat, VkFormat> DxvkMetaResizeObjects::getFormats(VkFormat format) {
    switch (getMode(format)) {
      case 1u: return { VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_SRGB_BLOCK };
      case 3u: return { VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC3_SRGB_BLOCK };
      case 7u: return { VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC7_SRGB_BLOCK };
      default: return { format, format };
    }
  }


  VkPipeline DxvkMetaResizeObjects::getPipeline(uint32_t mode) {
    std::lock_guard lock(m_mutex);

    VkPipeline& pipeline = m_pipelines.at(mode);

    if (!pipeline) {
      VkSpecializationMapEntry specMap = { 0u, 0u, sizeof(mode) };

      VkSpecializationInfo specInfo = { };
      specInfo.mapEntryCount = 1u;
      specInfo.pMapEntries = &specMap;
      specInfo.dataSize = sizeof(mode);
      specInfo.pData = &mode;

      util::DxvkBuiltInShaderStage shader(dxvk_resize_bc, &specInfo);
      pipeline = m_device->createBuiltInComputePipeline(m_layout, shader);
    }

    return pipeline;
  }

}

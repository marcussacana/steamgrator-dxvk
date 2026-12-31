#pragma once

#include "../dxvk/dxvk_context.h"
#include "../dxvk/dxvk_device.h"

#include "d3d11_include.h"

// Also declared in vkd3d-proton, libs/vkd3d/local_share.c
struct SteamgratorSharedTexture {
  UINT        Width;
  UINT        Height;
  DXGI_FORMAT Format;
  UINT        BindFlags;
  UINT64      Size;
};

namespace dxvk {

  struct D3D11_COMMON_TEXTURE_DESC;

  /**
   * \brief Shared texture without driver support
   *
   * For drivers that can't export memory (Switch 2). The texture is copied to system
   * memory whenever it changes, and D3D12 in the same process reads it from there.
   * shortcut: one way (D3D11 to D3D12), one 2D subresource, legacy handles only,
   * replace with VK_KHR_external_memory_win32 once the driver has it.
   */
  class D3D11LocalShare : public RcObject {

  public:

    D3D11LocalShare(
            DxvkDevice*                 pDevice,
      const D3D11_COMMON_TEXTURE_DESC&  Desc,
      const Rc<DxvkImage>&              Image,
            VkFormat                    PackedFormat);

    static bool IsSupported(
            DxvkDevice*                 pDevice,
      const D3D11_COMMON_TEXTURE_DESC&  Desc,
            VkFormat                    PackedFormat);

    static std::vector<Rc<D3D11LocalShare>> GetAll(DxvkDevice* pDevice);

    static Rc<D3D11LocalShare> Find(HANDLE Handle);

    HANDLE Register();

    void Unregister();

    HANDLE GetHandle() const {
      return m_handle;
    }

    // Runs on the CS thread
    void CopyIfChanged(DxvkContext* ctx);

    UINT64 Read(UINT64 Seen, void* pData, UINT64 Size) const;

    void GetDesc(SteamgratorSharedTexture* pDesc) const;

  private:

    DxvkDevice*           m_device;
    Rc<DxvkImage>         m_image;
    Rc<DxvkBuffer>        m_buffer;
    VkFormat              m_packedFormat;
    DXGI_FORMAT           m_format;
    UINT                  m_bindFlags;
    HANDLE                m_handle = nullptr;
    std::atomic<UINT64>   m_generation = { 0u };

  };

}

#include "d3d11_local_share.h"
#include "d3d11_texture.h"

namespace dxvk {

  static dxvk::mutex g_mutex;
  static std::unordered_map<HANDLE, Rc<D3D11LocalShare>> g_shares;
  static uint32_t g_nextId = 0u;


  D3D11LocalShare::D3D11LocalShare(
          DxvkDevice*                 pDevice,
    const D3D11_COMMON_TEXTURE_DESC&  Desc,
    const Rc<DxvkImage>&              Image,
          VkFormat                    PackedFormat)
  : m_device(pDevice), m_image(Image), m_packedFormat(PackedFormat),
    m_format(Desc.Format), m_bindFlags(Desc.BindFlags) {
    DxvkBufferCreateInfo info;
    info.size   = util::computeImageDataSize(PackedFormat, Image->info().extent);
    info.usage  = VK_BUFFER_USAGE_TRANSFER_DST_BIT
                | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;
    info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT
                | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                | VK_PIPELINE_STAGE_HOST_BIT;
    info.access = VK_ACCESS_TRANSFER_WRITE_BIT
                | VK_ACCESS_SHADER_WRITE_BIT
                | VK_ACCESS_HOST_READ_BIT;
    info.debugName = "Shared texture copy";

    m_buffer = pDevice->createBuffer(info,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
      VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  }


  bool D3D11LocalShare::IsSupported(
          DxvkDevice*                 pDevice,
    const D3D11_COMMON_TEXTURE_DESC&  Desc,
          VkFormat                    PackedFormat) {
    constexpr UINT SharingFlags = D3D11_RESOURCE_MISC_SHARED
      | D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

    return !pDevice->features().khrExternalMemoryWin32
        && (Desc.MiscFlags & SharingFlags) == D3D11_RESOURCE_MISC_SHARED
        && Desc.Depth == 1u && Desc.MipLevels == 1u && Desc.ArraySize == 1u
        && Desc.SampleDesc.Count == 1u
        && !(lookupFormatInfo(PackedFormat)->aspectMask & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT));
  }


  std::vector<Rc<D3D11LocalShare>> D3D11LocalShare::GetAll(DxvkDevice* pDevice) {
    std::vector<Rc<D3D11LocalShare>> result;
    std::lock_guard lock(g_mutex);

    for (const auto& [handle, share] : g_shares) {
      if (share->m_device == pDevice)
        result.push_back(share);
    }

    return result;
  }


  Rc<D3D11LocalShare> D3D11LocalShare::Find(HANDLE Handle) {
    std::lock_guard lock(g_mutex);
    auto entry = g_shares.find(Handle);
    return entry != g_shares.end() ? entry->second : nullptr;
  }


  HANDLE D3D11LocalShare::Register() {
    std::lock_guard lock(g_mutex);
    // Looks like a D3DKMT global handle, that's what GetSharedHandle returns on Windows
    m_handle = reinterpret_cast<HANDLE>(uintptr_t(0xc5000002u + ((g_nextId++ & 0x3fffffu) << 2)));
    g_shares.insert_or_assign(m_handle, this);
    return m_handle;
  }


  void D3D11LocalShare::Unregister() {
    std::lock_guard lock(g_mutex);
    g_shares.erase(m_handle);
  }


  void D3D11LocalShare::CopyIfChanged(DxvkContext* ctx) {
    // The first copy has what was written before the application asked for the handle
    if (m_generation.load() && !m_image->isInUse(DxvkAccess::Write))
      return;

    VkImageSubresourceLayers subresource = { lookupFormatInfo(m_packedFormat)->aspectMask, 0u, 0u, 1u };

    ctx->copyImageToBuffer(m_buffer, 0u, 0u, 0u, m_packedFormat,
      m_image, subresource, VkOffset3D { 0, 0, 0 }, m_image->info().extent);

    // After the copy is tracked, so that a reader seeing the new number also sees the buffer in use
    m_generation.fetch_add(1u, std::memory_order_release);
  }


  UINT64 D3D11LocalShare::Read(UINT64 Seen, void* pData, UINT64 Size) const {
    UINT64 generation = m_generation.load(std::memory_order_acquire);

    if (generation == Seen || Size < m_buffer->info().size || m_buffer->isInUse(DxvkAccess::Write))
      return Seen;

    std::memcpy(pData, m_buffer->mapPtr(0), m_buffer->info().size);
    return generation;
  }


  void D3D11LocalShare::GetDesc(SteamgratorSharedTexture* pDesc) const {
    pDesc->Width = m_image->info().extent.width;
    pDesc->Height = m_image->info().extent.height;
    pDesc->Format = m_format;
    pDesc->BindFlags = m_bindFlags;
    pDesc->Size = m_buffer->info().size;
  }

}


extern "C" BOOL __cdecl SteamgratorSharedTextureGetDesc(HANDLE hShared, SteamgratorSharedTexture* pDesc) {
  auto share = dxvk::D3D11LocalShare::Find(hShared);

  if (share == nullptr)
    return FALSE;

  share->GetDesc(pDesc);
  return TRUE;
}


extern "C" UINT64 __cdecl SteamgratorSharedTextureRead(HANDLE hShared, UINT64 Seen, void* pData, UINT64 Size) {
  auto share = dxvk::D3D11LocalShare::Find(hShared);
  return share != nullptr ? share->Read(Seen, pData, Size) : Seen;
}

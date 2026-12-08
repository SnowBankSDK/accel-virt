#include "executor/shim/d3d9_vulkan_lane.hpp"

#include "core/support/scope_exit.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/shim/d3d_headers.hpp"

namespace av {

namespace {

VkImageAspectFlags aspects_of(VkFormat format)
{
    AV_SCOPE("aspects_of");
    switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

// GetSurfaceLevel and GetCubeMapSurface hand back the one surface object each subresource keeps.
bool is_surface(IDirect3DSurface9 *candidate, const IDirect3DSurface9 *surface)
{
    AV_SCOPE("is_surface");
    if (candidate == nullptr) return false;
    candidate->Release();
    return candidate == surface;
}

bool level_of(IDirect3DTexture9 &texture, const IDirect3DSurface9 *surface, uint32_t &level)
{
    AV_SCOPE("level_of");
    for (level = 0u; level < texture.GetLevelCount(); level++) {
        IDirect3DSurface9 *candidate = nullptr;
        if (SUCCEEDED(texture.GetSurfaceLevel(level, &candidate)) && is_surface(candidate, surface)) return true;
    }
    return false;
}

bool face_of(IDirect3DCubeTexture9 &cube, const IDirect3DSurface9 *surface, uint32_t &level, uint32_t &face)
{
    AV_SCOPE("face_of");
    constexpr uint32_t faces = 6u;
    for (face = 0u; face < faces; face++)
        for (level = 0u; level < cube.GetLevelCount(); level++) {
            IDirect3DSurface9 *candidate = nullptr;
            if (SUCCEEDED(cube.GetCubeMapSurface(static_cast<D3DCUBEMAP_FACES>(face), level, &candidate)) &&
                is_surface(candidate, surface))
                return true;
        }
    return false;
}

}

D3d9VulkanLane::D3d9VulkanLane() : device_(nullptr), interop_(nullptr)
{
    AV_SCOPE("D3d9VulkanLane::D3d9VulkanLane");
}

D3d9VulkanLane::~D3d9VulkanLane()
{
    AV_SCOPE("D3d9VulkanLane::~D3d9VulkanLane");
    release();
}

bool D3d9VulkanLane::connect(IDirect3DDevice9 *device)
{
    AV_SCOPE("D3d9VulkanLane::connect");
    if (interop_ != nullptr) return device == device_;
    if (device == nullptr) return false;
    ID3D9VkInteropDevice *interop = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(ID3D9VkInteropDevice), reinterpret_cast<void **>(&interop))))
        return false;
    VkInstance       instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice         vulkan = VK_NULL_HANDLE;
    interop->GetVulkanHandles(&instance, &physical, &vulkan);
    interop_ = interop;
    device_ = device;
    queue_.borrow(interop);
    if (table_.load(instance, physical, vulkan) && table_.interoperates() && work_.open(table_, queue_)) return true;
    release();
    return false;
}

bool D3d9VulkanLane::connected() const
{
    AV_SCOPE("D3d9VulkanLane::connected");
    return work_.opened();
}

IDirect3DDevice9 *D3d9VulkanLane::device() const
{
    AV_SCOPE("D3d9VulkanLane::device");
    return device_;
}

void D3d9VulkanLane::release()
{
    AV_SCOPE("D3d9VulkanLane::release");
    work_.close();
    table_.forget();
    queue_.borrow(nullptr);
    if (interop_ != nullptr) interop_->Release();
    interop_ = nullptr;
    device_ = nullptr;
}

const VulkanDeviceTable &D3d9VulkanLane::table() const
{
    AV_SCOPE("D3d9VulkanLane::table");
    return table_;
}

QueueWork &D3d9VulkanLane::work()
{
    AV_SCOPE("D3d9VulkanLane::work");
    return work_;
}

bool D3d9VulkanLane::surface_image(IDirect3DSurface9 *surface, VkImage &image, VkImageLayout &layout,
                                   VkImageSubresourceLayers &subresource, VkFormat &format)
{
    AV_SCOPE("D3d9VulkanLane::surface_image");
    image = VK_NULL_HANDLE;
    layout = VK_IMAGE_LAYOUT_UNDEFINED;
    format = VK_FORMAT_UNDEFINED;
    if (!connected() || surface == nullptr || !subresource_of(surface, subresource)) return false;
    ID3D9VkInteropTexture *texture = nullptr;
    if (FAILED(surface->QueryInterface(__uuidof(ID3D9VkInteropTexture), reinterpret_cast<void **>(&texture))))
        return false;
    ScopeExit         release_texture([texture] { texture->Release(); });
    VkImageCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    if (FAILED(texture->GetVulkanImageInfo(&image, &layout, &info)) || image == VK_NULL_HANDLE ||
        subresource.mipLevel >= info.mipLevels || subresource.baseArrayLayer >= info.arrayLayers)
        return false;
    format = info.format;
    subresource.aspectMask = aspects_of(format);
    const VkImageSubresourceRange named = {subresource.aspectMask, subresource.mipLevel, 1u, subresource.baseArrayLayer,
                                           1u};
    interop_->TransitionTextureLayout(texture, &named, layout, layout);
    return true;
}

// A surface of a texture names one level, and of a cube one face of one level; any other surface is its own image.
bool D3d9VulkanLane::subresource_of(IDirect3DSurface9 *surface, VkImageSubresourceLayers &subresource) const
{
    AV_SCOPE("D3d9VulkanLane::subresource_of");
    subresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    IDirect3DTexture9 *texture = nullptr;
    if (SUCCEEDED(surface->GetContainer(__uuidof(IDirect3DTexture9), reinterpret_cast<void **>(&texture))) &&
        texture != nullptr) {
        ScopeExit release_texture([texture] { texture->Release(); });
        return level_of(*texture, surface, subresource.mipLevel);
    }
    IDirect3DCubeTexture9 *cube = nullptr;
    if (SUCCEEDED(surface->GetContainer(__uuidof(IDirect3DCubeTexture9), reinterpret_cast<void **>(&cube))) &&
        cube != nullptr) {
        ScopeExit release_cube([cube] { cube->Release(); });
        return face_of(*cube, surface, subresource.mipLevel, subresource.baseArrayLayer);
    }
    return true;
}

}

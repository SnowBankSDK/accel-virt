#include "executor/shim/exportable_images.hpp"

#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/owned_fd.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/dxvk_vulkan_device.hpp"
#include "executor/shim/exported_image_layout.hpp"
#include "executor/shim/gl_texture_modifiers.hpp"
#include "executor/shim/vkd3d_image_export.hpp"
#include "proto/vulkan/exportable_image_info.hpp"

#include <stdio.h>

namespace av {

namespace {
constexpr GUID image_data = {0x5e1b7c42, 0x93d0, 0x4f6a, {0x8c, 0x2e, 0x71, 0x0b, 0xd4, 0x96, 0x3a, 0x58}};
constexpr GUID twin_data = {0x2f9d4a16, 0x7be3, 0x4c81, {0x95, 0x0a, 0xe3, 0x6c, 0x18, 0xb7, 0x4d, 0x20}};
constexpr uint64_t drm_format_mod_linear = 0u;
constexpr uint64_t drm_format_mod_invalid = 0x00ffffffffffffffull;
constexpr uint32_t most_tilings = 16u;

}

ExportableImages::ExportableImages(DxvkVulkanDevice &vulkan, DriverLog &lines)
    : vulkan_(vulkan), gl_(nullptr), heap_(), images_(heap_), twins_(heap_), twin_refused_(false), retired_(0u), lines_(lines)
{
    AV_SCOPE("ExportableImages::ExportableImages");
}

ExportableImages::~ExportableImages()
{
    AV_SCOPE("ExportableImages::~ExportableImages");
    release();
}

void ExportableImages::lay_out_for(const GlTextureModifiers *gl)
{
    AV_SCOPE("ExportableImages::lay_out_for");
    gl_ = gl;
}

ID3D11Texture2D *ExportableImages::import(Vkd3dImageExport &image, const SharedPayload &memory,
                                         const D3D11_TEXTURE2D_DESC1 &desc)
{
    AV_SCOPE("ExportableImages::import");
    const auto refuse = [this](const char *why) { lines_.name("an image cannot be imported:", why); };
    collect();
    const bool whole = memory.held() && image.described();
    if (!whole || !vulkan_.connected()) {
        refuse(!whole ? "the export is part of an allocation" : "DXVK's Vulkan device is not reached");
        return nullptr;
    }
    ExportableImage *const made = record();
    if (made == nullptr) return nullptr;
    VulkanImage &made_image = made->image();
    if (!made_image.create(vulkan_.table(), image.image())) {
        refuse("vkCreateImage refused vkd3d-proton's description");
        discard(*made);
        return nullptr;
    }
    const VkMemoryRequirements needs = made_image.requirements();
    if (needs.size > image.size() || (needs.memoryTypeBits & (1u << image.memory_type())) == 0u) {
        LogLine(lines_)
            .text("an image cannot be imported: it needs ")
            .number(needs.size)
            .text(" bytes of types ")
            .hex(needs.memoryTypeBits, 8u)
            .text(", and vkd3d-proton gave ")
            .number(image.size())
            .text(" of type ")
            .number(image.memory_type())
            .write();
        discard(*made);
        return nullptr;
    }
    const uint32_t type = image.memory_type();
    if (!made_image.bind_payload(memory, image.size(), type < VK_MAX_MEMORY_TYPES ? 1u << type : 0u)) {
        refuse("vkd3d-proton's memory was not imported into DXVK's device and bound");
        discard(*made);
        return nullptr;
    }
    return wrap(*made, drm_format_mod_invalid, desc);
}

ID3D11Texture2D *ExportableImages::adopt(OwnedFd &descriptor, const D3D11_TEXTURE2D_DESC1 &desc)
{
    AV_SCOPE("ExportableImages::adopt");
    const ExportableImageInfo described(desc.Width, desc.Height, desc.MipLevels, desc.ArraySize,
                                        desc.SampleDesc.Count, static_cast<uint32_t>(desc.Format), desc.BindFlags);
    return adopt_laid_out(descriptor, described, drm_format_mod_linear, desc);
}

ID3D11Texture2D *ExportableImages::adopt(OwnedFd &descriptor, const D3D11_TEXTURE2D_DESC1 &desc, uint64_t modifier,
                                         uint64_t offset, uint64_t pitch)
{
    AV_SCOPE("ExportableImages::adopt");
    const ExportableImageInfo described(desc.Width, desc.Height, desc.MipLevels, desc.ArraySize,
                                        desc.SampleDesc.Count, static_cast<uint32_t>(desc.Format), desc.BindFlags,
                                        modifier, offset, pitch);
    return adopt_laid_out(descriptor, described, modifier, desc);
}

ID3D11Texture2D *ExportableImages::adopt_laid_out(OwnedFd &descriptor, const ExportableImageInfo &described,
                                                  uint64_t modifier, const D3D11_TEXTURE2D_DESC1 &desc)
{
    AV_SCOPE("ExportableImages::adopt_laid_out");
    if (!descriptor.held() || !described.supported() || !vulkan_.connected()) return nullptr;
    collect();
    ExportableImage *const made = record();
    if (made == nullptr) return nullptr;
    if (!made->image().import_dma_buf(vulkan_.table(), described.info(), descriptor)) {
        lines_.name("an image cannot be imported:", "the dma-buf was not imported");
        discard(*made);
        return nullptr;
    }
    return wrap(*made, modifier, desc);
}

ID3D11Texture2D *ExportableImages::make_rows(const D3D11_TEXTURE2D_DESC1 &desc)
{
    AV_SCOPE("ExportableImages::make_rows");
    const ExportableImageInfo described(desc.Width, desc.Height, desc.MipLevels, desc.ArraySize,
                                        desc.SampleDesc.Count, static_cast<uint32_t>(desc.Format), desc.BindFlags);
    if (!described.supported() || !vulkan_.connected() || !vulkan_.table().supports_exportable(described.info()))
        return nullptr;
    collect();
    ExportableImage *const made = record();
    if (made == nullptr) return nullptr;
    VulkanImage &image = made->image();
    if (!image.create(vulkan_.table(), described.info()) ||
        !image.bind_exportable(vulkan_.table().raw_memory_type(image.requirements().memoryTypeBits))) {
        discard(*made);
        return nullptr;
    }
    return wrap(*made, drm_format_mod_linear, desc);
}

ID3D11Texture2D *ExportableImages::make_tiled(const D3D11_TEXTURE2D_DESC1 &desc)
{
    AV_SCOPE("ExportableImages::make_tiled");
    const ExportableImageInfo rows(desc.Width, desc.Height, desc.MipLevels, desc.ArraySize, desc.SampleDesc.Count,
                                   static_cast<uint32_t>(desc.Format), desc.BindFlags);
    if (!rows.supported() || !vulkan_.connected()) return nullptr;
    uint64_t       tilings[most_tilings] = {};
    const uint32_t count = vulkan_.table().tiled_modifiers(rows.info(), tilings, most_tilings);
    if (count == 0u) return make_rows(desc);
    // A shared texture may be opened by this GPU's GL, which reads a dma-buf as a 2D texture only in the layouts its
    // EGL display lists for every target: among DXVK's layouts those come first, and with none in common the GL is
    // refused the share and every other consumer still reads it.
    uint64_t       readable[most_tilings] = {};
    const uint32_t common =
        gl_ != nullptr ? gl_->common(static_cast<uint32_t>(desc.Format), tilings, count, readable) : 0u;
    const ExportableImageInfo described(desc.Width, desc.Height, desc.MipLevels, desc.ArraySize,
                                        desc.SampleDesc.Count, static_cast<uint32_t>(desc.Format), desc.BindFlags,
                                        common != 0u ? readable : tilings, common != 0u ? common : count);
    collect();
    ExportableImage *const made = record();
    if (made == nullptr) return nullptr;
    VulkanImage &image = made->image();
    const bool   bound = image.make_exportable(vulkan_.table(), described.info());
    const uint64_t modifier = bound ? image.modifier() : drm_format_mod_invalid;
    if (modifier == drm_format_mod_invalid) {
        discard(*made);
        return make_rows(desc);
    }
    return wrap(*made, modifier, desc);
}

// The layout an importer reads the texture's memory in: its modifier, and the offset and pitch of its one plane.
bool ExportableImages::shape(ID3D11Texture2D *texture, SharedImageShape &shape)
{
    AV_SCOPE("ExportableImages::shape");
    shape = SharedImageShape();
    const ExportableImage *const made = image_of(texture);
    if (made == nullptr || made->modifier() == drm_format_mod_invalid) return false;
    D3D11_TEXTURE2D_DESC desc = {};
    texture->GetDesc(&desc);
    if (desc.MipLevels != 1u || desc.ArraySize != 1u || desc.SampleDesc.Count != 1u) return false;
    const VkSubresourceLayout laid = made->image().row_layout();
    if (laid.rowPitch == 0u || laid.rowPitch > UINT32_MAX) return false;
    shape = SharedImageShape(desc.Width, desc.Height, static_cast<uint32_t>(desc.Format),
                             static_cast<uint32_t>(laid.rowPitch), made->modifier(), laid.offset, desc.BindFlags);
    return true;
}

bool ExportableImages::carry(ID3D11Texture2D *texture, OwnedFd &descriptor, uint64_t &modifier, uint64_t &offset,
                             uint64_t &pitch)
{
    AV_SCOPE("ExportableImages::carry");
    descriptor.close();
    const ExportableImage *const made = image_of(texture);
    if (made == nullptr || made->modifier() == drm_format_mod_invalid || !made->image().export_dma_buf(descriptor))
        return false;
    const VkSubresourceLayout laid = made->image().row_layout();
    modifier = made->modifier();
    offset = laid.offset;
    pitch = laid.rowPitch;
    return true;
}

bool ExportableImages::export_memory(ID3D11Texture2D *texture, SharedPayload &payload)
{
    AV_SCOPE("ExportableImages::export_memory");
    payload.drop();
    const ExportableImage *const made = image_of(texture);
    return made != nullptr && made->modifier() != drm_format_mod_invalid && made->image().share(payload);
}

bool ExportableImages::export_image(ID3D11Texture2D *texture, AvExportedImage &image)
{
    AV_SCOPE("ExportableImages::export_image");
    image = AvExportedImage{-1, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    const ExportableImage *const made = image_of(texture);
    if (made == nullptr || made->modifier() == drm_format_mod_invalid) return false;
    D3D11_TEXTURE2D_DESC described = {};
    texture->GetDesc(&described);
    const ExportedImageLayout layout(made->image(), described.Width, described.Height,
                                     static_cast<uint32_t>(described.Format), made->modifier());
    OwnedFd memory;
    if (!made->image().export_dma_buf(memory) || !layout.describe(memory.fd(), image)) return false;
    static_cast<void>(memory.take());
    return true;
}

bool ExportableImages::export_twin(ID3D11Texture2D *texture, AvExportedImage &image)
{
    AV_SCOPE("ExportableImages::export_twin");
    image = AvExportedImage{-1, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    SystemMemoryTwin *twin = twin_of(texture);
    if (twin == nullptr) twin = make_twin(texture);
    if (twin != nullptr && twin->describe(image)) return true;
    image.reserved = AV_EXPORT_UNAVAILABLE;
    return false;
}

bool ExportableImages::refresh_twin(ID3D11DeviceContext4 *context, ID3D11Texture2D *texture, uint64_t writes)
{
    AV_SCOPE("ExportableImages::refresh_twin");
    SystemMemoryTwin *const twin = twin_of(texture);
    if (twin == nullptr) return false;
    twin->copy_from(context, texture, writes);
    return true;
}

void ExportableImages::collect()
{
    AV_SCOPE("ExportableImages::collect");
    if (__atomic_exchange_n(&retired_, 0u, __ATOMIC_ACQ_REL) == 0u) return;
    vulkan_.idle();
    images_.destroy_if([](const ExportableImage &image) {
        if (!image.retired()) return false;
        const_cast<ExportableImage &>(image).free();
        return true;
    });
    twins_.destroy_if([](const SystemMemoryTwin &twin) {
        if (!twin.retired()) return false;
        const_cast<SystemMemoryTwin &>(twin).free();
        return true;
    });
}

void ExportableImages::release()
{
    AV_SCOPE("ExportableImages::release");
    if (images_.live() == 0u && twins_.live() == 0u) return;
    vulkan_.idle();
    images_.destroy_if([](const ExportableImage &image) {
        const_cast<ExportableImage &>(image).free();
        return true;
    });
    twins_.destroy_if([](const SystemMemoryTwin &twin) {
        const_cast<SystemMemoryTwin &>(twin).free();
        return true;
    });
    __atomic_store_n(&retired_, 0u, __ATOMIC_RELEASE);
}

void ExportableImages::retired()
{
    AV_SCOPE("ExportableImages::retired");
    __atomic_fetch_add(&retired_, 1u, __ATOMIC_ACQ_REL);
}

void ExportableImages::report(StateWriter &writer) const
{
    AV_SCOPE("ExportableImages::report");
    uint32_t waiting = 0u;
    images_.for_each([&waiting](const ExportableImage &image) {
        if (image.retired()) waiting++;
    });
    writer.open("exportable_images", 0u);
    writer.number("live", images_.live());
    writer.number("retired", waiting);
    writer.number("twins", twins_.live());
    writer.number("blocks", heap_.live());
    writer.close();
}

ExportableImage *ExportableImages::image_of(ID3D11Texture2D *texture)
{
    AV_SCOPE("ExportableImages::image_of");
    if (texture == nullptr) return nullptr;
    IUnknown *held = nullptr;
    UINT      size = sizeof held;
    if (FAILED(texture->GetPrivateData(image_data, &size, &held)) || held == nullptr) return nullptr;
    held->Release();
    ExportableImage *const image = images_.find(static_cast<void *>(held));
    return image != nullptr && !image->retired() ? image : nullptr;
}

SystemMemoryTwin *ExportableImages::twin_of(ID3D11Texture2D *texture)
{
    AV_SCOPE("ExportableImages::twin_of");
    if (texture == nullptr) return nullptr;
    IUnknown *held = nullptr;
    UINT      size = sizeof held;
    if (FAILED(texture->GetPrivateData(twin_data, &size, &held)) || held == nullptr) return nullptr;
    held->Release();
    SystemMemoryTwin *const twin = twins_.find(static_cast<void *>(held));
    return twin != nullptr && !twin->retired() ? twin : nullptr;
}

SystemMemoryTwin *ExportableImages::make_twin(ID3D11Texture2D *texture)
{
    AV_SCOPE("ExportableImages::make_twin");
    collect();
    SystemMemoryTwin *made = nullptr;
    const bool        recorded = twins_.create(made, *this) == Status::ok;
    const bool        held =
        recorded && made->make(vulkan_, texture) &&
        SUCCEEDED(texture->SetPrivateDataInterface(twin_data,
                                                   reinterpret_cast<IUnknown *>(static_cast<TextureHold *>(made))));
    if (held) return made;
    if (recorded) {
        made->free();
        static_cast<void>(twins_.destroy(made));
    }
    if (!twin_refused_) {
        twin_refused_ = true;
        lines_.write("a shared texture has no copy in system memory for a consumer on another GPU: no host-visible "
                     "system memory type, no linear image of its format, or DXVK would not wrap one");
    }
    return nullptr;
}

ExportableImage *ExportableImages::record()
{
    AV_SCOPE("ExportableImages::record");
    ExportableImage *made = nullptr;
    if (images_.create(made, *this) == Status::ok) return made;
    lines_.write("an exportable image cannot be recorded: out of memory");
    return nullptr;
}

void ExportableImages::discard(ExportableImage &made)
{
    AV_SCOPE("ExportableImages::discard");
    made.free();
    static_cast<void>(images_.destroy(&made));
}

ID3D11Texture2D *ExportableImages::wrap(ExportableImage &made, uint64_t modifier, const D3D11_TEXTURE2D_DESC1 &desc)
{
    AV_SCOPE("ExportableImages::wrap");
    made.laid_out_by(modifier);
    ID3D11Texture2D *texture = nullptr;
    if (!vulkan_.wrap(desc, made.image().image(), texture) ||
        FAILED(texture->SetPrivateDataInterface(image_data,
                                                reinterpret_cast<IUnknown *>(static_cast<TextureHold *>(&made))))) {
        lines_.write("DXVK made no texture over an image of its own device");
        if (texture != nullptr) texture->Release();
        if (!made.retired()) discard(made);
        return nullptr;
    }
    return texture;
}

}

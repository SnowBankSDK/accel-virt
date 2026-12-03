#ifndef AV_D3D_RUNTIME_HPP
#define AV_D3D_RUNTIME_HPP

#include <stdint.h>

struct IDirect3D9;
struct IDXGIAdapter1;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct AvVramGate;
struct AvLifecycleGates;

namespace av {

class Vkd3dImageExport;

class D3dRuntime {
public:

    D3dRuntime();
    ~D3dRuntime();
    D3dRuntime(const D3dRuntime &) = delete;
    D3dRuntime &operator=(const D3dRuntime &) = delete;

    [[nodiscard]] bool open();
    void               close();

    void give_vram_gate(const AvVramGate &gate) const;
    uint32_t give_lifecycle_gates(const AvLifecycleGates &gates) const;

    IDXGIAdapter1 *adapter_for(const uint8_t *uuid) const;
    int32_t create_device11(IDXGIAdapter1 *adapter, ID3D11Device *&device, ID3D11DeviceContext *&context,
                            uint32_t &feature_level) const;
    IDirect3D9 *create_d3d9() const;
    int32_t create_device12(const uint8_t *uuid, void *&device) const;
    int32_t open_dmabuf_heap(void *device, void *address, int fd, uint64_t size, void *&heap) const;
    int32_t create_exported_heap(void *device, const void *desc, int &fd, void *&heap) const;
    bool    exports_heaps() const;
    int32_t export_image(void *resource, Vkd3dImageExport &image) const;
    int32_t export_fence(void *fence, int &fd) const;
    void    abandon_waits(void *device) const;
    uint32_t take_out_of_memory() const;
    uint32_t command_thread_out_of_memory(void *device) const;
    bool    translates_indirect_addresses() const;
    void    set_indirect_va_table(void *list, uint64_t table) const;
    int32_t serialize_root_signature(const void *desc, void *&blob) const;

private:
    using CreateFactory = int32_t (*)(const void *riid, void **factory);
    using CreateDevice11 = int32_t (*)(void *adapter, uint32_t driver_type, void *software, uint32_t flags,
                                       const uint32_t *levels, uint32_t level_count, uint32_t sdk_version,
                                       ID3D11Device **device, uint32_t *level, ID3D11DeviceContext **context);
    using GetInterface12 = int32_t (*)(const void *clsid, const void *riid, void **object);
    using Create9 = IDirect3D9 *(*)(uint32_t sdk_version);
    using OpenDmabufHeap = int32_t (*)(void *device, void *address, int fd, uint64_t size, const void *riid,
                                       void **heap);
    using CreateExportedHeap = int32_t (*)(void *device, const void *desc, int *fd, const void *riid, void **heap);
    using SerializeRoot = int32_t (*)(const void *desc, void **blob, void **errors);
    using ExportImage = int32_t (*)(void *resource, Vkd3dImageExport *image);
    using ExportFence = int32_t (*)(void *fence, int *fd);
    using SetVramGate = void (*)(const AvVramGate *gate);
    using SetLifecycleGates = void (*)(const AvLifecycleGates *gates);
    using TakeOutOfMemory = uint32_t (*)();
    using CountOutOfMemory = uint32_t (*)(void *device);
    using AbandonWaits = void (*)(void *device);
    using SetIndirectTable = int32_t (*)(void *list, uint64_t table);

    void *open_library(const char *name) const;
    uint32_t vulkan_index(const uint8_t *uuid, uint32_t &count) const;
    int32_t  create_device12_at(uint32_t index, void *&device) const;
    bool     made_on(void *device, const uint8_t *uuid) const;

    void *dxgi_;
    void *d3d11_;
    void *d3d12core_;
    void *d3d12_;
    void *d3d9_;
    CreateFactory  create_factory_;
    CreateDevice11 create_device11_;
    GetInterface12 get_interface12_;
    Create9        create9_;
    OpenDmabufHeap open_dmabuf_heap_;
    CreateExportedHeap create_exported_heap_;
    SerializeRoot  serialize_root_;
    ExportImage    export_image_;
    ExportFence    export_fence_;
    AbandonWaits   abandon_waits_;
    SetIndirectTable set_indirect_table_;
    TakeOutOfMemory  take_memory11_;
    TakeOutOfMemory  take_memory9_;
    CountOutOfMemory count_command_memory11_;
};

}

#endif

#include "executor/d3d/d3d12_interface_cast.hpp"
#include "harness/executor/counted_object.hpp"
#include "harness/framework/test_registry.hpp"

using av::CountedObject;
using av::D3d12InterfaceCast;

namespace {

class Pageable final : public ID3D12Pageable {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override
    {
        asked++;
        if (iid != __uuidof(ID3D12Pageable)) {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        *object = static_cast<ID3D12Pageable *>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { return --references; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetName(const WCHAR *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void **device) override
    {
        *device = nullptr;
        return E_NOTIMPL;
    }

    ULONG    references = 1u;
    unsigned asked = 0u;
};

}

TEST(d3d12_interface_cast, an_object_with_the_interface_is_held_while_the_cast_lives_and_let_go_after)
{ Pageable object;
  {
      const D3d12InterfaceCast<ID3D12Pageable> cast(&object);
      CHECK(cast.get() == &object);
      CHECK_EQ(object.references, 2u);
      CHECK_EQ(object.asked, 1u);
  }
  CHECK_EQ(object.references, 1u); }

TEST(d3d12_interface_cast, an_object_without_the_interface_gives_nothing_and_keeps_its_count)
{ CountedObject plain;
  {
      const D3d12InterfaceCast<ID3D12Pageable> cast(&plain);
      CHECK(cast.get() == nullptr);
      CHECK_EQ(plain.references(), 1u);
  }
  CHECK_EQ(plain.references(), 1u);
  Pageable other;
  {
      const D3d12InterfaceCast<ID3D12Resource> cast(&other);
      CHECK(cast.get() == nullptr);
      CHECK_EQ(other.asked, 1u);
  }
  CHECK_EQ(other.references, 1u); }

TEST(d3d12_interface_cast, no_object_is_never_asked_and_gives_nothing)
{ const D3d12InterfaceCast<ID3D12Pageable> cast(nullptr);
  CHECK(cast.get() == nullptr); }

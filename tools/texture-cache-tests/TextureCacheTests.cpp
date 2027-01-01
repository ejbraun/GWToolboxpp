#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <iostream>

#include <Utils/GwTextureCache.h>

namespace {
    struct TestTexture final : IDirect3DTexture9 {
        unsigned releases = 0;
        ULONG STDMETHODCALLTYPE Release() override { ++releases; return 0; }
        ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
        HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9**) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, const void*, DWORD, DWORD) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void*, DWORD*) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_NOTIMPL; }
        DWORD STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
        DWORD STDMETHODCALLTYPE GetPriority() override { return 0; }
        void STDMETHODCALLTYPE PreLoad() override {}
        D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_TEXTURE; }
        DWORD STDMETHODCALLTYPE SetLOD(DWORD) override { return 0; }
        DWORD STDMETHODCALLTYPE GetLOD() override { return 0; }
        DWORD STDMETHODCALLTYPE GetLevelCount() override { return 1; }
        HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE) override { return E_NOTIMPL; }
        D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return D3DTEXF_NONE; }
        void STDMETHODCALLTYPE GenerateMipSubLevels() override {}
        HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT, D3DSURFACE_DESC*) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT, IDirect3DSurface9**) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE LockRect(UINT, D3DLOCKED_RECT*, const RECT*, DWORD) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE UnlockRect(UINT) override { return E_NOTIMPL; }
        HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT*) override { return E_NOTIMPL; }
    };
}

int main()
{
    using namespace GwTextureCache;
    TestTexture ordinary, pinned, alpha, staged;
    Cache cache;
    const auto& image = cache.GetOrCreate(cache.textures_by_file_id, 27u, 0);
    image->m_tex = &ordinary;
    image->m_dims = {32, 64};
    image->m_completed = true;
    GwTexture held{image, &image->m_tex};
    cache.Sweep(60000);
    assert(*held == &ordinary && cache.Inspect().held == 1 && !ordinary.releases);
    held.reset();
    cache.Sweep(80000);
    assert(cache.GetOrCreate(cache.textures_by_file_id, 27u, 81000) == image);
    cache.Sweep(111000);
    assert(!ordinary.releases && cache.requests == 2 && !cache.legacy_calls);
    cache.Sweep(116000);
    assert(ordinary.releases == 1 && cache.evicted == 1 && cache.evicted_bytes == 8192);

    const auto& skill = cache.GetOrCreate(cache.textures_by_file_id, 55u, 120000);
    GwTexture exported{skill, &skill->m_tex};
    auto** slot = exported.get();
    assert(!*slot && cache.PinLegacy(exported, "A.dll", 123));
    assert(!cache.PinLegacy(exported, "A.dll", 124));
    assert(cache.PinLegacy(exported, "B.dll", 124));
    exported.reset();
    cache.Sweep(160000);
    assert(cache.Inspect().pending == 1 && cache.Inspect().held == 1);
    skill->m_tex = &pinned;
    skill->m_dims = {64, 64};
    skill->m_completed = true;
    IDirect3DTexture9* missing = nullptr;
    assert(!cache.PinLegacy(UnownedTexture(&missing), "B.dll", 0));
    assert(cache.legacy_calls == 4 && cache.legacy_images.size() == 1);
    assert(cache.legacy_callers.at("A.dll").calls == 2 && cache.legacy_callers.at("A.dll").first_skill == 123);

    auto queued = cache.GetOrCreate(cache.texture_cells, std::make_tuple(11u, 1u, 64u, true), 161000);
    const auto& direct = cache.GetOrCreate(cache.texture_cells, std::make_tuple(11u, 1u, 64u, false), 161000);
    assert(queued != direct);
    direct->m_completed = true;
    assert(cache.Inspect().failed == 1);
    cache.Sweep(200000);
    assert(cache.texture_cells.size() == 1 && cache.Inspect().pending == 1);
    assert(!pinned.releases && *slot == &pinned);
    queued->m_tex = &staged;
    queued->m_dims = {64, 64};
    queued->m_completed = true;
    queued.reset();

    const auto& mask = cache.GetOrCreate(cache.alpha_textures_by_file_id, std::make_pair(55u, 256u), 201000);
    mask->m_dims = {256, 128};
    mask->m_format = D3DFMT_A8;
    mask->m_tex = &alpha;
    mask->m_completed = true;
    GwTexture cutout{mask, &mask->m_tex};
    const auto stats = cache.Inspect();
    assert(stats.alpha == 1 && stats.bytes == 65536 && stats.resident == 3 && stats.held == 2);
    cache.GetOrCreate(cache.greyscale_textures_by_file_id, 55u, 201000);
    cache.GetOrCreate(cache.item_images_by_file_id, std::make_tuple(55u, 2u, false), 201000);
    cache.Sweep(240000);
    assert(staged.releases == 1 && cache.Inspect().entries == 2 && cache.evicted == 5);
    assert(*slot == &pinned && *cutout == &alpha);
    cache.ReleaseAll();
    assert(!*cutout && cache.Inspect().entries == 0 && cache.legacy_images.empty());
    cutout.reset();
    assert(alpha.releases == 1 && pinned.releases == 1 && ordinary.releases == 1);

    Vec2i dims{1024, 512};
    std::vector<uint32_t> pixels(1024 * 512, 0xff223344u);
    ShrinkAlpha(pixels, dims, 256);
    assert(pixels.size() == 1 && dims.x == 1 && dims.y == 1 && pixels.front() == 0xff000000u);
    dims = {512, 4};
    pixels.assign(512 * 4, 0u);
    pixels.front() = 0xff00ffffu;
    ShrinkAlpha(pixels, dims, 256);
    assert(dims.x == 256 && dims.y == 2 && pixels.size() == 512 && pixels[0] == 0x40000000u);
    std::cout << "Passed idle, async, legacy, ownership, diagnostics, shutdown and alpha tests\n";
}

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <d3d9.h>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include <Utils/GwTexture.h>

namespace GwTextureCache {
    constexpr uint64_t idle_ms = 30000;
    constexpr uint64_t sweep_ms = 5000;

    struct Vec2i {
        int x = 0;
        int y = 0;
    };

    struct GwImg {
        D3DFORMAT m_format = D3DFMT_A8R8G8B8;
        uint64_t m_last_used = 0;
        Vec2i m_dims;
        IDirect3DTexture9* m_tex = nullptr;
        bool m_pending = false;   // a decode has been dispatched; don't dispatch twice
        std::atomic_bool m_completed = false; // the dispatched decode has run (success or failure)

        ~GwImg()
        {
            Release();
        }

        void Release()
        {
            if (const auto texture = std::exchange(m_tex, nullptr)) texture->Release();
        }

        [[nodiscard]] uint64_t Bytes() const
        {
            return m_tex ? static_cast<uint64_t>(m_dims.x) * m_dims.y * (m_format == D3DFMT_A8 ? 1 : 4) : 0;
        }
    };

    struct Stats {
        uint32_t entries = 0;
        uint32_t resident = 0;
        uint32_t held = 0;
        uint32_t pending = 0;
        uint32_t failed = 0;
        uint32_t alpha = 0;
        uint64_t bytes = 0;
        uint64_t requests = 0;
        uint64_t misses = 0;
        uint64_t evicted = 0;
        uint64_t evicted_bytes = 0;
        uint64_t legacy_calls = 0;
        size_t legacy_pins = 0;
    };

    struct Caller {
        uint32_t first_skill;
        uint64_t calls;
    };

    // The host serializes lookups and sweeps. A queued decode or upload owns its slot until completion.
    struct Cache {
        using Image = std::shared_ptr<GwImg>;
        std::map<uint64_t, Image> textures_by_file_id;
        std::map<std::tuple<uint32_t, uint32_t, uint32_t, bool>, Image> texture_cells;
        std::map<uint32_t, Image> greyscale_textures_by_file_id;
        std::map<std::tuple<uint32_t, uint32_t, bool>, Image> item_images_by_file_id;
        std::map<std::pair<uint32_t, uint32_t>, Image> alpha_textures_by_file_id;
        std::unordered_set<GwTexture> legacy_images;
        std::map<std::string, Caller, std::less<>> legacy_callers;
        uint64_t legacy_calls = 0;
        uint64_t requests = 0;
        uint64_t misses = 0;
        uint64_t evicted = 0;
        uint64_t evicted_bytes = 0;

        const Image& GetOrCreate(auto& map, const auto& key, const uint64_t now = GetTickCount64())
        {
            ++requests;
            auto& image = map[key];
            if (!image) {
                image = std::make_shared<GwImg>();
                ++misses;
            }
            image->m_last_used = now;
            return image;
        }

        bool PinLegacy(const GwTexture& image, const std::string& module, const uint32_t skill_id)
        {
            // The legacy ABI has no release callback. Equal slots share one pin across callers.
            if (image && image.use_count()) legacy_images.insert(image);
            auto [it, first] = legacy_callers.try_emplace(module, Caller{skill_id, 0});
            ++it->second.calls;
            ++legacy_calls;
            return first;
        }

        void ForEachMap(auto&& action)
        {
            action(textures_by_file_id);
            action(greyscale_textures_by_file_id);
            action(item_images_by_file_id);
            action(texture_cells);
            action(alpha_textures_by_file_id);
        }

        void Sweep(const uint64_t now)
        {
            ForEachMap([&](auto& map) {
                std::erase_if(map, [&](const auto& entry) {
                    const auto& img = entry.second;
                    if (img.use_count() > 1) {
                        img->m_last_used = now;
                        return false;
                    }
                    if (now <= img->m_last_used || now - img->m_last_used <= idle_ms) return false;
                    ++evicted;
                    evicted_bytes += img->Bytes();
                    return true;
                });
            });
        }

        Stats Inspect()
        {
            Stats stats;
            stats.requests = requests;
            stats.misses = misses;
            stats.evicted = evicted;
            stats.evicted_bytes = evicted_bytes;
            stats.legacy_calls = legacy_calls;
            stats.legacy_pins = legacy_images.size();
            ForEachMap([&](const auto& map) {
                for (const auto& entry : map) {
                    const auto& img = entry.second;
                    ++stats.entries;
                    if (img.use_count() > 1) ++stats.held;
                    if (!img->m_completed) ++stats.pending;
                    else if (!img->m_tex) ++stats.failed;
                    else {
                        ++stats.resident;
                        if (img->m_format == D3DFMT_A8) ++stats.alpha;
                        stats.bytes += img->Bytes();
                    }
                }
            });
            return stats;
        }

        void ReleaseAll()
        {
            legacy_images.clear();
            ForEachMap([](auto& map) {
                for (const auto& entry : map) entry.second->Release();
                map.clear();
            });
        }
    };

    inline void ShrinkAlpha(std::vector<uint32_t>& argb, Vec2i& dims, const int max_size)
    {
        if (std::ranges::all_of(argb, [](const uint32_t pixel) { return pixel >> 24 == 0xff; })) {
            argb = {0xff000000};
            dims = {1, 1};
            return;
        }
        while (std::max(dims.x, dims.y) > max_size) {
            const Vec2i half = {std::max(dims.x / 2, 1), std::max(dims.y / 2, 1)};
            std::vector<uint32_t> shrunk(static_cast<size_t>(half.x) * half.y);
            for (auto y = 0; y < half.y; ++y) {
                for (auto x = 0; x < half.x; ++x) {
                    const auto alpha = [&](const int a, const int b) { return argb[static_cast<size_t>(std::min(b, dims.y - 1)) * dims.x + std::min(a, dims.x - 1)] >> 24; };
                    const auto sum = alpha(x * 2, y * 2) + alpha(x * 2 + 1, y * 2) + alpha(x * 2, y * 2 + 1) + alpha(x * 2 + 1, y * 2 + 1);
                    shrunk[static_cast<size_t>(y) * half.x + x] = (sum + 2) / 4 << 24;
                }
            }
            argb = std::move(shrunk);
            dims = half;
        }
    }
}

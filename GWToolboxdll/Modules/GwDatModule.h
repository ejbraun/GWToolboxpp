#pragma once

#include <Utils/GwTexture.h>

#include <ToolboxModule.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace GW { struct DyeInfo; }

class GwDatModule : public ToolboxModule {
    GwDatModule() = default;
    ~GwDatModule() override = default;

public:
    static GwDatModule& Instance()
    {
        static GwDatModule instance;
        return instance;
    }

    const char* Name() const override { return "GW Dat Module"; };
    bool HasSettings() override { return false; }
    void Update(float) override;
    void Terminate() override;
    static void ReleaseTextures();
    static void DrawTextureDiagnostics();
    static IDirect3DTexture9** RetainLegacySkillImage(const GwTexture& image, uint32_t skill_id, const void* caller);

    // True once the client's Gw.dat has been located and its index parsed (no load attempt of its own).
    static bool IsLoaded();
    static bool DecodeTexture(uint32_t file_id, std::vector<uint32_t>* argb, uint32_t* width, uint32_t* height);

    // --- Texture decoding ---
    static GwTexture LoadGreyscaleTextureFromFileId(uint32_t file_id);
    static GwTexture LoadAlphaTextureFromFileId(uint32_t file_id, uint32_t max_size, std::shared_ptr<const std::atomic_bool>* completion = nullptr);
    static bool ReadDatFile(const wchar_t* fileHash, std::vector<uint8_t>* bytes_out, uint32_t stream_id = 0);

    // stream_id picks a stream within the file; item/armor UI icons live at stream 1 of the model file.
    static GwTexture LoadTextureCellFromFileId(uint32_t file_id, uint32_t cell, uint32_t size, const std::filesystem::path& preferred);
    static GwTexture LoadTextureFromFileId(uint32_t file_id, uint32_t stream_id = 0);

    static GwTexture LoadItemImage(uint32_t model_file_id, uint32_t dyes = 0, bool* failed_out = nullptr);
    static GwTexture LoadItemImage(uint32_t model_file_id, const GW::DyeInfo& dye, bool* failed_out = nullptr, const std::filesystem::path& preferred = {});

    // Decodes the texture for file_id from the dat and writes it to disk (format chosen by extension).
    static void SaveTextureFromFileIdToFile(uint32_t file_id, const std::filesystem::path& file_path);



    // --- Archive reading ---
    // Decompressed bytes for a GW file id; stream_id picks a stream (0 = the file's own data). False if absent.
    static bool ReadFile(uint32_t file_id, std::vector<uint8_t>& out, uint32_t stream_id = 0);

    // True once any read found the dat mapped but did not contain the requested file - i.e. an incomplete
    // (streaming/Steam) install. UI can surface this to suggest running Guild Wars with -image.
    static bool MissingDatData();

private:
    // Maps the client's open dat handle on first use (idempotent, thread-safe).
    bool EnsureLoaded();

#pragma pack(push, 1)
    struct MainHeader {
        uint8_t id[4];
        int32_t header_size;
        int32_t sector_size;
        int32_t crc1;
        int64_t mft_offset;
        int32_t mft_size;
        int32_t flags;
    };
    struct MftHeader {
        uint8_t id[4];
        int32_t unk1, unk2, entry_count, unk4, unk5;
    };
    struct MftExpansion {
        int32_t file_number;
        int32_t file_offset;
    };
    // The whole struct maps directly onto the 24-byte on-disk MFT entry.
    struct MftEntry {
        int64_t offset;
        int32_t size; // compressed size on disk
        uint16_t a;   // non-zero => the payload is GWDat-compressed
        uint8_t b;    // zero marks an empty/base slot with no payload
        uint8_t c;    // this entry's stream number within its file
        int32_t id;   // slot index of the next stream in the file's chain (0 = end)
        int32_t crc;
    };
#pragma pack(pop)
    static_assert(sizeof(MftEntry) == 24, "on-disk MFT entry must be 24 bytes");

    bool ParseIndex();                                  // first load: map + parse into members
    bool AcquireMappingInto(void*& mapping, long long& size);
    bool ParseFrom(void* mapping, long long size, std::vector<MftEntry>& slots,
                   std::unordered_map<uint32_t, int>& fileid_to_slot); // header + MFT + hash list -> temporaries
    bool ReadRaw(uint32_t file_id, uint32_t stream_id, std::vector<uint8_t>& input, bool& compressed, bool& file_known);

    std::mutex m_load_mutex;                        // serialises the one-time ParseIndex
    std::atomic<bool> m_loaded{false};
    std::atomic<bool> m_handle_enum_failed{false}; // set when the handle scan itself failed (AV/anti-cheat)
    std::atomic<bool> m_missing_data{false};       // set when the dat is mapped but lacks a requested file

    // Written once by ParseIndex() under m_load_mutex, then immutable and read lock-free.
    void* m_mapping = nullptr; // file-mapping HANDLE for the dat
    std::vector<MftEntry> m_slots;                       // indexed by physical MFT slot
    std::unordered_map<uint32_t, int> m_fileid_to_slot;  // GW file id -> base MFT slot
};

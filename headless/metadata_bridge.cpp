#include "game_name.h"
#include "metadata_bridge.h"
#include "assets_dir.h"
#include "diagnostics.h"
#include "profiles.h"
#include "ryujinx_saves.h"
#if defined(__PROSPERO__)
#include "native_directory.h"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <zlib.h>

// Eden builds stb_image for JPEG only (src/common/stb.h), the format of a game's own icon. A cover
// from a download source (a RomM server's) is a PNG as often: this file has a reader of its own
// for both, private to it (STB_IMAGE_STATIC), beside Eden's.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG 1
#define STBI_ONLY_PNG 1
#define STBI_NO_STDIO
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include <stb_image.h>
#pragma GCC diagnostic pop

#include "common/fs/path_util.h"
#include "common/settings.h"
#include "common/hex_util.h"
#include "core/crypto/ncz_decompressor.h"
#include "core/file_sys/card_image.h"
#include "core/file_sys/common_funcs.h"
#include "core/file_sys/content_archive.h"
#include "core/file_sys/control_metadata.h"
#include "core/file_sys/nca_metadata.h"
#include "core/file_sys/registered_cache.h"
#include "core/file_sys/romfs.h"
#include "core/file_sys/submission_package.h"
#include "core/file_sys/vfs/vfs_real.h"
#include "core/hle/service/ns/language.h"
#include "core/hle/service/set/settings_types.h"
#include "core/loader/loader.h"

namespace {
constexpr std::array<const char*, 18> language_names{
    "AmericanEnglish", "BritishEnglish", "Japanese", "French", "German",
    "LatinAmericanSpanish", "Spanish", "Italian", "Dutch", "CanadianFrench",
    "Portuguese", "Russian", "Korean", "TraditionalChinese", "SimplifiedChinese",
    "BrazilianPortuguese", "Polish", "Thai",
};

// What the selected external update contributes to a game's Control data. `selected` is true
// whenever an enabled update is the one the game will load; `control` distinguishes a missing
// Control NCA (Eden then keeps the base Control) from a Control whose NACP has no readable names.
struct UpdateTitleSource {
    bool selected = false;
    bool control = false;
    std::vector<std::string> names;
};
UpdateTitleSource ScannedUpdateTitleSource(uint64_t title_id, const char* rom_path);
bool HasScannedUpdate(uint64_t title_id, const char* rom_path);
bool UpdateDisabled(uint64_t title_id, uint32_t version);

FileSys::VirtualDir ExtractControl(const std::shared_ptr<FileSys::NCA>& control) {
    if (!control || control->GetStatus() != Loader::ResultStatus::Success) return {};
    const auto romfs = control->GetRomFS();
    return romfs ? FileSys::ExtractRomFS(romfs) : FileSys::VirtualDir{};
}

// An update packed into the same NSP or XCI as the game (a dump holding the game together with
// its update): its version, for the same Update/Update@<version> filter as external updates, and
// the Control RomFS Eden reads from it (AppLoader_NSP/XCI::ReadUpdateRaw). Both come from one NCA
// table scan.
struct PackedUpdate {
    std::optional<uint32_t> version;
    FileSys::VirtualDir control;
};

PackedUpdate ReadPackedUpdate(const FileSys::NSP& package) {
    PackedUpdate result;
    const u64 update = FileSys::GetUpdateTitleID(package.GetProgramTitleID());
    const auto ncas = package.GetNCAs();
    const auto found = ncas.find(update);
    if (found == ncas.end()) return result;
    for (const auto& [key, nca] : found->second) {
        if (key.second == FileSys::ContentRecordType::Control) {
            if (result.control) continue;
            result.control = ExtractControl(nca);
            continue;
        }
        if (key.first != FileSys::TitleType::Update || key.second != FileSys::ContentRecordType::Meta ||
            !nca || nca->GetStatus() != Loader::ResultStatus::Success)
            continue;
        if (result.version) continue;
        const auto sections = nca->GetSubdirectories();
        if (sections.empty()) continue;
        for (const auto& file : sections.front()->GetFiles()) {
            if (file->GetExtension() != "cnmt") continue;
            FileSys::CNMT cnmt(file);
            result.version = cnmt.GetTitleVersion();
            break;
        }
        if (result.version && result.control) break;
    }
    return result;
}

// A game file's container: an .nsp is a PFS0 package whose .ncz content Eden opens as it is read,
// and an .xci is a card image whose secure partition is such a package. An .nsz is a package; an
// .xcz is either a card image or a package. Eden's loader tries the card image first and falls
// back to the package for .xcz (loader.cpp), and this follows it.
struct Container {
    std::shared_ptr<FileSys::XCI> image;    // an .xci, or an XCI-shaped .xcz
    std::shared_ptr<FileSys::NSP> package;  // the package, or the card image's own
    explicit operator bool() const { return package != nullptr; }
};

Container OpenContainer(const FileSys::VirtualFile& file) {
    if (!file) return {};
    std::string name = file->GetName();
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // A package-shaped .xcz (or an .xci with PFS0 content) is not a card image at all and fails
    // here without reading much; the package below is tried then.
    if (name.ends_with(".xci") || name.ends_with(".xcz")) {
        auto image = std::make_shared<FileSys::XCI>(file);
        if (image->GetStatus() == Loader::ResultStatus::Success) {
            if (auto secure = image->GetSecurePartitionNSP();
                secure && secure->GetStatus() == Loader::ResultStatus::Success)
                return {std::move(image), std::move(secure)};
        }
    }
    auto package = std::make_shared<FileSys::NSP>(file);
    if (package->GetStatus() != Loader::ResultStatus::Success) return {};
    return {nullptr, std::move(package)};
}

// Eden's game list leaves out containers whose .ncz content is solid-compressed: only the block
// form can be read where it is asked for (registered_cache.cpp's ContainerIsFullyBlockCompressed).
// A plain NSP or XCI has no .ncz and passes.
bool FullyBlockCompressed(const Container& container) {
    if (!container) return false;
    for (const auto& entry : container.package->GetFiles()) {
        if (!entry || !entry->GetName().ends_with(".ncz")) continue;
        if (!Core::Crypto::IsBlockCompressedNCZ(entry)) return false;
    }
    return true;
}

// A file name the Library takes as a game container (settings_store.h's ValidRomPath): used to
// keep backups such as "Game.nsp.bak" out of the update and DLC scan.
bool HasGameExtension(const std::string& name) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.ends_with(".nsp") || lower.ends_with(".xci") || lower.ends_with(".nsz") ||
           lower.ends_with(".xcz");
}

// The game's control RomFS; with `packed_update`, also that of an update packed in the same file.
FileSys::VirtualDir OpenControlRomFs(const Container& container,
                                     FileSys::VirtualDir* packed_update = nullptr,
                                     bool allow_packed_update = true) {
    if (!container) return {};
    if (packed_update) {
        *packed_update = {};
        if (allow_packed_update) {
            const PackedUpdate update = ReadPackedUpdate(*container.package);
            const uint64_t program = container.package->GetProgramTitleID();
            // With no version we can still honor the generic "Update" disable; a versioned
            // entry cannot be matched until the CNMT exists.
            if (!UpdateDisabled(program, update.version.value_or(0)))
                *packed_update = update.control;
        }
    }
    if (container.image) return ExtractControl(container.image->GetNCAByType(FileSys::NCAContentType::Control));
    return ExtractControl(container.package->GetNCA(FileSys::GetBaseTitleID(container.package->GetProgramTitleID()),
                                                    FileSys::ContentRecordType::Control));
}

// The NACP name entry (FileSys::Language) a launcher menu language tag names, or -1 when the
// menu language has no entry of its own (Finnish, Vietnamese and others). Empty is English.
int NameLanguageForMenuTag(std::string_view tag) {
    using Language = FileSys::Language;
    if (tag.empty()) return static_cast<int>(Language::AmericanEnglish);
    struct TaggedLanguage {
        std::string_view tag;
        Language language;
    };
    static constexpr TaggedLanguage kLanguages[] = {
        {"en-US", Language::AmericanEnglish},       {"en-GB", Language::BritishEnglish},
        {"ja-JP", Language::Japanese},               {"fr-FR", Language::French},
        {"de-DE", Language::German},                 {"es-ES", Language::Spanish},
        {"it-IT", Language::Italian},                {"nl-NL", Language::Dutch},
        {"pt-PT", Language::Portuguese},             {"ru-RU", Language::Russian},
        {"ko-KR", Language::Korean},                 {"zh-Hant", Language::TraditionalChinese},
        {"zh-Hans", Language::SimplifiedChinese},    {"pl-PL", Language::Polish},
        {"pt-BR", Language::BrazilianPortuguese},    {"es-419", Language::LatinAmericanSpanish},
        {"fr-CA", Language::CanadianFrench},         {"th-TH", Language::Thai},
    };
    for (const TaggedLanguage& entry : kLanguages)
        if (tag == entry.tag) return static_cast<int>(entry.language);
    // A deployment's language.txt may name English without a region ("en", "en-CA", "en-AU"):
    // the menu text is English there, so pick an English NACP entry rather than falling through to
    // the game's own language.
    if (tag == "en" || tag.rfind("en-", 0) == 0)
        return static_cast<int>(Language::AmericanEnglish);
    return -1;
}

// The other variant of a language the NACP keeps apart: English (US/GB), French (France/Canada),
// Spanish (Spain/Latin America), Portuguese (Portugal/Brazil) and Chinese (Traditional/Simplified).
int NameLanguageVariant(int language) {
    constexpr std::pair<int, int> kVariants[] = {
        {static_cast<int>(FileSys::Language::AmericanEnglish), static_cast<int>(FileSys::Language::BritishEnglish)},
        {static_cast<int>(FileSys::Language::BritishEnglish), static_cast<int>(FileSys::Language::AmericanEnglish)},
        {static_cast<int>(FileSys::Language::French), static_cast<int>(FileSys::Language::CanadianFrench)},
        {static_cast<int>(FileSys::Language::CanadianFrench), static_cast<int>(FileSys::Language::French)},
        {static_cast<int>(FileSys::Language::LatinAmericanSpanish), static_cast<int>(FileSys::Language::Spanish)},
        {static_cast<int>(FileSys::Language::Spanish), static_cast<int>(FileSys::Language::LatinAmericanSpanish)},
        {static_cast<int>(FileSys::Language::Portuguese), static_cast<int>(FileSys::Language::BrazilianPortuguese)},
        {static_cast<int>(FileSys::Language::BrazilianPortuguese), static_cast<int>(FileSys::Language::Portuguese)},
        {static_cast<int>(FileSys::Language::TraditionalChinese), static_cast<int>(FileSys::Language::SimplifiedChinese)},
        {static_cast<int>(FileSys::Language::SimplifiedChinese), static_cast<int>(FileSys::Language::TraditionalChinese)},
    };
    for (const auto& [from, to] : kVariants)
        if (from == language) return to;
    return -1;
}

// The NACP name entry of Eden's Settings::Language value (the language a game will use), or -1
// when it has none of its own.
int NameLanguageForSettings(int language) {
    const auto& codes = Service::Set::available_language_codes;
    if (language < 0 || language >= static_cast<int>(codes.size())) return -1;
    const auto application = Service::NS::ConvertToApplicationLanguage(codes[static_cast<std::size_t>(language)]);
    if (!application) return -1;
    const int index = static_cast<int>(*application);
    return index < static_cast<int>(FileSys::Language::Count) ? index : -1;
}

// The first usable name of the old fixed 16-entry NACP read. It stays the identity name (source
// matching and save sync), so a compressed NACP that this read could not name keeps the file name
// as its matching key, as it did before localized titles were read.
std::string ReadLegacyTitle(const FileSys::VirtualDir& romfs) {
    auto nacp = romfs->GetFile("control.nacp");
    if (!nacp) nacp = romfs->GetFile("Control.nacp");
    if (!nacp || nacp->GetSize() < 0x3000) return {};
    std::array<char, 0x200> name{};
    for (std::size_t language = 0; language < 16; ++language) {
        if (nacp->Read(reinterpret_cast<unsigned char*>(name.data()), name.size(),
                       language * 0x300) != name.size()) return {};
        name.back() = '\0';
        if (!name.front()) continue;
        const std::string plain = Eden::PlainName(name.data());
        if (Eden::UsableName(plain)) return plain;
        std::fprintf(stderr, "[ProsperoEden] library: name %zu of a game is not text; trying its next one\n", language);
    }
    return {};
}

// TEMPORARY PE ADAPTER WORKAROUND - not an Eden upstream fix.
// The pinned FileSys::NACP parser trusts the compressed size and copies a decompressed size that
// may not be a whole number of entries into a shorter vector. PE needs compressed-NACP names for
// this feature, so this bounded reader stays local to the metadata bridge only. Remove it when the
// pinned Eden has a safe NACP reader; the general defect belongs upstream. A broken NACP gives no
// names (the game keeps its file name) rather than taking the launcher down.
std::vector<std::string> ReadNacpNames(const FileSys::VirtualDir& romfs) {
    auto nacp_file = romfs->GetFile("control.nacp");
    if (!nacp_file) nacp_file = romfs->GetFile("Control.nacp");
    if (!nacp_file) return {};
    FileSys::RawNACP raw{};
    if (nacp_file->ReadObject(&raw) != sizeof(raw)) return {};
    std::vector<FileSys::LanguageEntry> entries;
    if (raw.titles_data_format == FileSys::TitleDataFormat::Compressed) {
        constexpr std::size_t kMostEntries = 32;
        const std::size_t compressed_size = raw.language_entries.compressed_data.buffer_size;
        if (compressed_size == 0 || compressed_size > sizeof(raw.language_entries.compressed_data.buffer)) return {};
        entries.resize(kMostEntries);
        z_stream stream{};
        stream.next_in = reinterpret_cast<Bytef*>(raw.language_entries.compressed_data.buffer);
        stream.avail_in = static_cast<uInt>(compressed_size);
        stream.next_out = reinterpret_cast<Bytef*>(entries.data());
        stream.avail_out = static_cast<uInt>(entries.size() * sizeof(FileSys::LanguageEntry));
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return {};
        const int inflated = inflate(&stream, Z_FINISH);
        const uLong produced = stream.total_out;
        inflateEnd(&stream);
        // A partial entry is a broken NACP: its names cannot be read safely.
        if (inflated != Z_STREAM_END || produced == 0 || produced % sizeof(FileSys::LanguageEntry) != 0) return {};
        entries.resize(static_cast<std::size_t>(produced) / sizeof(FileSys::LanguageEntry));
    } else {
        entries.assign(raw.language_entries.language_entries.begin(),
                       raw.language_entries.language_entries.end());
    }
    std::vector<std::string> names;
    names.reserve(entries.size());
    for (const FileSys::LanguageEntry& entry : entries) names.push_back(entry.GetApplicationName());
    return names;
}

// A game's names from its control data. `identity` is what source matching and save sync have
// always used; `display` is the name the Library shows: the menu language's, then its variant,
// then the game's own language, then English, then the first usable one. An update's control
// data replaces the game's when it is read (a game can gain a language in an update), so the
// update's name for a language comes first: the selected update file, then one packed into the
// game file.
struct GameTitles {
    std::string identity;
    std::string display;
    std::string fallback; // first fallback, kept for the existing C API
    std::vector<std::string> fallbacks; // in the same priority order
};

GameTitles ReadTitles(const FileSys::VirtualDir& game, const FileSys::VirtualDir& packed_update,
                      const std::vector<std::string>* scanned_update_names, std::string_view menu_language,
                      int game_language) {
    GameTitles titles;
    titles.identity = ReadLegacyTitle(game);
    const std::vector<std::string> base_names = ReadNacpNames(game);
    const std::vector<std::string> packed_names = packed_update ? ReadNacpNames(packed_update) : std::vector<std::string>{};
    const auto usable = [](const std::vector<std::string>& names, int index) -> const std::string* {
        if (index < 0 || index >= static_cast<int>(names.size())) return nullptr;
        const std::string& name = names[static_cast<std::size_t>(index)];
        if (name.empty() || !Eden::UsableName(Eden::PlainName(name))) return nullptr;
        return &name;
    };
    // An update replaces the whole Control RomFS: once one is selected, every language comes
    // from that update, even when the base file has a name in the menu's language. Do not fill
    // missing language slots from the base file.
    // A selected update's Control replaces the base Control even when its NACP has no readable
    // titles; the same is true of a packed update. Source presence, not a non-empty name list,
    // decides which Control supplies (or fails to supply) the display names.
    const std::vector<std::string>* source = &base_names;
    if (scanned_update_names)
        source = scanned_update_names;
    else if (packed_update)
        source = &packed_names;
    const auto shown = [&](int index) -> const std::string* { return usable(*source, index); };
    std::array<int, 7> preferred{};
    int preferred_count = 0;
    const auto prefer = [&](int language) {
        if (language < 0) return;
        for (int i = 0; i < preferred_count; ++i)
            if (preferred[static_cast<std::size_t>(i)] == language) return;
        if (preferred_count < static_cast<int>(preferred.size()))
            preferred[static_cast<std::size_t>(preferred_count++)] = language;
    };
    if (const int menu = NameLanguageForMenuTag(menu_language); menu >= 0) {
        prefer(menu);
        prefer(NameLanguageVariant(menu));
    }
    prefer(NameLanguageForSettings(game_language));
    prefer(static_cast<int>(FileSys::Language::AmericanEnglish));
    prefer(static_cast<int>(FileSys::Language::BritishEnglish));
    for (int i = 0; i < preferred_count; ++i)
        if (const std::string* name = shown(preferred[static_cast<std::size_t>(i)])) {
            titles.display = Eden::PlainName(*name);
            break;
        }
    // Nothing in the preferred languages: the first usable name anywhere (an update's first).
    if (titles.display.empty()) {
        for (std::size_t index = 0; index < source->size() && titles.display.empty(); ++index)
            if (const std::string* name = shown(static_cast<int>(index)))
                titles.display = Eden::PlainName(*name);
    }
    // The identity name belongs to source matching and save sync, not to the display fallback:
    // an update whose NACP has no usable title leaves display empty, so the caller can use the
    // file name instead of the base package's old name.
    // A font that cannot draw the chosen title may draw another candidate. Keep every candidate
    // in the original priority order so the UI can try complete names before a partial one.
    const auto add_fallback = [&](int index) {
        const std::string* name = shown(index);
        if (!name) return;
        const std::string plain = Eden::PlainName(*name);
        if (plain.empty() || !Eden::UsableName(plain) || plain == titles.display ||
            std::find(titles.fallbacks.cbegin(), titles.fallbacks.cend(), plain) != titles.fallbacks.cend())
            return;
        titles.fallbacks.push_back(plain);
    };
    for (int i = 0; i < preferred_count; ++i) add_fallback(preferred[static_cast<std::size_t>(i)]);
    for (std::size_t index = 0; index < source->size(); ++index) add_fallback(static_cast<int>(index));
    if (!titles.fallbacks.empty()) titles.fallback = titles.fallbacks.front();
    if (titles.identity.empty() && titles.display.empty())
        std::fprintf(stderr,
                     "[ProsperoEden] library: no usable name in a game's control data; its file name is used\n");
    return titles;
}

// The supported-language flags of a control RomFS's NACP (bit n is NS ApplicationLanguage n); 0
// when they cannot be read.
uint32_t ReadLanguages(const FileSys::VirtualDir& romfs) {
    auto nacp = romfs->GetFile("control.nacp");
    if (!nacp) nacp = romfs->GetFile("Control.nacp");
    FileSys::RawNACP raw{};
    if (!nacp || nacp->ReadObject(&raw) != sizeof(raw)) return 0;
    return static_cast<uint32_t>(raw.supported_languages);
}

// The game's language flags: a packed update's when it has them (a game can gain languages in an
// update), else the game's own.
uint32_t ReadLanguages(const FileSys::VirtualDir& game, const FileSys::VirtualDir& packed_update) {
    if (packed_update)
        if (const uint32_t languages = ReadLanguages(packed_update)) return languages;
    return game ? ReadLanguages(game) : 0;
}

// Game file -> its language flags, kept from the Library's metadata pass over the same data.
std::map<std::string, uint32_t>& GameLanguages() {
    static std::map<std::string, uint32_t> languages;
    return languages;
}

FileSys::VirtualFile FindIcon(const FileSys::VirtualDir& romfs) {
    for (const char* language : language_names) {
        if (auto icon = romfs->GetFile(std::string{"icon_"} + language + ".dat")) return icon;
    }
    return {};
}

// A picture's bytes as a 32-bit TGA, made smaller by whole steps (box filter) until it is at most
// `largest` pixels a side. A picture of more than 4096 pixels a side is not read at all (a cover
// from a server could take a lot of memory).
bool WriteTgaBytes(const unsigned char* encoded, std::size_t size, const char* output, int largest) {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* rgba = stbi_load_from_memory(encoded, static_cast<int>(size), &width, &height, &channels, 4);
    if (!rgba || width <= 0 || height <= 0 || width > 4096 || height > 4096) {
        stbi_image_free(rgba);
        return false;
    }
    int step = 1;
    while (std::max(width, height) / step > largest) ++step;
    const int out_width = std::max(1, width / step);
    const int out_height = std::max(1, height / step);
    std::FILE* file = std::fopen(output, "wb");
    if (!file) {
        stbi_image_free(rgba);
        return false;
    }
    unsigned char header[18]{};
    header[2] = 2;
    header[12] = static_cast<unsigned char>(out_width);
    header[13] = static_cast<unsigned char>(out_width >> 8);
    header[14] = static_cast<unsigned char>(out_height);
    header[15] = static_cast<unsigned char>(out_height >> 8);
    header[16] = 32;
    header[17] = 0x28;
    bool ok = std::fwrite(header, 1, sizeof(header), file) == sizeof(header);
    std::vector<unsigned char> row(static_cast<std::size_t>(out_width) * 4);
    for (int y = 0; ok && y < out_height; ++y) {
        for (int x = 0; x < out_width; ++x) {
            unsigned sum[4]{};
            for (int dy = 0; dy < step; ++dy)
                for (int dx = 0; dx < step; ++dx) {
                    const unsigned char* source =
                        rgba + (static_cast<std::size_t>(y * step + dy) * static_cast<std::size_t>(width) +
                                static_cast<std::size_t>(x * step + dx)) * 4;
                    for (int k = 0; k < 4; ++k) sum[k] += source[k];
                }
            const unsigned count = static_cast<unsigned>(step * step);
            row[4 * x + 0] = static_cast<unsigned char>(sum[2] / count);
            row[4 * x + 1] = static_cast<unsigned char>(sum[1] / count);
            row[4 * x + 2] = static_cast<unsigned char>(sum[0] / count);
            row[4 * x + 3] = static_cast<unsigned char>(sum[3] / count);
        }
        ok = std::fwrite(row.data(), 1, row.size(), file) == row.size();
    }
    ok = std::fclose(file) == 0 && ok;
    stbi_image_free(rgba);
    return ok;
}

bool WriteTga(const FileSys::VirtualFile& icon, const char* output) {
    const auto encoded = icon->ReadAllBytes();
    return WriteTgaBytes(encoded.data(), encoded.size(), output, 4096);
}
}

int eden_write_cover_tga(const unsigned char* encoded, size_t size, const char* cover_tga_path) {
    if (!encoded || !size || size > (64u << 20) || !cover_tga_path) return 0;
    // Written beside, then moved into place: the menu may be drawing the old one.
    const std::string staged = std::string{cover_tga_path} + ".new";
    if (!WriteTgaBytes(encoded, size, staged.c_str(), 512) || std::rename(staged.c_str(), cover_tga_path) != 0) {
        (void)std::remove(staged.c_str());
        return 0;
    }
    return 1;
}

uint64_t eden_game_title_id(const char* rom_path) {
    if (!rom_path) return 0;
    Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, Eden::AssetsPath("keys"));
    FileSys::RealVfsFilesystem vfs;
    const auto file = vfs.OpenFile(rom_path, FileSys::OpenMode::Read);
    if (!file) return 0;
    const auto container = OpenContainer(file);
    return container ? container.package->GetProgramTitleID() : 0;
}

namespace {
// eden_container_supported's answers, by path and the file's size and write time: the home
// screen's installed count, the Library scan and a re-scan ask about the same files, and opening
// one is not cheap.
struct SupportEntry {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type modified{};
    bool supported = true;
};
std::map<std::string, SupportEntry>& SupportCache() {
    static std::map<std::string, SupportEntry> cache;
    return cache;
}
} // namespace

int eden_container_supported(const char* rom_path, const char* keys_dir) {
    if (!rom_path || !keys_dir) return 0;
    // A normal NSP or card-image XCI is left to the metadata pass: reading every one here made
    // the home screen parse each game (NSP's constructor reads its NCAs) before its first frame.
    // A plain NSP is the uncompressed form (NSZ is the compressed one). An XCI whose content is
    // a PFS0 package is the exception the loader accepts; it can carry .ncz, so its magic is
    // checked below. NSZ and XCZ are checked as before.
    std::string name = rom_path;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool compressed = name.ends_with(".nsz") || name.ends_with(".xcz");
    const bool package_xci = name.ends_with(".xci");
    if (!compressed && !package_xci) return 1;
    std::error_code size_error;
    const std::uintmax_t size = std::filesystem::file_size(rom_path, size_error);
    std::error_code time_error;
    const auto modified = std::filesystem::last_write_time(rom_path, time_error);
    const bool stamped = !size_error && !time_error;
    auto& cache = SupportCache();
    if (stamped)
        if (const auto found = cache.find(rom_path);
            found != cache.end() && found->second.size == size && found->second.modified == modified)
            return found->second.supported ? 1 : 0;
    // A container the metadata pass cannot open is still listed by its file name; only one whose
    // .ncz is solid is left out. This keeps the count and the Library's list the same.
    bool supported = true;
    try {
        Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
        FileSys::RealVfsFilesystem vfs;
        const auto file = vfs.OpenFile(rom_path, FileSys::OpenMode::Read);
        if (file) {
            bool check_content = compressed;
            if (!check_content && package_xci) {
                std::array<u8, 4> magic{};
                check_content = file->Read(magic.data(), magic.size(), 0) == magic.size() &&
                                std::memcmp(magic.data(), "PFS0", 4) == 0;
            }
            if (check_content) {
                const auto container = OpenContainer(file);
                if (container) supported = FullyBlockCompressed(container);
            }
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] library: %s\n", error.what());
    }
    if (!supported)
        std::fprintf(stderr,
                     "[ProsperoEden] library: %s is solid-compressed (not the block form); not listed\n",
                     rom_path);
    if (stamped) cache[rom_path] = {size, modified, supported};
    return supported ? 1 : 0;
}

int eden_extract_game_metadata(const char* rom_path, const char* keys_dir,
                               const char* cover_tga_path,
                               const char* name_language_tag, int chosen_language, int* used_language,
                               char* title, size_t title_capacity,
                               char* display_title, size_t display_capacity,
                               char* fallback_title, size_t fallback_capacity,
                               char* fallback_titles, size_t fallback_titles_capacity) {
    if (!rom_path || !keys_dir || !cover_tga_path || !title || title_capacity == 0) return 0;
    title[0] = '\0';
    if (display_title && display_capacity) display_title[0] = '\0';
    if (fallback_title && fallback_capacity) fallback_title[0] = '\0';
    if (fallback_titles && fallback_titles_capacity) fallback_titles[0] = '\0';
    if (used_language) *used_language = chosen_language;
    Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
    FileSys::RealVfsFilesystem vfs;
    const auto file = vfs.OpenFile(rom_path, FileSys::OpenMode::Read);
    if (!file) return 0;
    const auto container = OpenContainer(file);
    if (!container) return 0;
    // Every .ncz the container holds must be block-compressed before the Library takes the game:
    // a solid one cannot be read where a game asks for it, and the file would be listed only to
    // fail to start (Eden's own game list leaves such a container out).
    if (!FullyBlockCompressed(container)) return EDEN_METADATA_UNSUPPORTED;
    FileSys::VirtualDir packed_update;
    const uint64_t title_id = container.package->GetProgramTitleID();
    // An independent update replaces a packed one when Eden starts the game, even when every
    // independent version is disabled; do not let a packed update name the base version then.
    const auto romfs = OpenControlRomFs(container, &packed_update, !HasScannedUpdate(title_id, rom_path));
    if (!romfs) return 0;
    // The languages of the file read now, not a cache from the file that was at this path before:
    // a replaced ROM can gain a language without changing its name.
    GameLanguages()[rom_path] = ReadLanguages(romfs, packed_update);
    const int used = chosen_language >= 0
                         ? eden_game_language(rom_path, keys_dir, title_id, chosen_language)
                         : chosen_language;
    if (used_language) *used_language = used;

    const UpdateTitleSource update = title_id ? ScannedUpdateTitleSource(title_id, rom_path) : UpdateTitleSource{};
    int result = 0;
    const GameTitles titles =
        ReadTitles(romfs, packed_update, update.control ? &update.names : nullptr,
                   name_language_tag ? name_language_tag : "", used);
    if (!titles.identity.empty()) {
        std::snprintf(title, title_capacity, "%s", titles.identity.c_str());
        result |= EDEN_METADATA_TITLE;
    }
    if (display_title && display_capacity && !titles.display.empty())
        std::snprintf(display_title, display_capacity, "%s", titles.display.c_str());
    if (fallback_title && fallback_capacity && !titles.fallback.empty())
        std::snprintf(fallback_title, fallback_capacity, "%s", titles.fallback.c_str());
    if (fallback_titles && fallback_titles_capacity) {
        std::string list;
        for (const std::string& fallback : titles.fallbacks) {
            if (fallback.empty()) continue;
            if (!list.empty()) list.push_back('\x1f');
            list += fallback;
        }
        std::snprintf(fallback_titles, fallback_titles_capacity, "%s", list.c_str());
    }
    if (const auto icon = FindIcon(romfs); icon && WriteTga(icon, cover_tga_path))
        result |= EDEN_METADATA_COVER;
    return result;
}

uint32_t ReadSupportedLanguages(const char* rom_path, const char* keys_dir) {
    if (!rom_path || !keys_dir) return 0;
    try {
        Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
        FileSys::RealVfsFilesystem vfs;
        const auto file = vfs.OpenFile(rom_path, FileSys::OpenMode::Read);
        if (!file) return 0;
        const auto container = OpenContainer(file);
        if (!container || !FullyBlockCompressed(container)) return 0;
        FileSys::VirtualDir packed_update;
        const uint64_t title_id = container.package->GetProgramTitleID();
        const auto romfs = OpenControlRomFs(container, &packed_update, !HasScannedUpdate(title_id, rom_path));
        if (!romfs) return 0;
        return GameLanguages()[rom_path] = ReadLanguages(romfs, packed_update);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] languages: %s\n", error.what());
        return 0;
    }
}

uint32_t eden_game_supported_languages(const char* rom_path, const char* keys_dir) {
    if (!rom_path || !keys_dir) return 0;
    if (const auto known = GameLanguages().find(rom_path); known != GameLanguages().end()) return known->second;
    return ReadSupportedLanguages(rom_path, keys_dir);
}

namespace {
// Eden's PatchManager skips an external update when the game's disabled-addons list names its
// version ("Update@<version>") or all updates ("Update"). Use the same list here so the Library
// names the update the game will actually boot.
bool UpdateListDisabled(const std::vector<std::string>& disabled, uint32_t version) {
    const std::string versioned = "Update@" + std::to_string(version);
    return std::find(disabled.cbegin(), disabled.cend(), "Update") != disabled.cend() ||
           std::find(disabled.cbegin(), disabled.cend(), versioned) != disabled.cend();
}

// Eden's disabled-add-on settings are keyed by the exact program title ID. An update ID is
// program_id | 0x800, so clear that bit before reading the profile's list.
uint64_t ProgramTitleID(uint64_t title_id) {
    return title_id & ~uint64_t{0x800};
}

// The scan thread's effective disabled-add-on lists. EdenServices fills this before a Library
// scan; it is deliberately not Settings::values.disabled_addons, which the launch path owns.
thread_local std::map<uint64_t, std::vector<std::string>> ScanDisabled;
thread_local bool ScanDisabledActive = false;

// The list Eden is actually given at launch: the saved mods_off list plus the mods that the
// game's Mods switch disables (main.cpp fills that effective list for the title being started).
std::vector<std::string> EffectiveDisabledMods(uint64_t title_id) {
    if (ScanDisabledActive) {
        if (const auto scan = ScanDisabled.find(title_id); scan != ScanDisabled.end()) return scan->second;
        // The scan owns its effective table; do not fall back to a launch-time entry from another
        // title while it runs.
        return Eden::LoadDisabledMods(title_id);
    }
    const auto found = Settings::values.disabled_addons.find(title_id);
    if (found != Settings::values.disabled_addons.end()) return found->second;
    return Eden::LoadDisabledMods(title_id);
}

bool UpdateDisabled(uint64_t title_id, uint32_t version) {
    // Settings::values is only filled when a game starts. Reading the current profile's saved
    // add-on list here makes cold starts and profile switches agree with the next launch.
    return UpdateListDisabled(EffectiveDisabledMods(ProgramTitleID(title_id)), version);
}

// One update file: the folder it was found in, whether that folder is the global updates folder,
// its version, and the control data that replaces the game's when the game boots.
struct ScannedUpdate {
    std::string folder; // the global updates path, or the game folder's full path
    bool global = false;
    std::string version; // its display string ("v1.2.0")
    uint64_t update_title_id = 0; // exact title ID Eden queries (program_id | 0x800)
    uint32_t version_number = 0;
    bool present = false;
    bool control = false; // this folder supplied the Control NCA for this version
    bool disabled = false; // skipped by the current profile's add-on settings
    uint32_t languages = 0;
    std::vector<std::string> names;
};
struct AddOns {
    std::string update; // the highest version, for callers that do not name a ROM
    uint32_t best_version = 0;
    unsigned dlc = 0;
    std::vector<ScannedUpdate> updates;
};
// Base title ID -> its update and DLC files, from the last eden_scan_addons.
std::map<uint64_t, AddOns>& ScannedAddOns() {
    static std::map<uint64_t, AddOns> scanned;
    return scanned;
}

std::string GameFolderPath(const char* rom_path) {
    return rom_path ? std::filesystem::path(rom_path).parent_path().lexically_normal().string()
                    : std::string{};
}

bool ScannedUpdateInScope(const ScannedUpdate& update, const std::string& folder) {
    return update.present && (update.global || update.folder == folder);
}

// The update the game's own ROM loads: the highest version in updates/ or the ROM's own game
// folder. An update in another game's folder is not loaded by this ROM and must not name it.
// `live_disabled` reads the current profile's saved add-on list instead of the scan's cache, for
// the launch path where a profile can change while the previous scan is still finishing.
const ScannedUpdate* FindScannedUpdateImpl(uint64_t title_id, const char* rom_path, bool live_disabled) {
    const auto& scanned = ScannedAddOns();
    const auto found = scanned.find(FileSys::GetBaseTitleID(title_id));
    if (found == scanned.end()) return nullptr;
    const std::string folder = GameFolderPath(rom_path);
    const uint64_t update_title_id = FileSys::GetUpdateTitleID(title_id);
    std::vector<std::string> disabled;
    bool disabled_loaded = false;
    const auto is_disabled = [&](const ScannedUpdate& update) {
        if (!live_disabled) return update.disabled;
        if (!disabled_loaded) {
            disabled = EffectiveDisabledMods(ProgramTitleID(title_id));
            disabled_loaded = true;
        }
        return UpdateListDisabled(disabled, update.version_number);
    };
    const ScannedUpdate* best = nullptr;
    // The game loads the highest version from updates/ and its own folder; a folder's order
    // does not choose it, and a same-named folder elsewhere (roms/roms/) is not the ROM's own.
    // The same version in both keeps the game folder's data, as the provider's later scan of
    // that folder does.
    for (const ScannedUpdate& update : found->second.updates) {
        if (!ScannedUpdateInScope(update, folder) || update.update_title_id != update_title_id ||
            is_disabled(update))
            continue;
        if (best == nullptr || update.version_number > best->version_number ||
            (update.version_number == best->version_number && !update.global && best->global))
            best = &update;
    }
    if (best == nullptr) return nullptr;
    // The provider merges a version's content types across its directories; for the same version
    // a later folder's Control NCA replaces an earlier one, but a folder that only carries the
    // Program NCA must not hide another folder's Control data.
    const ScannedUpdate* control = nullptr;
    for (const ScannedUpdate& update : found->second.updates) {
        if (update.version_number != best->version_number || update.update_title_id != update_title_id ||
            !ScannedUpdateInScope(update, folder) || is_disabled(update))
            continue;
        if (update.control) control = &update;
    }
    return control ? control : best;
}

const ScannedUpdate* FindScannedUpdate(uint64_t title_id, const char* rom_path) {
    return FindScannedUpdateImpl(title_id, rom_path, false);
}

const ScannedUpdate* FindScannedUpdateCurrent(uint64_t title_id, const char* rom_path) {
    return FindScannedUpdateImpl(title_id, rom_path, true);
}

bool HasScannedUpdate(uint64_t title_id, const char* rom_path) {
    const auto& scanned = ScannedAddOns();
    const auto found = scanned.find(FileSys::GetBaseTitleID(title_id));
    if (found == scanned.end()) return false;
    const std::string folder = GameFolderPath(rom_path);
    const uint64_t update_title_id = FileSys::GetUpdateTitleID(title_id);
    for (const ScannedUpdate& update : found->second.updates)
        if (update.update_title_id == update_title_id && ScannedUpdateInScope(update, folder)) return true;
    return false;
}

UpdateTitleSource ScannedUpdateTitleSource(uint64_t title_id, const char* rom_path) {
    UpdateTitleSource source;
    if (const ScannedUpdate* update = FindScannedUpdate(title_id, rom_path)) {
        source.selected = true;
        source.control = update->control;
        source.names = update->names;
    }
    return source;
}
}

int eden_rom_content(const char* rom_path, const char* keys_dir) {
    if (!rom_path || !keys_dir) return EDEN_CONTENT_UNKNOWN;
    try {
        Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
        FileSys::RealVfsFilesystem vfs;
        const auto file = vfs.OpenFile(rom_path, FileSys::OpenMode::Read);
        if (!file) return EDEN_CONTENT_UNKNOWN;
        const auto container = OpenContainer(file);
        if (!container || !FullyBlockCompressed(container)) return EDEN_CONTENT_UNKNOWN;
        const std::shared_ptr<FileSys::NSP>& package = container.package;
        int content = EDEN_CONTENT_UNKNOWN;
        for (const auto& [title_id, contents] : package->GetNCAs())
            for (const auto& [key, nca] : contents) {
                if (key.first == FileSys::TitleType::Application) return EDEN_CONTENT_GAME;
                if (key.first == FileSys::TitleType::Update) content = EDEN_CONTENT_UPDATE;
                else if (key.first == FileSys::TitleType::AOC && content != EDEN_CONTENT_UPDATE)
                    content = EDEN_CONTENT_DLC;
            }
        return content;
    } catch (const std::exception&) {
        return EDEN_CONTENT_UNKNOWN;
    }
}

namespace {
// The folders of roms/ that are game folders (one per game, its update and DLC beside it):
// every folder in it but hidden ones, with the full directory path that tells two same-named
// folders apart.
struct GameFolder {
    std::string path;
    bool global = false;
    FileSys::VirtualDir directory;
};
std::vector<GameFolder> GameFolders(FileSys::RealVfsFilesystem& vfs, const char* roms_dir) {
    std::vector<GameFolder> folders;
    if (!roms_dir) return folders;
    if (const auto roms = vfs.OpenDirectory(roms_dir, FileSys::OpenMode::Read))
        for (auto& folder : roms->GetSubdirectories()) {
            if (folder->GetName().empty() || folder->GetName().front() == '.') continue;
            const std::filesystem::path path =
                std::filesystem::path{roms_dir} / std::filesystem::path{folder->GetName()};
            folders.push_back({path.lexically_normal().string(), false, std::move(folder)});
        }
    return folders;
}
} // namespace

void ScanAddons(const std::vector<GameFolder>& directories, const char* keys_dir, uint64_t only_update_title) {
    auto& scanned = ScannedAddOns();
    uint64_t only_base = 0;
    unsigned only_dlc = 0;
    if (only_update_title) {
        only_base = FileSys::GetBaseTitleID(only_update_title);
        if (const auto old = scanned.find(only_base); old != scanned.end()) only_dlc = old->second.dlc;
        scanned.erase(only_base);
    } else {
        scanned.clear();
    }
    if (directories.empty() || !keys_dir) {
        if (only_base) scanned[only_base].dlc = only_dlc;
        return;
    }
    try {
        Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
        std::set<uint64_t> dlc;
        // Parse each game's disabled add-on list once for this scan, not once per update version.
        std::map<uint64_t, std::vector<std::string>> disabled_by_title;
        const auto disabled_for = [&](uint64_t title_id) -> const std::vector<std::string>& {
            const uint64_t program = ProgramTitleID(title_id);
            auto [it, inserted] = disabled_by_title.try_emplace(program);
            if (inserted) it->second = EffectiveDisabledMods(program);
            return it->second;
        };
        for (const GameFolder& entry : directories) {
            const FileSys::VirtualDir& directory = entry.directory;
            std::vector<FileSys::VirtualDir> one{directory};
            const FileSys::ExternalContentProvider provider(std::move(one));
            const auto add_update = [&](uint64_t title_id, ScannedUpdate update) {
                auto& addons = scanned[FileSys::GetBaseTitleID(title_id)];
                update.update_title_id = title_id;
                update.disabled = UpdateListDisabled(disabled_for(title_id), update.version_number);
                if (!update.disabled &&
                    (addons.update.empty() || update.version_number > addons.best_version)) {
                    addons.best_version = update.version_number;
                    addons.update = update.version;
                }
                const bool known = std::any_of(
                    addons.updates.begin(), addons.updates.end(), [&](const ScannedUpdate& other) {
                        return other.folder == update.folder && other.version_number == update.version_number &&
                               other.update_title_id == update.update_title_id;
                    });
                if (!known) addons.updates.push_back(std::move(update));
            };
            const auto read_control = [&](const FileSys::VirtualFile& file, ScannedUpdate& update) {
                if (!file) return;
                update.control = true;
                FileSys::NCA control(file);
                if (control.GetStatus() != Loader::ResultStatus::Success) return;
                if (const auto romfs = control.GetRomFS())
                    if (const auto files = FileSys::ExtractRomFS(romfs)) {
                        update.languages = ReadLanguages(files);
                        update.names = ReadNacpNames(files);
                    }
            };
            std::set<uint64_t> update_titles;
            for (const auto& listed : provider.ListEntriesFilter(FileSys::TitleType::Update, std::nullopt,
                                                                  std::nullopt)) {
                if (only_update_title && listed.title_id != only_update_title) continue;
                if (!update_titles.insert(listed.title_id).second) continue;
                const auto versions = provider.ListUpdateVersions(listed.title_id);
                if (!versions.empty()) {
                    // One entry per version: the control NCA is read for that version, not for
                    // whichever version the provider's unversioned GetEntry happens to hold.
                    for (const auto& version : versions) {
                        ScannedUpdate update;
                        update.folder = entry.path;
                        update.global = entry.global;
                        update.present = true;
                        update.version_number = version.version;
                        update.version = version.version_string.empty()
                                             ? "v" + std::to_string(version.version)
                                             : version.version_string;
                        read_control(provider.GetEntryForVersion(listed.title_id,
                                                                 FileSys::ContentRecordType::Control,
                                                                 version.version),
                                     update);
                        add_update(listed.title_id, std::move(update));
                    }
                } else {
                    ScannedUpdate update;
                    update.folder = entry.path;
                    update.global = entry.global;
                    update.present = true;
                    if (const auto version = provider.GetEntryVersion(listed.title_id)) {
                        update.version_number = *version;
                        update.version = "v" + std::to_string(*version);
                    }
                    read_control(provider.GetEntryRaw(listed.title_id, FileSys::ContentRecordType::Control),
                                 update);
                    add_update(listed.title_id, std::move(update));
                }
            }
            if (!only_update_title)
                for (const auto& entry : provider.ListEntriesFilter(FileSys::TitleType::AOC, std::nullopt,
                                                                     std::nullopt))
                    if (dlc.insert(entry.title_id).second) ++scanned[FileSys::GetBaseTitleID(entry.title_id)].dlc;
        }
        if (only_base) scanned[only_base].dlc = only_dlc;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] updates: %s\n", error.what());
        scanned.clear();
    }
}

void eden_scan_addons_set_disabled(uint64_t title_id, const char* const* names, size_t count) {
    if (!title_id) return;
    std::vector<std::string> list;
    if (names)
        for (size_t i = 0; i < count; ++i)
            if (names[i]) list.emplace_back(names[i]);
    ScanDisabledActive = true;
    ScanDisabled[title_id] = std::move(list);
}

void eden_scan_addons_clear_disabled() {
    ScanDisabled.clear();
    ScanDisabledActive = false;
}

void eden_scan_addons(const char* updates_dir, const char* roms_dir, const char* keys_dir) {
    if (!updates_dir || !keys_dir) {
        ScannedAddOns().clear();
        return;
    }
    try {
        FileSys::RealVfsFilesystem vfs;
        // Each directory is read on its own: an update names a game only when it is in the global
        // updates folder or in the game's own folder, as the launch's external content dirs are.
        std::vector<GameFolder> directories;
        if (auto updates = vfs.OpenDirectory(updates_dir, FileSys::OpenMode::Read))
            directories.push_back({std::filesystem::path{updates_dir}.lexically_normal().string(), true,
                                   std::move(updates)});
        for (GameFolder& folder : GameFolders(vfs, roms_dir))
            directories.push_back(std::move(folder));
        ScanAddons(directories, keys_dir, 0);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] updates: %s\n", error.what());
        ScannedAddOns().clear();
    }
}

void eden_scan_update_for_game(const char* rom_path, const char* updates_dir, const char* game_dir,
                               const char* keys_dir) {
    if (!rom_path || !keys_dir) return;
    try {
        const uint64_t program = eden_game_title_id(rom_path);
        if (!program) return;
        FileSys::RealVfsFilesystem vfs;
        std::vector<GameFolder> directories;
        if (updates_dir)
            if (auto updates = vfs.OpenDirectory(updates_dir, FileSys::OpenMode::Read))
                directories.push_back({std::filesystem::path{updates_dir}.lexically_normal().string(), true,
                                       std::move(updates)});
        if (game_dir)
            if (auto game = vfs.OpenDirectory(game_dir, FileSys::OpenMode::Read))
                directories.push_back({std::filesystem::path{game_dir}.lexically_normal().string(), false,
                                       std::move(game)});
        ScanAddons(directories, keys_dir, FileSys::GetUpdateTitleID(program));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] update scan: %s\n", error.what());
        ScannedAddOns().clear();
    }
}

namespace {
// A content file's name without its extension: "<nca id>.nca", or "<nca id>.ncz" when the NCA is
// block-compressed, and both are the same NCA to Eden.
std::string ContentStem(const std::string& name) {
    for (const char* extension : {".nca", ".ncz"})
        if (name.ends_with(extension)) return name.substr(0, name.size() - 4);
    return {};
}

// Whether every content file of the package is named by the package's own content metadata. Eden
// reads a package one .cnmt.nca at a time and leaves out each one it cannot open (a title key the
// installed keys do not cover, for one); the content that cnmt lists then never reaches GetNCAs().
// A package that also holds another game's files can therefore look like this game's alone.
//
// The metadata is read here rather than taken from GetNCAs(): that keeps one NCA per title, record
// type and content type, so an update holding two Program NCAs of the same title loses one of them
// there even though the cnmt names both. Matching the files against the cnmt records instead keeps
// such a package readable and deletable.
bool EveryContentFileAccounted(const FileSys::NSP& package) {
    const auto files = package.GetFiles();
    std::set<std::string> read;
    for (const auto& file : files) {
        if (!file) continue;
        const std::string name = file->GetName();
        if (!name.ends_with(".cnmt.nca")) continue;
        if (auto stem = ContentStem(name); !stem.empty()) read.insert(std::move(stem));
        const FileSys::NCA meta(file);
        if (meta.GetStatus() != Loader::ResultStatus::Success || meta.GetSubdirectories().empty())
            return false;
        const auto section = meta.GetSubdirectories()[0];
        bool found = false;
        for (const auto& inner : section->GetFiles()) {
            if (inner->GetExtension() != "cnmt") continue;
            const FileSys::CNMT cnmt(inner);
            if (cnmt.GetTitleID() == 0) return false;
            found = true;
            for (const auto& record : cnmt.GetContentRecords())
                read.insert(Common::HexToString(record.nca_id, false));
            break;
        }
        if (!found) return false;
    }
    for (const auto& file : files) {
        if (!file) continue;
        const auto stem = ContentStem(file->GetName());
        if (!stem.empty() && !read.contains(stem)) return false;
    }
    return true;
}

// Whether a package holds a game other than the one with base title ID `base`. AppLoader names one
// Program Title ID for the Library, but a package can hold several games' NCAs; GetProgramTitleIDs
// and the cnmt title IDs name all of them. A title ID of zero (nothing could be read) is ignored.
bool HoldsAnotherGame(const FileSys::NSP& package, uint64_t base) {
    for (const auto& [title_id, contents] : package.GetNCAs()) {
        (void)contents;
        if (const uint64_t found = FileSys::GetBaseTitleID(title_id); found != 0 && found != base)
            return true;
    }
    for (const uint64_t title_id : package.GetProgramTitleIDs())
        if (const uint64_t found = FileSys::GetBaseTitleID(title_id); found != 0 && found != base)
            return true;
    return false;
}

// Whether an NSP or XCI holds only add-on content of the game: an update (base | 0x800) or DLC
// (base + 0x1000 + n), with no content of another title and no Application content, and with every
// file of the package named by its metadata (EveryContentFileAccounted). The caller deletes this
// list, so a mixed package is left alone: deleting it would take the other game's files, or a
// second base copy, with it.
bool HoldsContentOf(const FileSys::VirtualFile& file, uint64_t base) {
    const auto container = OpenContainer(file);
    if (!container || !FullyBlockCompressed(container)) return false;
    bool has_addon = false;
    for (const auto& [title_id, contents] : container.package->GetNCAs()) {
        if (FileSys::GetBaseTitleID(title_id) != base) return false;
        for (const auto& [record, nca] : contents) {
            (void)nca;
            if (record.first == FileSys::TitleType::Application) return false;
            if (record.first == FileSys::TitleType::Update ||
                record.first == FileSys::TitleType::AOC) has_addon = true;
        }
    }
    if (has_addon && !EveryContentFileAccounted(*container.package)) {
        std::fprintf(stderr,
                     "[ProsperoEden] updates: %s holds files its metadata does not account for; keeping it\n",
                     file->GetName().c_str());
        return false;
    }
    return has_addon;
}

int FindAddOnFiles(const FileSys::VirtualDir& directory, uint64_t base, eden_found_file found, void* user, int depth) {
    if (!directory || depth > 8) return 0;
    int count = 0;
    for (const auto& file : directory->GetFiles())
        if (HasGameExtension(file->GetName()) && HoldsContentOf(file, base)) {
            found(user, file->GetFullPath().c_str());
            ++count;
        }
    for (const auto& folder : directory->GetSubdirectories()) count += FindAddOnFiles(folder, base, found, user, depth + 1);
    return count;
}
} // namespace

int eden_game_addon_files(uint64_t title_id, const char* updates_dir, const char* game_dir, const char* keys_dir,
                          eden_found_file found, void* user) {
    if (!title_id || !updates_dir || !keys_dir || !found) return 0;
    try {
        Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
        FileSys::RealVfsFilesystem vfs;
        const uint64_t base = FileSys::GetBaseTitleID(title_id);
        int count = FindAddOnFiles(vfs.OpenDirectory(updates_dir, FileSys::OpenMode::Read), base, found, user, 0);
        if (game_dir) count += FindAddOnFiles(vfs.OpenDirectory(game_dir, FileSys::OpenMode::Read), base, found, user, 0);
        return count;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] updates: %s\n", error.what());
        return 0;
    }
}

int eden_game_file_deletable(const char* rom_path, uint64_t title_id, const char* keys_dir) {
    if (!rom_path || !title_id || !keys_dir) return 0;
    try {
        Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys_dir);
        FileSys::RealVfsFilesystem vfs;
        const auto file = vfs.OpenFile(rom_path, FileSys::OpenMode::Read);
        if (!file) return 0;
        const auto container = OpenContainer(file);
        if (!container) return 0;
        if (HoldsAnotherGame(*container.package, FileSys::GetBaseTitleID(title_id))) {
            std::fprintf(stderr, "[ProsperoEden] library: %s holds another game; keeping it\n", rom_path);
            return 0;
        }
        if (!EveryContentFileAccounted(*container.package)) {
            std::fprintf(stderr,
                         "[ProsperoEden] library: %s holds files its metadata does not account for; keeping it\n",
                         rom_path);
            return 0;
        }
        return 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ProsperoEden] library: %s\n", error.what());
        return 0;
    }
}

int GameLanguage(const char* rom_path, const char* keys_dir, uint64_t title_id, int chosen, bool live_disabled) {
    const auto& codes = Service::Set::available_language_codes;
    if (chosen < 0 || chosen >= static_cast<int>(codes.size())) return chosen;
    uint32_t supported = 0;
    if (const ScannedUpdate* update = title_id
                                         ? (live_disabled ? FindScannedUpdateCurrent(title_id, rom_path)
                                                          : FindScannedUpdate(title_id, rom_path))
                                         : nullptr)
        supported = update->languages;
    if (!supported)
        supported = live_disabled ? ReadSupportedLanguages(rom_path, keys_dir)
                                   : eden_game_supported_languages(rom_path, keys_dir);
    namespace NS = Service::NS;
    const auto application = NS::ConvertToApplicationLanguage(codes[static_cast<std::size_t>(chosen)]);
    const auto* priorities = application ? NS::GetApplicationLanguagePriorityList(*application) : nullptr;
    if (!supported || !priorities) return chosen;
    // The console's order for a language goes on to its neighbours before English: Brazilian
    // Portuguese to Portuguese, then to Latin American Spanish. A player who chose Portuguese
    // does not expect Spanish. So: the chosen language and its own variants in the console's
    // order, then English, and only then the rest of that order. A language code starts with
    // its two letters ("pt-BR", "pt"), which tells the variants of one language.
    const auto letters = [](Service::Set::LanguageCode code) { return static_cast<u64>(code) & 0xffff; };
    const u64 own = letters(codes[static_cast<std::size_t>(chosen)]);
    const u64 english = u64{'e'} | u64{'n'} << 8;
    for (int pass = 0; pass < 3; ++pass) {
        for (const auto language : *priorities) {
            if ((supported & NS::GetSupportedLanguageFlag(language)) == 0) continue;
            const auto match = NS::ConvertToLanguageCode(language);
            if (!match) continue;
            if ((pass == 0 && letters(*match) != own) || (pass == 1 && letters(*match) != english)) continue;
            for (std::size_t i = 0; i < codes.size(); ++i)
                if (codes[i] == *match) return static_cast<int>(i);
        }
    }
    return chosen;
}

int eden_game_language(const char* rom_path, const char* keys_dir, uint64_t title_id, int chosen) {
    return GameLanguage(rom_path, keys_dir, title_id, chosen, false);
}

int eden_game_language_current(const char* rom_path, const char* keys_dir, uint64_t title_id, int chosen) {
    return GameLanguage(rom_path, keys_dir, title_id, chosen, true);
}

int eden_game_addons(uint64_t title_id, const char* rom_path, char* update_version, size_t capacity,
                     unsigned* dlc_count) {
    if (update_version && capacity) update_version[0] = '\0';
    if (dlc_count) *dlc_count = 0;
    const auto& scanned = ScannedAddOns();
    const auto found = scanned.find(FileSys::GetBaseTitleID(title_id));
    if (!title_id || found == scanned.end()) return 0;
    std::string version;
    if (rom_path) {
        if (const ScannedUpdate* update = FindScannedUpdate(title_id, rom_path)) version = update->version;
    } else {
        version = found->second.update;
    }
    if (update_version && capacity) std::snprintf(update_version, capacity, "%s", version.c_str());
    if (dlc_count) *dlc_count = found->second.dlc;
    return !version.empty() || found->second.dlc != 0;
}

namespace {
// The save folder name of the profile games use (profiles.h), as Eden's save paths spell it.
// Without a profile file (no game has run yet) the one existing user save folder is used.
std::string EdenUserFolder(const std::filesystem::path& saves, std::string& error) {
    // The chosen profile's (profiles.h): a save goes in and comes out for whoever is playing.
    if (const auto profiles = Eden::Profiles::Read(); !profiles.empty())
        return profiles[static_cast<std::size_t>(Eden::Profiles::CurrentIndex())].Key();
    std::error_code list_error;
    std::vector<std::string> users;
    for (const auto& entry : Eden::RyujinxSaves::ListFolder(saves, list_error)) {
        const std::string name = entry.path().filename().string();
        if (name.size() == 32 && name != std::string(32, '0')) users.push_back(name);
    }
    if (users.size() == 1) return users.front();
    error = "start any game once first, so ProsperoEden creates its user";
    return {};
}
} // namespace

namespace {
struct SaveSource {
    int kind = EDEN_SAVE_NONE;
    std::vector<Eden::RyujinxSaves::Save> saves;
};
// A save folder copied by hand comes before a Ryujinx data folder: it names the game itself.
SaveSource FindSaveSource(uint64_t title_id) {
    std::string error;
    SaveSource source;
    source.saves = Eden::RyujinxSaves::FindFolderSaves(Eden::AssetsPath("save-import"), title_id, error);
    if (!source.saves.empty()) {
        source.kind = EDEN_SAVE_FOLDER;
        return source;
    }
    source.saves = Eden::RyujinxSaves::FindSaves(Eden::AssetsPath("ryujinx"), title_id, error);
    if (!source.saves.empty()) source.kind = EDEN_SAVE_RYUJINX;
    return source;
}
std::string TitleName(uint64_t title_id) {
    char title[17];
    std::snprintf(title, sizeof(title), "%016llX", static_cast<unsigned long long>(title_id));
    return title;
}
std::string TimeStamp() {
    char stamp[32] = "now";
    const std::time_t now = std::time(nullptr);
    if (const std::tm* local = std::localtime(&now)) std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", local);
    return stamp;
}
void PutPath(char* path, size_t capacity, const std::string& value) {
    if (path && capacity) std::snprintf(path, capacity, "%s", value.c_str());
}
} // namespace

int eden_save_import_source(uint64_t title_id) {
    return title_id ? FindSaveSource(title_id).kind : EDEN_SAVE_NONE;
}

int eden_save_import(uint64_t title_id, char* path, size_t capacity) {
    namespace fs = std::filesystem;
    PutPath(path, capacity, "");
    const SaveSource source = title_id ? FindSaveSource(title_id) : SaveSource{};
    if (source.saves.empty()) return EDEN_SAVE_NOTHING;
    std::string error;
    const fs::path root = fs::path{Eden::UserDir()} / "nand" / "user" / "save" / "0000000000000000";
    const std::string user = EdenUserFolder(root, error);
    if (user.empty()) {
        Eden::Report("save import", error.c_str());
        return EDEN_SAVE_NO_USER;
    }
    const std::string title = TitleName(title_id);
    const fs::path backups = fs::path{Eden::kDataDir} / "backup" / "save-import";
    bool replaced = false;
    if (!Eden::RyujinxSaves::Import(source.saves, root / user / title, root / std::string(32, '0') / title, backups,
                                    title + "-" + TimeStamp(), error, &replaced)) {
        Eden::Report("save import", error.c_str());
        return EDEN_SAVE_FAILED;
    }
    if (replaced) PutPath(path, capacity, backups.string());
    Eden::Report("save import", (title + (source.kind == EDEN_SAVE_FOLDER ? " from save-import" : " from ryujinx")).c_str());
    return EDEN_SAVE_DONE;
}

int eden_save_export(uint64_t title_id, char* path, size_t capacity) {
    namespace fs = std::filesystem;
    PutPath(path, capacity, "");
    if (!title_id) return EDEN_SAVE_NOTHING;
    std::string error;
    const fs::path root = fs::path{Eden::UserDir()} / "nand" / "user" / "save" / "0000000000000000";
    const std::string user = EdenUserFolder(root, error);
    if (user.empty()) return EDEN_SAVE_NOTHING;
    const std::string title = TitleName(title_id);
    const fs::path target = fs::path{Eden::AssetsPath("save-export")} / (title + "-" + TimeStamp());
    if (!Eden::RyujinxSaves::Export(root / user / title, root / std::string(32, '0') / title, target, error)) {
        Eden::Report("save export", error.c_str());
        return error == "no save yet" ? EDEN_SAVE_NOTHING : EDEN_SAVE_FAILED;
    }
    PutPath(path, capacity, target.string());
    Eden::Report("save export", target.string().c_str());
    return EDEN_SAVE_DONE;
}

const char* eden_startup_error() {
    static const std::string error = []() -> std::string {
        try {
            const std::string keys = Eden::AssetsPath("keys");
            const std::string firmware = Eden::AssetsPath("firmware");
            Common::FS::SetEdenPath(Common::FS::EdenPath::KeysDir, keys);
            FileSys::RealVfsFilesystem vfs;
            const auto prod = vfs.OpenFile(std::string{keys} + "/prod.keys", FileSys::OpenMode::Read);
            if (!prod || !prod->GetSize())
                return "Missing or empty keys/prod.keys in " + Eden::AssetsDir() + ".";
            auto& manager = Core::Crypto::KeyManager::Instance();
            if (!manager.HasKey(Core::Crypto::S256KeyType::Header))
                return "prod.keys could not supply an NCA header key. Replace it with a valid key dump.";
            std::error_code ec;
#if defined(__PROSPERO__)
            const auto entries = Eden::ReadNativeDirectory(firmware, ec);
#else
            std::vector<std::filesystem::directory_entry> entries;
            for (std::filesystem::directory_iterator it{firmware, ec}, end; !ec && it != end; it.increment(ec))
                entries.push_back(*it);
#endif
            if (ec) return "Cannot read firmware/ in " + Eden::AssetsDir() + ". Install extracted firmware NCAs.";
            unsigned count = 0;
            bool version = false;
            for (const auto& entry : entries) {
                if (entry.path().extension() != ".nca") continue;
                ++count;
                const auto file = vfs.OpenFile(entry.path().string(), FileSys::OpenMode::Read);
                if (!file) return "A firmware NCA cannot be read. Reinstall the firmware dump.";
                FileSys::NCA nca(file);
                if (nca.GetStatus() != Loader::ResultStatus::Success)
                    return "Firmware NCA validation failed (code " +
                        std::to_string(static_cast<unsigned>(nca.GetStatus())) +
                        "). Check that firmware and prod.keys are compatible.";
                if (nca.GetTitleId() == 0x0100000000000809ULL && nca.GetRomFS()) {
                    const auto romfs = FileSys::ExtractRomFS(nca.GetRomFS());
                    const auto file = romfs ? romfs->GetFile("file") : FileSys::VirtualFile{};
                    version |= file && file->GetSize() >= 0x100 && file->ReadBytes(0x100).size() == 0x100;
                }
            }
            if (!count) return "No firmware NCAs found in " + Eden::AssetsPath("firmware") + ".";
            if (!version) return "Firmware SystemVersion data is missing or unreadable. Install a complete firmware dump.";
            return {};
        } catch (...) {
            return "Setup validation failed. Check that firmware and key files are readable and valid.";
        }
    }();
    return error.c_str();
}

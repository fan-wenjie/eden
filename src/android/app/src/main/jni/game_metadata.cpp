// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <mutex>

#include <android/log.h>

#include "binder.h"
#include "common/container/unordered_map.h"
#include "core/core.h"
#include "core/file_sys/fs_filesystem.h"
#include "core/file_sys/patch_manager.h"
#include "core/loader/loader.h"
#include "core/loader/nro.h"
#include "native.h"

static void MetaLog(const char* step, const std::string& path) {
    __android_log_print(ANDROID_LOG_INFO, "EDEN-META", "%s: %s", step, path.c_str());
}

struct RomMetadata {
    std::string title;
    u64 programId;
    std::string developer;
    std::string version;
    std::vector<u8> icon;
    std::vector<u8> banner;
    std::vector<u8> logo;
    bool isHomebrew;
};

// Read and written from whichever thread asks (game-list scan, icon loads,
// properties screens), and cleared by resetMetadata() - possibly while another
// thread is mid-lookup.
static std::mutex m_rom_metadata_mutex;
static Common::unordered_map<std::string, RomMetadata> m_rom_metadata_cache;

RomMetadata CacheRomMetadata(const std::string& path) {
    MetaLog("cache begin", path);
    const auto vfs = EmulationSession::GetInstance().System().GetFilesystem();
    if (!vfs) {
        MetaLog("cache no vfs", path);
        return {};
    }

    const auto file = Core::GetGameFileFromPath(vfs, path);
    auto loader = Loader::GetLoader(EmulationSession::GetInstance().System(), file, 0, 0);
    if (!loader) {
        MetaLog("cache no loader", path);
        return {};
    }

    RomMetadata entry;
    MetaLog("cache read title", path);
    loader->ReadTitle(entry.title);
    MetaLog("cache read program id", path);
    loader->ReadProgramId(entry.programId);
    MetaLog("cache read icon", path);
    loader->ReadIcon(entry.icon);
    MetaLog("cache read banner", path);
    loader->ReadBanner(entry.banner);
    MetaLog("cache read logo", path);
    loader->ReadLogo(entry.logo);

    MetaLog("cache control", path);
    const FileSys::PatchManager pm{
        entry.programId, EmulationSession::GetInstance().System().GetFileSystemController(),
        EmulationSession::GetInstance().System().GetContentProvider()};
    const auto control = pm.GetControlMetadata();

    if (control.first != nullptr) {
        entry.developer = control.first->GetDeveloperName();
        entry.version = control.first->GetVersionString();
    } else {
        FileSys::NACP nacp;
        if (loader->ReadControlData(nacp) == Loader::ResultStatus::Success) {
            entry.developer = nacp.GetDeveloperName();
        } else {
            entry.developer = "";
        }

        entry.version = "1.0.0";
    }

    MetaLog("cache nro check", path);
    if (loader->GetFileType() == Loader::FileType::NRO) {
        auto loader_nro = reinterpret_cast<Loader::AppLoader_NRO*>(loader.get());
        entry.isHomebrew = loader_nro->IsHomebrew();
    } else {
        entry.isHomebrew = false;
    }

    {
        std::scoped_lock lock{m_rom_metadata_mutex};
        m_rom_metadata_cache[path] = entry;
    }
    MetaLog("cache done", path);

    return entry;
}

RomMetadata GetRomMetadata(const std::string& path, bool reload = false) {
    if (!reload) {
        std::scoped_lock lock{m_rom_metadata_mutex};
        if (auto search = m_rom_metadata_cache.find(path);
            search != m_rom_metadata_cache.end()) {
            return search->second;
        }
    }

    // Loaded outside the lock so one slow container doesn't stall every other lookup.
    return CacheRomMetadata(path);
}

void Binder::GameMetadata_getIsValid(const std::string& path, bool* ret) {
    MetaLog("isValid begin", path);
    const auto vfs = EmulationSession::GetInstance().System().GetFilesystem();
    if (!vfs) {
        *ret = false;
        return;
    }

    const auto file = vfs->OpenFile(path, FileSys::OpenMode::Read);
    if (!file) {
        *ret = false;
        return;
    }

    auto loader = Loader::GetLoader(EmulationSession::GetInstance().System(), file);
    if (!loader) {
        *ret = false;
        return;
    }

    const auto file_type = loader->GetFileType();
    if (file_type == Loader::FileType::Unknown || file_type == Loader::FileType::Error) {
        *ret = false;
        return;
    }

    MetaLog("isValid bootable", path);
    if ((file_type == Loader::FileType::NSP || file_type == Loader::FileType::XCI ||
         file_type == Loader::FileType::NSZ || file_type == Loader::FileType::XCZ) &&
        !Loader::IsBootableGameContainer(file, file_type)) {
        *ret = false;
        return;
    }

    u64 program_id = 0;
    MetaLog("isValid program id", path);
    Loader::ResultStatus res = loader->ReadProgramId(program_id);
    *ret = res == Loader::ResultStatus::Success;
    MetaLog("isValid done", path);
    return;
}

void Binder::GameMetadata_getTitle(const std::string& path, std::string* ret) {
    *ret = GetRomMetadata(path).title;
    return;
}

void Binder::GameMetadata_getProgramId(const std::string& path, std::string* ret) {
    *ret = std::to_string(GetRomMetadata(path).programId);
    return;
}

void Binder::GameMetadata_getDeveloper(const std::string& path, std::string* ret) {
    *ret = GetRomMetadata(path).developer;
    return;
}

void Binder::GameMetadata_getVersion(const std::string& path, bool reload, std::string* ret) {
    *ret = GetRomMetadata(path, reload).version;
    return;
}

void Binder::GameMetadata_getIcon(const std::string& path, std::vector<uint8_t>* ret) {
    *ret = GetRomMetadata(path).icon;
    return;
}

void Binder::GameMetadata_getBanner(const std::string& path, std::vector<uint8_t>* ret) {
    *ret = GetRomMetadata(path).banner;
    return;
}

void Binder::GameMetadata_getLogo(const std::string& path, std::vector<uint8_t>* ret) {
    *ret = GetRomMetadata(path).logo;
    return;
}

void Binder::GameMetadata_getIsHomebrew(const std::string& path, bool* ret) {
    *ret = GetRomMetadata(path).isHomebrew;
    return;
}

void Binder::GameMetadata_resetMetadata() {
    std::scoped_lock lock{m_rom_metadata_mutex};
    m_rom_metadata_cache.clear();
    return;
}

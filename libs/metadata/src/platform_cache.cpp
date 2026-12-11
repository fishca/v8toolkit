#include "v8/metadata/platform_cache.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <vector>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

#include "v8/storage/database.h"
#include "v8/storage/inflate.h"

namespace v8::metadata {
namespace {

#ifdef _WIN32
/// Имена процессов платформы: толстый клиент и конфигуратор (`1cv8.exe`),
/// тонкий клиент (`1cv8c.exe`), автономный сервер (`1cv8s.exe`).  Раньше
/// проверялся только `1cv8.exe`, и сброс кэша мог увести каталог у живого
/// тонкого клиента — после этого 1С не открывала базу.
bool isPlatformExecutableName(const wchar_t* name) {
    constexpr const wchar_t* kNames[] = {L"1cv8.exe", L"1cv8c.exe", L"1cv8s.exe",
                                         L"1cv8t.exe"};
    for (const wchar_t* candidate : kNames) {
        if (_wcsicmp(name, candidate) == 0) {
            return true;
        }
    }
    return false;
}
#endif

}  // namespace

bool isPlatformRunning() {
#ifdef _WIN32
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (isPlatformExecutableName(entry.szExeFile)) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
#else
    return false;
#endif
}

namespace {

std::optional<std::string> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return data;
}

/// uuid корневого объекта конфигурации из строки `root` таблицы CONFIG.
std::optional<std::string> configurationUuid(const std::filesystem::path& databaseFile) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(databaseFile, &error);
    if (!database) {
        return std::nullopt;
    }
    const v8::storage::Table* table = database->findTable(u"CONFIG");
    if (table == nullptr) {
        return std::nullopt;
    }
    const std::vector<v8::storage::Field>& fields = table->fields();
    std::size_t nameIndex = fields.size();
    std::size_t dataIndex = fields.size();
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].name == u"FILENAME") {
            nameIndex = i;
        } else if (fields[i].name == u"BINARYDATA") {
            dataIndex = i;
        }
    }
    if (nameIndex == fields.size() || dataIndex == fields.size()) {
        return std::nullopt;
    }
    for (std::uint32_t record = 0; record < table->recordCount(); ++record) {
        v8::storage::Record row;
        if (!table->readRecord(record, row, &error) || row.deleted) {
            continue;
        }
        const std::size_t neededIndex =
            nameIndex > dataIndex ? nameIndex : dataIndex;
        if (row.values.size() <= neededIndex) {
            continue;
        }
        const std::u16string& name = row.values[nameIndex].text;
        if (name.find(u"root") == std::u16string::npos || name.size() > 8) {
            continue;
        }
        const v8::storage::Value& value = row.values[dataIndex];
        std::vector<std::uint8_t> stored = value.bytes;
        if (stored.empty() && !value.blob.empty()) {
            if (!table->readBlob(value.blob, stored, &error)) {
                continue;
            }
        }
        if (stored.empty()) {
            continue;
        }
        const std::optional<std::vector<std::uint8_t>> inflated =
            v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, &error);
        if (!inflated.has_value()) {
            continue;
        }
        const std::string text(inflated->begin(), inflated->end());
        const std::size_t first = text.find(',');
        const std::size_t second = text.find(',', first + 1);
        if (first == std::string::npos || second == std::string::npos) {
            return std::nullopt;
        }
        return text.substr(first + 1, second - first - 1);
    }
    return std::nullopt;
}

}  // namespace

std::size_t invalidatePlatformCache(const std::filesystem::path& databaseFile,
                                   std::u16string* error) {
    (void)error;
    if (isPlatformRunning()) {
        return 0;  // 1С перезапишет кэш при закрытии — трогать нельзя
    }
    const std::optional<std::string> uuid = configurationUuid(databaseFile);
    if (!uuid.has_value()) {
        return 0;
    }
#if defined(_MSC_VER)
    char* localAppDataRaw = nullptr;
    std::size_t localAppDataSize = 0;
    if (_dupenv_s(&localAppDataRaw, &localAppDataSize, "LOCALAPPDATA") != 0 ||
        localAppDataRaw == nullptr) {
        return 0;
    }
    const std::filesystem::path root =
        std::filesystem::path(localAppDataRaw) / "1C" / "1cv8";
    free(localAppDataRaw);
#else
    const char* localAppData = std::getenv("LOCALAPPDATA");
    if (localAppData == nullptr) {
        return 0;
    }
    const std::filesystem::path root = std::filesystem::path(localAppData) / "1C" / "1cv8";
#endif
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        return 0;
    }
    std::size_t count = 0;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator(root, ec)) {
        if (!entry.is_directory(ec)) {
            continue;
        }
        // Резервные копии кэша не трогаем: иначе они множатся суффиксами.
        if (entry.path().filename().u16string().find(u".bak") != std::u16string::npos) {
            continue;
        }
        const std::filesystem::path versions = entry.path() / "Config" / "ConfigCacheVersions";
        const std::optional<std::string> data = readFile(versions);
        if (!data.has_value() || data->find(*uuid) == std::string::npos) {
            continue;
        }
        const std::filesystem::path backup =
            entry.path().string() + ".bak-v8toolkit";
        std::filesystem::remove_all(backup, ec);
        std::filesystem::rename(entry.path(), backup, ec);
        if (!ec) {
            ++count;
        }
    }
    return count;
}

}  // namespace v8::metadata

#include "page_store.h"

#include "v8/base/string_utils.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace v8::storage {
namespace {

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

std::u16string describeIo(const std::filesystem::path& path, const char* what) {
    return ascii(what) + path.u16string();
}

#if defined(_WIN32)
/// Причина отказа файловой операции словами: «занят другой программой» и «нет
/// прав» — разные беды, и совет пользователю у них разный.  Молчаливый отказ
/// Windows превращался в общее «не удалось заменить файл» и не подсказывал, что
/// рядом открыт Конфигуратор 1С.
std::u16string winErrorText(DWORD code) {
    switch (code) {
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return u"файл занят другой программой — закройте Конфигуратор 1С или другую "
               u"программу, открывшую базу";
    case ERROR_ACCESS_DENIED:
        return u"нет прав на запись (файл только для чтения или запрещён политикой)";
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return u"на диске нет места";
    default:
        return u"код ошибки Windows " + std::u16string(std::to_wstring(code).begin(),
                                                      std::to_wstring(code).end());
    }
}

std::u16string describeCopyFailure(const std::error_code& code) {
    return winErrorText(static_cast<DWORD>(code.value())) + u" [" + ascii(code.message()) + u"]";
}
#else
std::u16string describeCopyFailure(const std::error_code& code) {
    return ascii(code.message());
}
#endif


std::u16string describeOffset(std::uint64_t offset) {
    return u"смещение " + ascii(std::to_string(offset));
}

/// Timestamp for the backup name, local time: YYYYmmdd-HHMMSS.
std::string timestampText() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t moment = std::chrono::system_clock::to_time_t(now);
    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &moment);
#else
    localtime_r(&moment, &parts);
#endif
    std::array<char, 32> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%04d%02d%02d-%02d%02d%02d",
                  parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour,
                  parts.tm_min, parts.tm_sec);
    return std::string(buffer.data());
}

bool syncToDisk(const std::filesystem::path& path, std::u16string* error) {
#if defined(_WIN32)
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (error != nullptr) {
            *error = describeIo(path, "Не удалось открыть файл для сброса на диск: ");
        }
        return false;
    }
    const BOOL ok = FlushFileBuffers(handle);
    CloseHandle(handle);
    if (ok == FALSE) {
        if (error != nullptr) {
            *error = describeIo(path, "Не удалось сбросить файл на диск: ");
        }
        return false;
    }
    return true;
#else
    const int descriptor = ::open(path.c_str(), O_RDONLY);
    if (descriptor < 0) {
        if (error != nullptr) {
            *error = describeIo(path, "Не удалось открыть файл для сброса на диск: ");
        }
        return false;
    }
    const int result = ::fsync(descriptor);
    ::close(descriptor);
    if (result != 0) {
        if (error != nullptr) {
            *error = describeIo(path, "Не удалось сбросить файл на диск: ");
        }
        return false;
    }
    return true;
#endif
}

std::u16string describeCopyFailure(const std::error_code& code);

bool replaceFile(const std::filesystem::path& from, const std::filesystem::path& to,
                 std::u16string* error) {
#if defined(_WIN32)
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) == FALSE) {
        DWORD code = ::GetLastError();
        // ACCESS_DENIED Windows отдаёт и когда файл занят чужой программой:
        // пробуем взять его эксклюзивно, чтобы совет был точным.
        if (code == ERROR_ACCESS_DENIED) {
            const HANDLE probe =
                ::CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
            if (probe == INVALID_HANDLE_VALUE) {
                const DWORD probeCode = ::GetLastError();
                if (probeCode == ERROR_SHARING_VIOLATION || probeCode == ERROR_LOCK_VIOLATION) {
                    code = probeCode;
                }
            } else {
                ::CloseHandle(probe);
            }
        }
        if (error != nullptr) {
            *error = u"Не удалось заменить файл базы " + to.u16string() + u": " + winErrorText(code);
        }
        return false;
    }
    return true;
#else
    if (::rename(from.c_str(), to.c_str()) != 0) {
        if (error != nullptr) {
            *error = u"Не удалось заменить файл базы " + to.u16string() + u": " +
                     v8::base::fromUtf8(std::strerror(errno));
        }
        return false;
    }
    return true;
#endif
}

bool openReadWrite(std::fstream& stream, const std::filesystem::path& path) {
    stream.open(path, std::ios::in | std::ios::out | std::ios::binary);
    return static_cast<bool>(stream);
}

} // namespace

bool checkTargetWritable(const std::filesystem::path& target, std::u16string* error) {
    std::error_code existsCode;
    if (!std::filesystem::exists(target, existsCode)) {
        return true; // новый файл: делить его не с кем
    }
#if defined(_WIN32)
    // Эксклюзивное открытие: если файл уже открыт другой программой (1С
    // держит его без FILE_SHARE_DELETE), Windows отказывает, и мы узнаём об
    // этом до того, как что-то записали.
    const HANDLE handle = ::CreateFileW(target.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD code = ::GetLastError();
        if (error != nullptr) {
            if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION ||
                code == ERROR_ACCESS_DENIED) {
                *error = u"Файл базы открыт другой программой: закройте Конфигуратор или "
                         u"клиент 1С и повторите запись — поверх открытой базы писать нельзя, "
                         u"она перестанет открываться. Файл: " +
                         target.u16string();
            } else {
                *error = describeIo(target, "Файл базы недоступен для записи: ") + u" (" +
                         winErrorText(code) + u")";
            }
        }
        return false;
    }
    ::CloseHandle(handle);
    return true;
#else
    const int descriptor = ::open(target.c_str(), O_RDWR);
    if (descriptor < 0) {
        if (error != nullptr) {
            *error = describeIo(target, "Файл базы недоступен для записи: ") +
                     ascii(std::strerror(errno));
        }
        return false;
    }
    ::close(descriptor);
    return true;
#endif
}

PageStore::PageStore(std::filesystem::path target, std::filesystem::path working)
    : target_(std::move(target)), working_(std::move(working)) {}

PageStore::~PageStore() {
    if (stream_.is_open()) {
        stream_.close();
    }
    if (!committed_) {
        std::error_code ignored;
        std::filesystem::remove(working_, ignored);
    }
}

std::shared_ptr<PageStore> PageStore::open(const std::filesystem::path& target,
                                           const std::filesystem::path& working,
                                           std::u16string* error) {
    std::error_code code;
    if (!std::filesystem::exists(target, code)) {
        if (error != nullptr) {
            *error = u"Файл базы не найден: " + target.u16string();
        }
        return nullptr;
    }
    std::filesystem::remove(working, code);
    std::filesystem::copy_file(target, working, std::filesystem::copy_options::overwrite_existing,
                               code);
    if (code) {
        if (error != nullptr) {
            *error = u"Не удалось создать рабочую копию базы " + target.u16string() + u": " +
                     describeCopyFailure(code);
        }
        return nullptr;
    }
    auto store = std::shared_ptr<PageStore>(new PageStore(target, working));
    if (!openReadWrite(store->stream_, working)) {
        if (error != nullptr) {
            *error = u"Не удалось открыть рабочую копию базы: " + working.u16string();
        }
        return nullptr;
    }
    return store;
}

std::shared_ptr<PageStore> PageStore::createBlank(const std::filesystem::path& target,
                                                  const std::filesystem::path& working,
                                                  std::uint32_t pageSize,
                                                  std::uint32_t pageCount,
                                                  std::u16string* error) {
    if (pageSize == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return nullptr;
    }
    std::error_code code;
    std::filesystem::remove(working, code);
    {
        std::ofstream stream(working, std::ios::binary | std::ios::trunc);
        if (!stream) {
            if (error != nullptr) {
                *error = u"Не удалось создать файл: " + working.u16string();
            }
            return nullptr;
        }
        const std::vector<char> zeros(
            static_cast<std::size_t>(pageSize) * pageCount, '\0');
        stream.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        if (!stream) {
            if (error != nullptr) {
                *error = u"Не удалось создать файл: " + working.u16string();
            }
            return nullptr;
        }
    }
    auto store = std::shared_ptr<PageStore>(new PageStore(target, working));
    store->page_size_ = pageSize;
    store->page_count_ = pageCount;
    if (!openReadWrite(store->stream_, working)) {
        if (error != nullptr) {
            *error = u"Не удалось открыть файл: " + working.u16string();
        }
        return nullptr;
    }
    return store;
}

void PageStore::discard() {
    if (stream_.is_open()) {
        stream_.close();
    }
    if (!committed_) {
        std::error_code ignored;
        std::filesystem::remove(working_, ignored);
    }
}

bool PageStore::refreshPageCount(std::u16string* error) {
    if (page_size_ == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return false;
    }
    std::error_code code;
    const std::uint64_t size = std::filesystem::file_size(working_, code);
    if (code || size % page_size_ != 0) {
        if (error != nullptr) {
            *error = u"Размер файла базы не кратен размеру страницы: " + working_.u16string();
        }
        return false;
    }
    page_count_ = static_cast<std::uint32_t>(size / page_size_);
    return true;
}

bool PageStore::readAt(std::uint64_t offset, std::span<std::uint8_t> buffer,
                       std::u16string* error) {
    const std::uint64_t size = byteSize();
    if (offset > size || buffer.size() > size - offset) {
        if (error != nullptr) {
            *error = u"Чтение за пределами файла базы: " + describeOffset(offset);
        }
        return false;
    }
    stream_.clear();
    stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось прочитать файл базы: ");
        }
        return false;
    }
    stream_.read(reinterpret_cast<char*>(buffer.data()),
                 static_cast<std::streamsize>(buffer.size()));
    if (stream_.gcount() != static_cast<std::streamsize>(buffer.size())) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось прочитать файл базы: ");
        }
        return false;
    }
    return true;
}

bool PageStore::writeAt(std::uint64_t offset, std::span<const std::uint8_t> buffer,
                        std::u16string* error) {
    const std::uint64_t size = byteSize();
    if (offset > size || buffer.size() > size - offset) {
        if (error != nullptr) {
            *error = u"Запись за пределами файла базы: " + describeOffset(offset);
        }
        return false;
    }
    stream_.clear();
    stream_.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось записать файл базы: ");
        }
        return false;
    }
    stream_.write(reinterpret_cast<const char*>(buffer.data()),
                  static_cast<std::streamsize>(buffer.size()));
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось записать файл базы: ");
        }
        return false;
    }
    return true;
}

bool PageStore::readPage(std::uint32_t page, std::span<std::uint8_t> buffer,
                         std::u16string* error) {
    if (page_size_ == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return false;
    }
    if (buffer.size() != page_size_) {
        if (error != nullptr) {
            *error = u"Буфер не совпадает по размеру со страницей базы";
        }
        return false;
    }
    if (page >= page_count_) {
        if (error != nullptr) {
            *error = u"Страница " + ascii(std::to_string(page)) + u" за пределами файла базы";
        }
        return false;
    }
    return readAt(static_cast<std::uint64_t>(page) * page_size_, buffer, error);
}

bool PageStore::writePage(std::uint32_t page, std::span<const std::uint8_t> buffer,
                          std::u16string* error) {
    if (page_size_ == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return false;
    }
    if (buffer.size() != page_size_) {
        if (error != nullptr) {
            *error = u"Буфер не совпадает по размеру со страницей базы";
        }
        return false;
    }
    if (page >= page_count_) {
        if (error != nullptr) {
            *error = u"Страница " + ascii(std::to_string(page)) + u" за пределами файла базы";
        }
        return false;
    }
    return writeAt(static_cast<std::uint64_t>(page) * page_size_, buffer, error);
}

bool PageStore::appendPages(std::uint32_t count, std::uint32_t* first, std::u16string* error) {
    if (count == 0) {
        if (first != nullptr) {
            *first = page_count_;
        }
        return true;
    }
    if (page_size_ == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return false;
    }
    const std::uint64_t offset = byteSize();
    const auto bytes = static_cast<std::uint64_t>(count) * page_size_;
    if (first != nullptr) {
        *first = page_count_;
    }
    stream_.clear();
    stream_.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось расширить файл базы: ");
        }
        return false;
    }
    const std::vector<char> zeros(static_cast<std::size_t>(bytes), '\0');
    stream_.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось расширить файл базы: ");
        }
        return false;
    }
    page_count_ += count;
    return true;
}

bool PageStore::flushBuffers(std::u16string* error) {
    stream_.flush();
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIo(working_, "Не удалось записать файл базы: ");
        }
        return false;
    }
    return true;
}

bool PageStore::flush(std::u16string* error) {
    if (!flushBuffers(error)) {
        return false;
    }
    return syncToDisk(working_, error);
}

bool PageStore::commit(bool keepBackup, std::u16string* error) {
    if (committed_) {
        return true;
    }
    // Перед заменой файла ещё раз убеждаемся, что его никто не открыл за время
    // правки: замена под открытой 1С оставит в базе смесь двух состояний.
    if (!checkTargetWritable(target_, error)) {
        return false;
    }
    if (!flush(error)) {
        return false;
    }
    if (keepBackup) {
        std::error_code code;
        if (std::filesystem::exists(target_, code)) {
            const std::filesystem::path backup = target_.string() + ".bak-" + timestampText();
            std::filesystem::copy_file(target_, backup,
                                       std::filesystem::copy_options::overwrite_existing, code);
            if (code) {
                if (error != nullptr) {
                    *error = u"Не удалось создать резервную копию базы: " + backup.u16string();
                }
                return false;
            }
        }
    }
    if (stream_.is_open()) {
        stream_.close();
    }
    if (!replaceFile(working_, target_, error)) {
        return false;
    }
    committed_ = true;
    return true;
}

} // namespace v8::storage

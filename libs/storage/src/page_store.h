#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>

#include "v8/storage/page_file.h"

namespace v8::storage {

/// Проверяет, что файл базы можно писать: его не держит открытым другая
/// программа (Конфигуратор или клиент 1С, отладчик, наш же второй экземпляр).
///
/// Запись поверх открытой базы 1С — самая дорогая ошибка: платформа держит
/// страницы и кэш конфигурации в памяти и после нашей замены файла
/// перезаписывает его своими страницами.  В итоге в файле оказывается смесь
/// двух состояний, и база перестаёт открываться.  Поэтому редактор спрашивает
/// разрешение у операционной системы, а не у списка процессов.
bool checkTargetWritable(const std::filesystem::path& target, std::u16string* error);

/// Writable working copy of a 1CD file.
///
/// The target file is never modified while the store is open: all page writes
/// go to a separate `working` file, and the single commit point (`commit`)
/// flushes it to disk, keeps a backup and atomically replaces the target.
/// Any failure before `commit` leaves the target byte-for-byte untouched.
///
/// The store is deliberately page-agnostic about the database layout: it knows
/// the page size and the page count, appends zero pages at the end of the file
/// and updates nothing else.  All format knowledge lives in ObjectWriter.
class PageStore : public PageSource {
public:
    using PageSource::readPage;

    /// Copies `target` to `working` and opens the copy for reading and writing.
    /// An existing `working` file is removed first.
    static std::shared_ptr<PageStore> open(const std::filesystem::path& target,
                                           const std::filesystem::path& working,
                                           std::u16string* error);

    /// Creates a blank `working` file of `pageCount` zero pages; `commit`
    /// replaces `target` with it.  Used by the repacker, which builds a file
    /// from scratch instead of patching the existing one.
    static std::shared_ptr<PageStore> createBlank(const std::filesystem::path& target,
                                                  const std::filesystem::path& working,
                                                  std::uint32_t pageSize,
                                                  std::uint32_t pageCount,
                                                  std::u16string* error);

    PageStore(const PageStore&) = delete;
    PageStore& operator=(const PageStore&) = delete;
    ~PageStore() override;

    /// Removes the working copy without touching the target.
    void discard();

    const std::filesystem::path& targetPath() const {
        return target_;
    }
    const std::filesystem::path& workingPath() const {
        return working_;
    }
    std::uint32_t pageSize() const override {
        return page_size_;
    }
    void setPageSize(std::uint32_t size) {
        page_size_ = size;
    }
    std::uint64_t pageCount() const override {
        return page_count_;
    }
    /// Recomputes the page count from the current file size; call after
    /// setPageSize() when the store was opened with an existing file.
    bool refreshPageCount(std::u16string* error);
    std::uint64_t byteSize() const {
        return static_cast<std::uint64_t>(page_count_) * page_size_;
    }
    bool committed() const {
        return committed_;
    }

    bool readAt(std::uint64_t offset, std::span<std::uint8_t> buffer, std::u16string* error);
    bool writeAt(std::uint64_t offset, std::span<const std::uint8_t> buffer,
                 std::u16string* error);
    bool readPage(std::uint32_t page, std::span<std::uint8_t> buffer,
                  std::u16string* error = nullptr) override;
    bool writePage(std::uint32_t page, std::span<const std::uint8_t> buffer,
                   std::u16string* error);

    /// Appends `count` zero-filled pages; `first` receives the number of the
    /// first new page.  This only extends the file: page numbers freed by a
    /// rewrite are recorded in the free-page list (FreePageSpace) and handed
    /// out again from there, see ADR-0029.
    bool appendPages(std::uint32_t count, std::uint32_t* first, std::u16string* error);

    /// Flushes the working copy to stable storage.
    bool flush(std::u16string* error);

    /// Flushes the write buffers into the operating system, keeping the
    /// working copy open.  A fresh reader of the same file then sees every
    /// byte written so far; the editor needs it before re-reading its own
    /// working copy.
    bool flushBuffers(std::u16string* error);

    /// Flushes, keeps (or skips) the backup and atomically replaces the target
    /// with the working copy.  After a successful commit the store is closed.
    bool commit(bool keepBackup, std::u16string* error);

private:
    PageStore(std::filesystem::path target, std::filesystem::path working);

    std::filesystem::path target_;
    std::filesystem::path working_;
    std::fstream stream_;
    std::uint32_t page_size_ = 0;
    std::uint32_t page_count_ = 0;
    bool committed_ = false;
};

} // namespace v8::storage

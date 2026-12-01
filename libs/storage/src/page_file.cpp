#include "v8/storage/page_file.h"

#include <system_error>

namespace v8::storage {
namespace {

std::u16string describeIoFailure(const std::filesystem::path& path) {
    return u"Не удалось прочитать файл базы: " + path.u16string();
}

std::u16string describeOffset(std::uint64_t offset) {
    const std::string digits = std::to_string(offset);
    return u"смещение " + std::u16string(digits.begin(), digits.end());
}

} // namespace

bool PageSource::readPage(std::uint32_t page, std::vector<std::uint8_t>& out,
                          std::u16string* error) {
    if (pageSize() == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return false;
    }
    out.resize(pageSize());
    return readPage(page, std::span<std::uint8_t>(out), error);
}

PageFile::PageFile(std::filesystem::path path, std::uint64_t byte_size)
    : path_(std::move(path)), byte_size_(byte_size) {}

std::shared_ptr<PageFile> PageFile::open(const std::filesystem::path& path, std::u16string* error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        if (error != nullptr) {
            *error = u"Не удалось открыть файл базы: " + path.u16string();
        }
        return nullptr;
    }

    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    if (size < 0) {
        if (error != nullptr) {
            *error = u"Не удалось определить размер файла базы: " + path.u16string();
        }
        return nullptr;
    }

    auto file = std::shared_ptr<PageFile>(
        new PageFile(path, static_cast<std::uint64_t>(size)));
    file->stream_ = std::move(stream);
    return file;
}

bool PageFile::readAt(std::uint64_t offset, std::span<std::uint8_t> buffer, std::u16string* error) {
    if (offset > byte_size_ || buffer.size() > byte_size_ - offset) {
        if (error != nullptr) {
            *error = u"Чтение за пределами файла базы: " + describeOffset(offset);
        }
        return false;
    }
    stream_.clear();
    stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        if (error != nullptr) {
            *error = describeIoFailure(path_);
        }
        return false;
    }
    stream_.read(reinterpret_cast<char*>(buffer.data()),
                 static_cast<std::streamsize>(buffer.size()));
    if (stream_.gcount() != static_cast<std::streamsize>(buffer.size())) {
        if (error != nullptr) {
            *error = describeIoFailure(path_);
        }
        return false;
    }
    return true;
}

bool PageFile::readPage(std::uint32_t page, std::span<std::uint8_t> buffer,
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
    return readAt(static_cast<std::uint64_t>(page) * page_size_, buffer, error);
}

bool PageFile::readPage(std::uint32_t page, std::vector<std::uint8_t>& out,
                        std::u16string* error) {
    if (page_size_ == 0) {
        if (error != nullptr) {
            *error = u"Размер страницы ещё не известен";
        }
        return false;
    }
    out.resize(page_size_);
    return readPage(page, std::span<std::uint8_t>(out), error);
}

} // namespace v8::storage


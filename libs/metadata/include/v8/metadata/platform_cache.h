#pragma once

#include <filesystem>
#include <string>

namespace v8::metadata {

/// Сбрасывает кэш конфигурации платформы для файловой базы: 1С хранит
/// разобранную конфигурацию в `%LOCALAPPDATA%\1C\1cv8\<guid>\Config` и
/// сверяет её по `ConfigCacheVersions`.  Наши записи в `.1CD` этот кэш не
/// обновляют, поэтому 1С продолжает показывать старое состояние.  Каталог
/// кэша опознаётся по uuid корневого объекта конфигурации внутри
/// `ConfigCacheVersions`; он переименовывается, а не удаляется.
/// Возвращает число сброшенных кэшей; при запущенной 1С ничего не делает.
std::size_t invalidatePlatformCache(const std::filesystem::path& databaseFile,
                                   std::u16string* error);

}  // namespace v8::metadata

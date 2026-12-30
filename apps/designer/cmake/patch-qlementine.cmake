# Точечные правки Qlementine 1.6.0 (MIT).
#
# 1. В lib/src/style/PolishUtils.cpp функция unpolishWidget() удаляла запись из
#    реестра (removeAndDeleteEventFilters → QMap::erase) до того, как дочитывала
#    из неё шрифт и настройки календаря.  Entry после erase — висячий указатель:
#    use-after-free.  В конфигураторе это стабильно валило окно при создании
#    панели команд (Qt 6.11.2, MinGW): коррупция кучи в QWidget::setFont().
#    Правка переносит чистку реестра в конец функции: ниже по коду запись ещё
#    используется.
#
# 2. В lib/src/style/QlementineStyle.cpp подпись закладки QTabBar::RoundedSouth
#    рисуется через tabLocalTransform(), который переворачивает систему
#    координат для формы закладки.  Текст при этом становился вверх ногами.
#    Для южных закладок подпись теперь остаётся в обычной системе координат.
#
# Скрипт идемпотентен и запускается FetchContent PATCH_COMMAND.

if(NOT DEFINED SOURCE_DIR)
    message(FATAL_ERROR "patch-qlementine.cmake: не задан SOURCE_DIR")
endif()

set(_file "${SOURCE_DIR}/lib/src/style/PolishUtils.cpp")
if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "patch-qlementine.cmake: не найден ${_file}")
endif()

file(READ "${_file}" _content)

if(_content MATCHES "v8toolkit: запись реестра")
    message(STATUS "Qlementine уже пропатчен: use-after-free в unpolishWidget")
else()
    set(_before
"    widget->setMaximumSize(entry->maximumSize);
    registry.removeAndDeleteEventFilters(widget);

    unpolishComboBox(widget);")

    set(_after
"    widget->setMaximumSize(entry->maximumSize);
    // v8toolkit: запись реестра должна жить до конца unpolishWidget — ниже
    // из неё читаются шрифт и календарь; чистка перенесена в конец функции.

    unpolishComboBox(widget);")

    string(FIND "${_content}" "${_before}" _position)
    if(_position EQUAL -1)
        message(FATAL_ERROR
            "patch-qlementine.cmake: шаблон для правки не найден — "
            "обновите скрипт под новую версию Qlementine")
    endif()

    string(REPLACE "${_before}" "${_after}" _content "${_content}")
    file(WRITE "${_file}" "${_content}")
    message(STATUS "Qlementine пропатчен: use-after-free в unpolishWidget")
endif()

set(_file "${SOURCE_DIR}/lib/src/style/QlementineStyle.cpp")
if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "patch-qlementine.cmake: не найден ${_file}")
endif()

file(READ "${_file}" _content)

if(_content MATCHES "v8toolkit: нижние закладки")
    message(STATUS "Qlementine уже пропатчен: подпись нижних закладок")
else()
    set(_before
"        // Draw in the local frame of the tab, so the label is rotated on vertical tabs.
        const auto rect = QlementineStyleImpl::tabLocalRect(optTab->shape, optTab->rect);
        QPainterStateGuard tabLabelStateGuard(p);
        p->setTransform(QlementineStyleImpl::tabLocalTransform(optTab->shape, optTab->rect), true);")

    set(_after
"        // Draw in the local frame of the tab, so the label is rotated on vertical tabs.
        const auto rect = QlementineStyleImpl::tabLocalRect(optTab->shape, optTab->rect);
        QPainterStateGuard tabLabelStateGuard(p);
        // v8toolkit: нижние закладки: tabLocalTransform переворачивает систему
        // координат для формы закладки, но подпись от этого становится вверх
        // ногами.  Для South подпись рисуется в обычной системе координат.
        const bool southShape = optTab->shape == QTabBar::RoundedSouth
                                || optTab->shape == QTabBar::TriangularSouth;
        p->setTransform(southShape ? QTransform::fromTranslate(optTab->rect.x(), optTab->rect.y())
                                  : QlementineStyleImpl::tabLocalTransform(optTab->shape, optTab->rect),
                        true);")

    string(FIND "${_content}" "${_before}" _position)
    if(_position EQUAL -1)
        message(FATAL_ERROR
            "patch-qlementine.cmake: шаблон подписи нижних закладок не найден — "
            "обновите скрипт под новую версию Qlementine")
    endif()

    string(REPLACE "${_before}" "${_after}" _content "${_content}")
    file(WRITE "${_file}" "${_content}")
    message(STATUS "Qlementine пропатчен: подпись нижних закладок")
endif()

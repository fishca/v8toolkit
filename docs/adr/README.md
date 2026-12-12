# Архитектурные решения (ADR)

ADR фиксирует **почему** решение принято, какие альтернативы отвергнуты и чем
за это придётся платить. Изменение решения оформляется новым ADR со статусом
`supersedes`.

| № | Решение | Статус |
|---|---|---|
| [0001](0001-cpp20-cmake-qt6.md) | C++20, CMake, Qt 6 только в приложениях | accepted |
| [0002](0002-utf16-strings.md) | Внутренние строки — UTF-16 | accepted |
| [0003](0003-decimal-numbers.md) | Десятичные числа: int64 + масштаб | accepted, расширяется в M2 |
| [0004](0004-edt-xml-lossless.md) | EDT XML как база совместимости, lossless | accepted |
| [0005](0005-tree-walking-first.md) | Сначала tree-walking интерпретатор | accepted |
| [0006](0006-sqlite-storage.md) | SQLite как собственное хранилище | accepted |
| [0007](0007-errors-and-diagnostics.md) | Диагностика на границе, исключения внутри | accepted |
| [0008](0008-proprietary-formats-policy.md) | Политика проприетарных форматов | accepted |
| [0009](0009-1cd-reader.md) | Чтение файловой базы 1CD | accepted |
| [0010](0010-container-reader.md) | Чтение контейнеров 1C:V8 (`.cf`, `.cfe`, `.epf`, `.erf`) | accepted |
| [0011](0011-cf-metadata-reader.md) | Чтение метаданных из `.cf`, `.cfe`, `.epf`, `.erf` | accepted |
| [0012](0012-1cd-configuration.md) | Чтение конфигурации из файловой базы 1CD | accepted, уточнён в [0015](0015-root-modules.md) |
| [0013](0013-metadata-tree-layout.md) | Дерево метаданных в порядке конфигуратора 1С | accepted, уточнён в [0014](0014-legacy-collections-in-place.md) |
| [0014](0014-legacy-collections-in-place.md) | Устаревшие коллекции стоят там же, где их показывает 1С | accepted |
| [0015](0015-root-modules.md) | Тексты корневых модулей конфигурации | accepted |
| [0016](0016-object-modules.md) | Модули объектов метаданных по видам | accepted |
| [0017](0017-common-module-viewing.md) | Показ общего модуля по двойному клику | accepted |
| [0018](0018-object-palette.md) | Палитра свойств объекта метаданных (просмотр) | accepted |
| [0019](0019-forms-and-mxl-viewing.md) | Отображение управляемых форм и макетов MXL из базы | accepted |
| [0020](0020-form-controls-and-palettes.md) | Свои элементы управления формы и цветовые гаммы | accepted, дополнен [0021](0021-form-typography.md) и [0022](0022-fluent-shell-and-dark-theme.md) |
| [0021](0021-form-typography.md) | Типографика контролов формы: шрифт, кегли и роли текста | accepted, дополнен [0022](0022-fluent-shell-and-dark-theme.md); семейство шрифта формы пересмотрено в [0144](0144-form-font-segoe-ui.md) |
| [0022](0022-fluent-shell-and-dark-theme.md) | Fluent-оболочка конфигуратора, Fluent-облик форм и тёмная тема | accepted; в части оболочки заменён [0124](0124-qlementine-style.md), оформление форм в силе |
| [0023](0023-form-designer.md) | Конструктор управляемых форм и формат `.v8form` | accepted, использует [0020](0020-form-controls-and-palettes.md) и [0022](0022-fluent-shell-and-dark-theme.md) |
| [0024](0024-1cd-write.md) | Запись в файловую базу 1CD: локальная правка и пересборка | accepted, уточняет [0009](0009-1cd-reader.md) и [0008](0008-proprietary-formats-policy.md) |
| [0025](0025-1cd-indexes.md) | Индексы 1CD: чтение, проверка и пересборка | accepted, выполняет M2 из [0024](0024-1cd-write.md) |
| [0026](0026-index-string-characters.md) | Строковый ключ индекса: полный набор символов и вторичный уровень | accepted, развивает [0025](0025-1cd-indexes.md), уточнён в [0027](0027-icu-collation-reference.md) |
| [0027](0027-icu-collation-reference.md) | Строковый ключ индекса — sort key ICU 4.6 | accepted, уточняет [0026](0026-index-string-characters.md); реализовано для латиницы и кириллицы |
| [0028](0028-free-record-reuse.md) | Переиспользование свободных записей при вставке | accepted, уточняет [0024](0024-1cd-write.md) и [0025](0025-1cd-indexes.md) |
| [0029](0029-1cd-free-pages.md) | Переиспользование свободных страниц при правке | accepted, уточняет [0024](0024-1cd-write.md), [0025](0025-1cd-indexes.md) и [0028](0028-free-record-reuse.md) |
| [0030](0030-1cd-catalog-create.md) | Создание справочника в 1CD через неприменённую конфигурацию | accepted, дополнен [0031](0031-1cd-catalog-apply.md) |
| [0031](0031-1cd-catalog-apply.md) | Создание справочника в 1CD целиком, без платформы | accepted, выполняет следующий шаг [0030](0030-1cd-catalog-create.md) |
| [0032](0032-designer-catalog-create.md) | Создание справочника из Конфигуратора | accepted, использует [0031](0031-1cd-catalog-apply.md) |
| [0033](0033-initial-configuration.md) | Первая конфигурация пустой базы без платформы | accepted, дополняет [0030](0030-1cd-catalog-create.md) и [0031](0031-1cd-catalog-apply.md); первая правка распространена на любые объекты в [0085](0085-first-edit-any-object.md) |
| [0034](0034-metadata-tree-branch-markers.md) | Маркеры раскрытия в дереве метаданных | accepted, уточняет [0013](0013-metadata-tree-layout.md) и [0022](0022-fluent-shell-and-dark-theme.md) |
| [0036](0036-lossless-xml-tree.md) | Собственное lossless-дерево XML | accepted, развивает [0004](0004-edt-xml-lossless.md) |
| [0043](0043-native-restructure.md) | Собственное перестроение таблиц при применении конфигурации | implemented |
| [0044](0044-tabular-sections.md) | Табличные части справочника: чтение, создание и правка | implemented |
| [0045](0045-reference-attributes.md) | Ссылочные реквизиты справочника и ТЧ | implemented |
| [0046](0046-reserved-attribute-names.md) | Зарезервированные имена реквизитов | implemented |
| [0047](0047-composite-reference-types.md) | Составные типы ссылок | implemented |
| [0048](0048-common-modules.md) | Создание и правка общих модулей | implemented, уточнён в [0085](0085-first-edit-any-object.md) |
| [0049](0049-root-modules.md) | Корневые модули конфигурации без платформы | implemented, уточнён в [0085](0085-first-edit-any-object.md) |
| [0050](0050-session-parameters.md) | Создание и правка параметров сеанса | implemented, уточнён в [0085](0085-first-edit-any-object.md) |
| [0051](0051-form-xml-rendering.md) | XML-модель управляемой формы и отрисовка в духе 1С | начато |
| [0052](0052-form-xml-save.md) | Сохранение правок элемента формы в Form.xml | implemented |
| [0053](0053-form-structure-edit.md) | Структурные правки XML-формы: добавить/удалить поле | implemented |
| [0054](0054-form-item-order.md) | Изменение порядка элементов XML-формы | implemented |
| [0055](0055-form-group-create.md) | Создание обычной группы в XML-форме | implemented |
| [0056](0056-form-button-create.md) | Создание кнопки со стандартной командой | implemented |
| [0057](0057-form-visual-fidelity.md) | Приближение предпросмотра формы к виду 1С | implemented, дополнен [0125](0125-form-grid-layout.md) |
| [0058](0058-form-organizations-sample.md) | Простая форма «Организации»: эталон 1С и превью | implemented |
| [0059](0059-form-command-bar-edit.md) | Командная панель в XML-форме: создание и правка на awa_test_db | implemented |
| [0060](0060-form-dump-create.md) | Создание новой управляемой формы в выгрузке | implemented |
| [0061](0061-form-create-in-database.md) | Создание формы прямо в базе, без Конфигуратора | implemented |
| [0062](0062-form-rename-delete.md) | Переименование и удаление форм в базе | implemented |
| [0063](0063-form-add-field-in-database.md) | Добавление поля ввода в форму прямо в базе | implemented |
| [0064](0064-form-remove-field.md) | Удаление поля ввода прямо из формы базы | implemented |
| [0065](0065-form-move-field.md) | Перестановка полей в форме без Конфигуратора | implemented |
| [0066](0066-form-field-properties.md) | Свойства поля ввода прямо в форме базы | implemented |
| [0067](0067-form-add-group.md) | Создание обычной группы прямо в форме базы | implemented, способ записи заменён в [0183](0183-form-group-record-template.md) |
| [0068](0068-form-move-field-to-group.md) | Перенос поля ввода в группу формы | implemented |
| [0069](0069-form-remove-field-from-group.md) | Удаление поля из пользовательской группы | implemented |
| [0070](0070-form-group-rename-delete.md) | Переименование и удаление групп формы | implemented |
| [0071](0071-form-multiple-fields-in-group.md) | Несколько полей в пользовательской группе | implemented |
| [0072](0072-form-move-field-out-of-group.md) | Возврат поля из пользовательской группы | implemented, реализация заменена в [0182](0182-form-field-out-of-group-and-order.md) |
| [0073](0073-form-move-field-in-group.md) | Перестановка полей внутри группы формы | implemented, реализация заменена в [0182](0182-form-field-out-of-group-and-order.md) |
| [0074](0074-form-add-field-to-group.md) | Добавление поля сразу в группу формы | implemented |
| [0075](0075-form-view-add-field-database.md) | Добавление поля в форму из редактора формы базы | implemented |
| [0076](0076-binary-form-datapath-title.md) | DataPath и заголовки бинарной формы в v8toolkit | implemented |
| [0077](0077-object-inspector.md) | Object Inspector для элементов управляемой формы | implemented, запись свойств группы уточнена в [0184](0184-form-group-properties.md) |
| [0078](0078-dockable-metadata-tree.md) | Док-панели дерева, инспектора и сообщений, компактная оболочка | implemented |
| [0079](0079-metadata-properties-inspector.md) | Свойства метаданных — в инспекторе объектов | implemented |
| [0080](0080-command-toolbar.md) | Командная панель под основным меню | implemented; панель убрана в [0169](0169-command-menu-instead-of-header.md) |
| [0081](0081-empty-tree-at-startup.md) | Пустое дерево при запуске без базы, корень «Конфигурация» | superseded by [0082](0082-empty-tree-standard-branches.md) в части веток |
| [0082](0082-empty-tree-standard-branches.md) | Стандартные ветки 1С в дереве при запуске без базы | implemented |
| [0083](0083-classic-menu-tab.md) | Классическое меню: вкладка верхнего пункта соединена с выпадающим списком | заменён [0124](0124-qlementine-style.md): меню рисует Qlementine |
| [0084](0084-empty-database-creation.md) | Создание пустой файловой базы без платформы: `1cd createbase` и «Файл → Создать базу…» | implemented |
| [0085](0085-first-edit-any-object.md) | Первая правка пустой базы — любой объект, а не только справочник | implemented |
| [0086](0086-initial-config-format-1989.md) | Первая конфигурация: шаблон 8.3.27.1989 и DATASIZE BLOB | implemented |
| [0087](0087-mdi-workspace.md) | Рабочая область документов в MDI-стиле | implemented |
| [0088](0088-dock-titles-and-empty-start.md) | Заголовки док-панелей в теме и пустой стартовый модуль | implemented |
| [0089](0089-common-attributes.md) | Общие реквизиты: создание, правка и удаление в базе | implemented, состав из справочников (`Content`) |
| [0090](0090-service-menu-launch-1c.md) | Меню «Сервис»: запуск Конфигуратора, тонкого и толстого клиента | implemented |
| [0091](0091-platform-version-selection.md) | Выбор установленной версии 1С для запуска и обновления | implemented |
| [0092](0092-exchange-plans.md) | Планы обмена: создание, правка и удаление в базе | implemented, состав `Content` |
| [0093](0093-exchange-plan-attributes.md) | Реквизиты планов обмена: создание, правка и удаление | implemented |
| [0094](0094-exchange-plan-forms.md) | Формы планов обмена: создание, переименование и удаление | implemented |
| [0095](0095-exchange-plans-without-platform.md) | Планы обмена без платформы 1С: нативное применение | implemented |
| [0096](0096-exchange-plan-tabular-sections.md) | Табличные части планов обмена: создание и реквизиты | implemented |
| [0097](0097-exchange-plan-commands.md) | Команды планов обмена: создание, правка и удаление | implemented |
| [0098](0098-exchange-plan-command-module.md) | Модуль команды плана обмена | implemented |
| [0099](0099-bsl-folding.md) | Сворачивание блоков BSL в редакторе модуля | implemented |
| [0100](0100-filter-criteria.md) | Критерии отбора: создание и правка без платформы | implemented |
| [0101](0101-event-subscriptions.md) | Подписки на события: создание и правка без платформы | implemented |
| [0102](0102-scheduled-jobs.md) | Регламентные задания: создание и правка без платформы | implemented |
| [0103](0103-object-kind-engine.md) | Общий движок видов объектов метаданных | implemented |
| [0104](0104-object-templates.md) | Шаблоны описателей видов: протокол замера | implemented |
| [0105](0105-object-references.md) | Ссылки на объекты метаданных в свойствах видов | implemented |
| [0106](0106-defined-types.md) | Определяемые типы: набор ссылочных типов без платформы | implemented |
| [0107](0107-common-commands.md) | Общие команды: группа команд как обязательная ссылка | implemented |
| [0108](0108-object-payloads.md) | Payload вида: тело формы и модуль команды | implemented |
| [0109](0109-object-binary-payloads.md) | Payload байтами: картинки и макеты | implemented |
| [0110](0110-xdto-web-http-services.md) | XDTO-пакеты, web-сервисы и HTTP-сервисы | implemented |
| [0111](0111-ws-reference-websocket-integration-style.md) | WS-ссылки, WebSocket-клиенты, сервисы интеграции и стили | implemented |
| [0112](0112-enumerations.md) | Перечисления и их значения | implemented |
| [0113](0113-documents.md) | Документы: описатель и физическая таблица | implemented |
| [0114](0114-document-journals.md) | Журналы документов: описатель и физическая таблица | implemented |
| [0115](0115-document-attributes.md) | Реквизиты документа: описатель и поля нативной таблицы | implemented |
| [0116](0116-document-tabular-sections.md) | Табличные части документа | implemented |
| [0117](0117-document-journal-columns.md) | Графы журналов документов | implemented |
| [0118](0118-information-registers.md) | Регистры сведений без платформы | implemented |
| [0119](0119-accumulation-registers.md) | Регистры накопления без платформы | implemented |
| [0120](0120-charts-of-accounts.md) | Планы счетов без платформы | implemented |
| [0121](0121-accounting-registers.md) | Регистры бухгалтерии без платформы | implemented |
| [0122](0122-exchange-plan-node-table.md) | Таблица узлов плана обмена создаётся движком | implemented |
| [0123](0123-chart-of-characteristic-types.md) | Планы видов характеристик без платформы | implemented |
| [0124](0124-qlementine-style.md) | Qlementine — оболочка и диалоги конфигуратора целиком | implemented; шапка приложения убрана в [0169](0169-command-menu-instead-of-header.md) |
| [0125](0125-form-grid-layout.md) | Полная сетка управляемой формы: растяжения, колонки и прокрутка | implemented |
| [0126](0126-field-widths-and-captions.md) | Ширины полей, колонка подписей и пустая таблица как в 1С | implemented, дополнен [0127](0127-form-metadata-and-footer.md) |
| [0127](0127-form-metadata-and-footer.md) | Синонимы реквизитов, подвал и командная панель формы как в 1С | implemented, ограничения по двоичной форме сняты в [0131](0131-binary-form-attributes-and-popup.md) |
| [0128](0128-build-stamp.md) | Подпись сборки в интерфейсе и `--version` | implemented |
| [0129](0129-qt-runtime-next-to-exe.md) | Qt рядом с exe — из той же установки, что и `.lib` | implemented |
| [0130](0130-tree-expansion-and-form-open-outside-qt-handlers.md) | Дерево и форма открываются вне обработчиков Qt — падение QList::at | implemented |
| [0131](0131-binary-form-attributes-and-popup.md) | Двоичная форма: реквизиты формы, колонки таблиц значений и всплывающие группы | implemented, геометрия и цвета — в [0132](0132-binary-form-geometry-and-styles.md) |
| [0132](0132-binary-form-geometry-and-styles.md) | Двоичная форма: ширины полей, фон панелей, выравнивания и имена стилей | implemented |
| [0133](0133-binary-form-command-bar.md) | Двоичная форма: командная панель — кнопка ссылается на команду | implemented |
| [0134](0134-tabular-column-titles-and-groups.md) | Колонки табличных частей и группы колонок — как в 1С | implemented |
| [0135](0135-form-pictures-and-fonts.md) | Картинки и шрифты элементов формы | implemented |
| [0136](0136-form-pictures-from-configuration.md) | Пиктограммы из конфигурации растром — ZIP картинки 1С | implemented |
| [0137](0137-form-look-of-configurator.md) | Вид формы как в Конфигураторе — кнопки панели, закладки, фон | implemented, вид закладок страниц пересмотрен в [0142](0142-form-page-tabs-bookmarks.md) и [0143](0143-form-page-tabs-flat-as-platform.md), поверхность панели команд и поля кнопок — в [0145](0145-form-command-bar-flat.md) |
| [0138](0138-field-value-alignment-and-panel-width.md) | Выравнивание значений полей и ширина серой панели итогов | implemented |
| [0139](0139-standard-submenu-look.md) | Вид подменю стандартных групп — как у платформы | implemented |
| [0140](0140-picture-file-from-dump-descriptor.md) | Файл картинки формы — из описателя выгрузки | implemented, выполняет следующий шаг [0136](0136-form-pictures-from-configuration.md) |
| [0141](0141-picture-decoration-visible.md) | Декорация-картинка видна на форме | implemented |
| [0142](0142-form-page-tabs-bookmarks.md) | Закладки страниц формы — «корешки», плоскими остаются закладки окон | implemented, пересматривает закладки из [0137](0137-form-look-of-configurator.md), отменён в [0143](0143-form-page-tabs-flat-as-platform.md) |
| [0143](0143-form-page-tabs-flat-as-platform.md) | Лента закладок страниц формы — плоская, по метрикам платформы | implemented, отменяет «корешки» [0142](0142-form-page-tabs-bookmarks.md), строка подписи уточнена в [0146](0146-form-page-tab-caption-offset.md) |
| [0144](0144-form-font-segoe-ui.md) | Шрифт формы — классический Segoe UI 13 px, как у платформы | implemented, пересматривает семейство из [0021](0021-form-typography.md) |
| [0145](0145-form-command-bar-flat.md) | Панель команд формы — белая полоса листа, поля кнопок по 12 px | implemented, уточняет кнопки панели из [0137](0137-form-look-of-configurator.md) |
| [0146](0146-form-page-tab-caption-offset.md) | Подпись закладки страницы — по строке платформы | implemented, уточняет строку подписи из [0143](0143-form-page-tabs-flat-as-platform.md) |
| [0147](0147-form-reference-is-platform-snapshot.md) | Эталон формы — только настоящий снимок платформы | implemented, пересматривает эталоны [0127](0127-form-metadata-and-footer.md), [0137](0137-form-look-of-configurator.md)…[0146](0146-form-page-tab-caption-offset.md): их снимки оказались собственным превью |
| [0148](0148-form-metrics-from-client-snapshot.md) | Панель таблицы, поиск и шапка страницы — по снимку клиента платформы при 100 % | implemented, выполняет [0147](0147-form-reference-is-platform-snapshot.md) |
| [0149](0149-form-preview-theme-and-button-face.md) | Гамма превью — гамма «1С»; кнопки и строка таблицы по замеру клиента | implemented, дополняет [0148](0148-form-metrics-from-client-snapshot.md) |
| [0150](0150-form-command-bar-overflow.md) | Переполнение панели команд: «Еще», компактные группы и зазор 9 px | implemented, дополняет [0149](0149-form-preview-theme-and-button-face.md) |
| [0151](0151-form-checkbox-and-radio-platform-look.md) | Флажок и переключатель платформы: серая рамка и зелёная отметка | implemented, дополняет [0149](0149-form-preview-theme-and-button-face.md) |
| [0152](0152-form-row-step-and-page-insets.md) | Шаг строк формы 34 px, поля страницы 8 px и высоты рядов по платформе | implemented, дополняет [0150](0150-form-command-bar-overflow.md) |
| [0153](0153-form-font-and-size-unit.md) | Кегль подписей формы 12 px и единица ширины 9,25 px | implemented, дополняет [0152](0152-form-row-step-and-page-insets.md) |
| [0154](0154-form-page-squeeze.md) | Страница формы по поверхности клиента, ужатие последней колонки | implemented, дополняет [0153](0153-form-font-and-size-unit.md) |
| [0155](0155-form-zero-width-and-date-autowidth.md) | Нулевая ширина поля, пустая группа и автширина даты | implemented, дополняет [0154](0154-form-page-squeeze.md) |
| [0156](0156-form-table-columns-and-value-labels.md) | Колонки таблиц в таблице раскладки, поле-картинка и надпись значения | implemented, дополняет [0155](0155-form-zero-width-and-date-autowidth.md) |
| [0157](0157-form-column-header-picture.md) | Пиктограмма в шапке колонки таблицы | implemented, дополняет [0156](0156-form-table-columns-and-value-labels.md) |
| [0158](0158-form-field-buttons-and-white-surface.md) | Кнопки поля полосами внутри рамки, белая поверхность формы и лента закладок | implemented, дополняет [0157](0157-form-column-header-picture.md) |
| [0159](0159-form-tab-strip-seam-and-caption-row.md) | Лента закладок: стык в одну строку, поля подписи 11 px и общая строка подписи | implemented, дополняет [0158](0158-form-field-buttons-and-white-surface.md) |
| [0160](0160-form-multiline-height-and-footer-settings.md) | Высота многострочного поля 85 px и вид подвала из настроек полей формы | implemented, дополняет [0159](0159-form-tab-strip-seam-and-caption-row.md) |
| [0161](0161-form-field-strips-and-column-separator.md) | Полосы кнопок вне объявленной ширины поля и цвет пунктира колонок | implemented, дополняет [0160](0160-form-multiline-height-and-footer-settings.md) |
| [0162](0162-form-platform-font-and-insets.md) | Шрифт формы — Arial 13 px по умолчанию платформы, поля листа и ленты закладок | implemented, дополняет [0161](0161-form-field-strips-and-column-separator.md), пересматривает кегль [0153](0153-form-font-and-size-unit.md) |
| [0163](0163-form-command-bar-standard-groups.md) | Стандартные группы командной панели формы: порядок платформы, «Отчеты» пиктограммой, «ЭДО» с картинкой | implemented, дополняет [0139](0139-standard-submenu-look.md), пересматривает поля панели из [0145](0145-form-command-bar-flat.md) |
| [0164](0164-form-command-bar-button-widths.md) | Ширины кнопок командной панели: поля по виду кнопки и зазор перед стандартной группой | implemented, дополняет [0163](0163-form-command-bar-standard-groups.md) |
| [0165](0165-document-forms.md) | Формы документа: создание в базе и в выгрузке, переименование и удаление; меню формы плана обмена стало достижимым | accepted, использует [0115](0115-document-attributes.md) и [0094](0094-exchange-plan-forms.md) |
| [0166](0166-document-form-elements.md) | Элементы формы документа: поля и группы правятся без Конфигуратора, коды стандартных реквизитов документа в DataPath, шаблон первого поля | accepted, дополняет [0165](0165-document-forms.md), использует [0063](0063-form-add-field-in-database.md) и [0067](0067-form-add-group.md) |
| [0167](0167-form-panels-in-docks.md) | Панели формы — в док-панелях оболочки | implemented, дополняет [0023](0023-form-designer.md), [0087](0087-mdi-workspace.md) и [0124](0124-qlementine-style.md) |
| [0168](0168-form-structure-editing.md) | Правка формы из дерева структуры — жестами 1С | implemented, дополняет [0023](0023-form-designer.md), [0167](0167-form-panels-in-docks.md); меняет способ вызова команд [0053](0053-form-structure-edit.md), [0055](0055-form-group-create.md), [0075](0075-form-view-add-field-database.md) |
| [0169](0169-command-menu-instead-of-header.md) | Команды — в меню «Конфигуратор», шапки приложения нет | implemented, заменяет в части шапки [0124](0124-qlementine-style.md) и в части командной панели [0080](0080-command-toolbar.md) |
| [0170](0170-form-pages-decorations-and-command-picture.md) | Форма из базы: страницы без закладок, скрытые группы, декорации-картинки и картинка команды | implemented, уточняет [0051](0051-form-xml-rendering.md), [0136](0136-form-pictures-from-configuration.md), [0141](0141-picture-decoration-visible.md), [0154](0154-form-page-squeeze.md) и [0163](0163-form-command-bar-standard-groups.md) |
| [0171](0171-mxl-model-and-writing.md) | MXL: модель с непотерянными свойствами, `EditSession` и писатель — редактор макетов с паритетом 1С | начато, план — [mxl-editor-plan.md](../mxl-editor-plan.md) |
| [0172](0172-object-templates.md) | Макеты объектов, запись макета в базу и чтение XML-выгрузки `Ext/Template.xml` | accepted, продолжает [0171](0171-mxl-model-and-writing.md), использует [0109](0109-object-binary-payloads.md) и [0103](0103-object-kind-engine.md) |
| [0173](0173-mxl-drawings-and-patterns.md) | Рисунки в макетах MXL: линия, прямоугольник, надпись; узоры заливки 1…17 | implemented, продолжает [0171](0171-mxl-model-and-writing.md) |
| [0174](0174-mxl-pictures.md) | Картинки в макетах MXL: таблица картинок, вписывание, вставка из редактора и CLI | implemented, продолжает [0173](0173-mxl-drawings-and-patterns.md) |
| [0175](0175-mxl-page-breaks-and-groupings.md) | Разрывы страниц и группировки строк в MXL: измерение, правка, CLI, вид и предпросмотр печати; закрепление области — не содержимое макета | implemented, продолжает [0171](0171-mxl-model-and-writing.md), [0173](0173-mxl-drawings-and-patterns.md), [0174](0174-mxl-pictures.md) |
| [0176](0176-object-template-removal-plans-and-column-groupings.md) | Макеты объектов: удаление, планы обмена/счетов/видов характеристик, группировки колонок в правке и редакторе; замеры печати и скрытия строк | implemented, продолжает [0171](0171-mxl-model-and-writing.md), [0172](0172-object-templates.md), [0175](0175-mxl-page-breaks-and-groupings.md) |
| [0177](0177-form-buttons-and-item-editing.md) | Форма из базы: кнопка с командой формы, удаление и порядок элементов; измерения записи кнопки и заголовка | implemented, дополняет [0063](0063-form-add-field-in-database.md), [0067](0067-form-add-group.md), [0165](0165-document-forms.md), [0168](0168-form-structure-editing.md) |
| [0178](0178-designer-form-button-remove-and-reorder.md) | Конфигуратор: кнопки, удаление и порядок элементов формы из базы, перечитывание вкладки | implemented, дополняет [0167](0167-form-panels-in-docks.md), [0168](0168-form-structure-editing.md), [0177](0177-form-buttons-and-item-editing.md) |
| [0179](0179-form-decoration-and-element-class-uuid.md) | Форма из базы: надпись (декорация) и UUID класса элемента в контейнере | implemented, продолжает [0177](0177-form-buttons-and-item-editing.md), [0178](0178-designer-form-button-remove-and-reorder.md) |
| [0180](0180-form-pages-and-button-in-group.md) | Форма из базы: страницы (группа и страница) и кнопка в контейнере | implemented, продолжает [0177](0177-form-buttons-and-item-editing.md), [0179](0179-form-decoration-and-element-class-uuid.md) |
| [0181](0181-form-field-to-group-and-page.md) | Поле в группу и на страницу: поиск по всему дереву, пустая группа без детей клона | implemented, продолжает [0180](0180-form-pages-and-button-in-group.md), [0177](0177-form-buttons-and-item-editing.md); заменяет способ переноса из [0068](0068-form-move-field-to-group.md) |
| [0182](0182-form-field-out-of-group-and-order.md) | Возврат поля на верхний уровень и порядок в группе: общие примитивы, класс поля в паре верхнего уровня | implemented, продолжает [0181](0181-form-field-to-group-and-page.md), [0180](0180-form-pages-and-button-in-group.md); заменяет реализацию [0072](0072-form-move-field-out-of-group.md), [0073](0073-form-move-field-in-group.md) |
| [0183](0183-form-group-record-template.md) | Обычная группа: запись по шаблону платформы, узел расположения группы | implemented, закрывает ограничение [0181](0181-form-field-to-group-and-page.md), продолжает [0179](0179-form-decoration-and-element-class-uuid.md), [0180](0180-form-pages-and-button-in-group.md); заменяет способ записи из [0067](0067-form-add-group.md) |
| [0184](0184-form-group-properties.md) | Свойства обычной группы в записи: ориентация, поведение, представление, показ заголовка, свёрнутость | implemented, закрывает ограничение [0183](0183-form-group-record-template.md), исправляет запись группы в [0077](0077-object-inspector.md) |
| [0185](0185-form-group-record-and-layout-properties.md) | Остальные свойства обычной группы: размеры, растяжение, отступы, выравнивания, «через интервал», ширина колонок, цвета | implemented, закрывает перечень «не поддержано» из [0184](0184-form-group-properties.md) |
| [0186](0186-form-group-title-font-shortcut-format.md) | Шрифт заголовка, сочетание клавиш, формат, текущая строка и путь заголовка группы | implemented, закрывает «шрифт, формат, клавишу и текущую строку не поддержаны» из [0185](0185-form-group-record-and-layout-properties.md) |
| [0187](0187-form-item-font.md) | Шрифт элемента `<Font>`: поле ввода, кнопка и надпись | implemented, продолжает [0186](0186-form-group-title-font-shortcut-format.md) |
| [0188](0188-form-item-font-other-kinds.md) | Шрифт элемента `<Font>`: флажок, поле-картинка, календарь и надпись-поле | implemented, закрывает первый пункт «что не сделано» из [0187](0187-form-item-font.md) |
| [0189](0189-form-container-properties.md) | Свойства страницы, группы страниц и группы кнопок в записи; видимость непустого контейнера | implemented, закрывает ограничение [0185](0185-form-group-record-and-layout-properties.md) и исправляет `patchFormGroupRecord` |
| [0190](0190-form-command-source.md) | Источник команд группы кнопок: `Form`, `FormCommandPanelGlobalCommands`, `Item.<имя>` | implemented, закрывает первый пункт «что не сделано» из [0189](0189-form-container-properties.md) |
| [0191](0191-form-events.md) | Обработчики событий `<Events>`: запись набора в форме, GUID-ы 74 событий, чтение из записи и правка выгрузки | implemented, закрывает «события формы и команд» из [roadmap](../roadmap.md) |
| [0192](0192-form-events-writer.md) | Запись обработчиков событий в форму и в `Form.xml` (`set-item-db --event`, `set-events-db`, `set-form`) | implemented, продолжает [0191](0191-form-events.md) |
| [0193](0193-form-module-writer.md) | Модуль формы: чтение/запись в базе и в выгрузке, заготовки процедур-обработчиков с измеренной директивой | implemented, закрывает «создание процедуры обработчика в модуле формы» из [roadmap](../roadmap.md) |
| [0194](0194-bsl-real-modules.md) | BSL: `?(…)`, `Попытка/Исключение`, пропущенные аргументы, `%`, `Асинх`/`Ждать`, измеренные формы дат; 2 999 из 3 000 модулей корпуса УТ | implemented, закрывает «тернарный `?(…)` в `--check`» из [0193](0193-form-module-writer.md) |
| [0195](0195-form-events-panel.md) | Вкладка «События» панели свойств: измеренные события вида, показ обработчика, правка и запись набора с заготовкой процедуры | implemented, закрывает «показ событий в панели свойств» из [roadmap](../roadmap.md) |
| [0196](0196-form-events-form-panel.md) | События самой формы в панели свойств: выбираемая строка «Форма», 32 события формы, запись набора в базу и в `Form.xml` | implemented, продолжает [0195](0195-form-events-panel.md) |
| [0197](0197-form-header-properties.md) | Свойства заголовка формы: заголовок, автозаголовок, командная панель и прокрутка — правка из панели в выгрузку и в базу; `ScrollPolicy` исправлен по замеру | implemented, закрывает «правку свойств заголовка формы» из [0196](0196-form-events-form-panel.md); позиция прокрутки уточнена в [0198](0198-form-scroll-tail-block.md) |
| [0198](0198-form-scroll-tail-block.md) | Прокрутка формы — не поле 55, а блок из 24 полей в конце заголовка: чтение за 9 полей до конца, запись обоих полей, правка у формы из 52 полей | implemented, поправка к [0197](0197-form-header-properties.md) |
| [0199](0199-form-scroll-policies-layout.md) | Прокрутка формы: четыре политики раскладки по замеру клиента 8.3.27 — `auto`/`use` растягивают и прокручивают, `useIfNecessary` сжимает, `useWithoutStretch` не растягивает; превью раскладывает форму так же | implemented, продолжает [0198](0198-form-scroll-tail-block.md) |
| [0200](0200-form-button-has-no-events.md) | У кнопки в записи формы нет набора событий: загрузчик платформы молча отбрасывает `<Events>`, обработчик кнопки — `<Action>` команды | implemented, поправка к [0191](0191-form-events.md) |
| [0201](0201-table-event-record.md) | Набор обработчиков таблицы лежит прямым потомком узла (поле 57 у таблицы значений, 59 у табличной части): место ищется по форме записи, пустая `{0,1,0}` заполняется на месте, запись сверена выгрузкой и `/LoadConfigFromFiles` | implemented, закрывает «запись события в таблицу, у которой событий ещё нет» из [roadmap](../roadmap.md), продолжает [0192](0192-form-events-write.md) |
| [0202](0202-apply-binary-files.md) | Применение конфигурации после `/LoadConfigFromFiles`: двоичные файлы обычных форм (`Form.bin`, `FF FF FF 7F`) не читаются как текст, а пропускаются — иначе падало применение всей конфигурации | implemented, закрывает блокировку из [0201](0201-table-event-record.md), продолжает [0043](0043-native-restructure.md) |
| [0203](0203-form-list-columns-from-client.md) | Форма списка динамического списка: снимок клиента через щелчок по вкладке в окне `V8TopLevelFrameSDI`; колонка без `DataPath` колонкой списка не считается, подписи колонок без `<Title>` берутся из синонимов реквизитов | implemented, закрывает «сверить состав, порядок и ширины колонок списка» из [roadmap](../roadmap.md), продолжает [0156](0156-form-table-columns-and-value-labels.md) и [0199](0199-form-scroll-policies-layout.md) |
| [0204](0204-form-list-command-panel.md) | Командная панель списка: стандартные команды платформы («Создать», «Скопировать», «Дополнительные сведения», «Органайзер»), группа глобальных команд, стрелка «Отчетов» и «?» на панели таблицы списка | implemented, закрывает «стандартные команды таблицы в командной панели» из [roadmap](../roadmap.md), продолжает [0203](0203-form-list-columns-from-client.md) и дополняет [0163](0163-form-command-bar-standard-groups.md) |
| [0205](0205-form-separator-conditions.md) | Пунктирный разделитель между колонками: условия платформы (оба элемента растягиваются, высота не меньше двух строк, ряд ужат), `ThroughAlign` к линии отношения не имеет | implemented, закрывает «когда именно» из [roadmap](../roadmap.md), развивает [0161](0161-form-field-strips-and-column-separator.md) и [0154](0154-form-page-squeeze.md) |
| [0206](0206-form-binary-dynamic-list.md) | Двоичная форма: динамический список узнаётся по ссылке на встроенный тип, таблица связывается с реквизитом номером, колонки получают путь `Список.<имя>` — форма списка из базы рисует те же 13 колонок и стандартные команды панели, что XML-выгрузка | implemented, закрывает ограничение «двоичная форма» из [0203](0203-form-list-columns-from-client.md) и [0204](0204-form-list-command-panel.md), добавляет `form payload-db` |
| [0207](0207-form-command-bar-declaration-order.md) | Командная панель формы: порядок записи (не «ранг платформы»), коды представления подменю с нуля, «Заполнение» пиктограммой записи без подписи, «Дополнительные сведения» на месте объявленной группы у формы документа, служебные узлы не считаются содержимым пустой группы | implemented, пересматривает [0163](0163-form-command-bar-standard-groups.md), дополняет [0204](0204-form-list-command-panel.md), закрывает «форма документа из базы и по выгрузке раскладываются по-разному» из [roadmap](../roadmap.md) |
| [0208](0208-form-attribute-multi-line-and-row-number-column.md) | «Многострочный» реквизита читается из записи свойства (вид 27, восьмое поле) — поле с `Height=2` рисуется двумя строками и в форме из базы; колонка-номер строки подписана «N» (90 px) по обоим видам записи: путь `…LineNumber` и код `-2` | implemented, закрывает два пункта [0207](0207-form-command-bar-declaration-order.md), третий снимает: `<CommandInterface>` создаётся модулем подсистемы |
| [0209](0209-form-auto-command-bar-and-value-label.md) | Командная панель самой формы — `AutoCommandBar` по ссылке `{-1,GUID}` (строка листа без рамки, кнопки на 1 px левее); надпись значения рисуется по выключенному заголовку, а не по пустому синониму — «ТекущаяВалюта1/2» подвала 40 px, группы подвала 281 и 688 px, как у выгрузки | implemented, закрывает «мелочи раскладки» из [0208](0208-form-attribute-multi-line-and-row-number-column.md), уточняет пункт о кнопках панелей таблиц по 9 px: симптом воспроизводится |
| [0042](0042-update-database.md) | Обновление конфигурации базы данных из конфигуратора | accepted, временное: применяет 1С |
| [0041](0041-catalog-attributes.md) | Создание и правка реквизитов справочника | accepted |
| [0040](0040-catalog-modules.md) | Правка модулей справочника | accepted |
| [0039](0039-catalog-presentations.md) | Правка представлений и пояснения справочника | accepted, дополняет [0038](0038-catalog-edit.md) |
| [0038](0038-catalog-edit.md) | Правка справочника: имя, синоним, комментарий | accepted, продолжает [0031](0031-1cd-catalog-apply.md) и [0032](0032-designer-catalog-create.md) |
| [0037](0037-edt-project-reader.md) | Чтение проекта 1C:EDT: первый срез | accepted, использует [0036](0036-lossless-xml-tree.md) |
| [0035](0035-aqua-theme.md) | Гамма «Аква» по образцу Pantone Aqua Splash | accepted, дополняет [0020](0020-form-controls-and-palettes.md), [0021](0021-form-typography.md) и [0022](0022-fluent-shell-and-dark-theme.md) |

## Шаблон

```
# NNNN. Краткое название

- Статус: proposed | accepted | superseded by NNNN
- Дата: YYYY-MM-DD
- Контекст: ...
- Решение: ...
- Последствия: ...
- Альтернативы: ...
```

| [0210](0210-form-table-panel-buttons.md) | Кнопки панели таблицы по замеру окна клиента 8.3.27: стандартная команда с `Auto` — подпись 84 px (двоичный разбор больше не выводит `Picture` из имени), команда с картинкой и той же `Auto` — пиктограмма 30 px (`formui::layout::isAutoIconButton`), поля подписи на панели таблицы по 14; компактная группа кнопок — по номеру 2 в записи; `--form-preview-width` фиксирует ширину поверхности для сверки | implemented, закрывает «кнопки панелей таблиц из XML-выгрузки выходят по 9 px» из [0209](0209-form-auto-command-bar-and-value-label.md): 9 px оказались строками неоткрытых страниц |
| [0211](0211-form-table-search-additions.md) | Дополнения панели таблицы: строка поиска и лупа. Двоичный разбор собирает `<SearchStringAddition>`/`<SearchControlAddition>` в признаки таблицы и панели (код вида 5, вид дополнения 0/1/2 перед именем) и читает `<Autofill>` панели из блока `{0,0,X}`; разбор XML — дополнения внутри `<ChildItems>` панели; что рисовать, решает `formui::layout::commandBarSearchAdditions` — дополнения таблицы попадают в панель только при автозаполнении. Размеры по рамкам клиента 8.3.27: поле 258 px, лупа 42 px, зазоры 10 и 9 (было 248/36/15/20 на глаз) | implemented, закрывает «дополнения таблицы в двоичной форме не разбираются» из [0210](0210-form-table-panel-buttons.md); случай «панель без автозаполнения и без своих дополнений» в клиенте не наблюдался |
| [0212](0212-command-bar-more-menu.md) | Меню «Еще» панели команд: `formui::MenuPopup` — строки 30 px, пиктограмма на 19 px от кромки, подпись с 46, сочетание клавиш серым справа за 31, треугольник подменю за 15, разделители `#d9d5c2`, подсветка `#facc1f`; роли палитры `menuBorder`/`menuSeparator`/`menuHighlight`/`menuShortcut`; `standardPanelMenuItems()` — 25 стандартных команд панели списка по снимку, `CommandBar::overflowCommands()` — спрятанные команды; `--form-preview-menu`, `--form-preview-menu-shot`, `--form-preview-menu-dump` | implemented, закрывает «на 768 px команда пропадает, а меню у „Еще“ нет» из [0150](0150-form-command-bar-overflow.md); состав меню остальных панелей закрыт [0213](0213-command-bar-menu-entries.md) |
| [0213](0213-command-bar-menu-entries.md) | Меню «Еще» перечисляет все команды панели: у панели формы пять стандартных команд впереди (`standardFormPanelMenuLeading`) и шесть в хвосте (`standardFormPanelMenuTrailing`), у панели таблицы группа `<CommandSource>Item.<Таблица></CommandSource>` раскрывается стандартным набором на месте в записи (`standardTableMenuItems`); `Command::shortcut` из `<Shortcut>` выгрузки доходит до кнопки, `platformCommandShortcut` — сочетания стандартных команд, значки `Glyph::SortAsc/SortDesc`; группы заполнения опускаются, пока их команды недоступны; меню 20 и 16 пунктов, высота 627 и 499 px, строки и разделители совпали с окном клиента 8.3.27 | implemented, закрывает «меню панели таблицы документа сверено не с клиентом, а с правилом» из [0212](0212-command-bar-more-menu.md) |
| [0214](0214-form-layout-service-items-and-group-vertical-align.md) | Служебные записи двоичной формы (`РасширеннаяПодсказка`, `КонтекстноеМеню`) не занимают места в ряду: правило `formui::layout::isLayoutItem` взято в зазоре, предпочтительной и минимальной ширине ряда и при сборке детей группы — правая колонка шапки 332→336, поле 164→168, левая колонка 378→376, подвал `ГруппаСуммы` 688→692; `<VerticalAlign>` группы — выравнивание содержимого, а не положение в родителе (`<GroupVerticalAlign>`), поэтому `ГруппаСуммы5` растягивается на 59 px в обоих путях; кадр 1148 px — 8875 различающихся пикселей стали 45 | implemented, закрывает «зазоры формы документа 2–4 px» из [0210](0210-form-table-panel-buttons.md); вид подменю и пиктограмма шапки закрыты [0215](0215-form-submenu-kind-tree-and-column-header-picture.md) |
| [0215](0215-form-submenu-kind-tree-and-column-header-picture.md) | Одна форма из двух разборов: вид подменю — `v8::form::itemKindTitle` (группа, поле, `Button` с `popup` — «Подменю»), дерево обходит детей `<Popup>` как детей любых групп (в выгрузке это реальные `ButtonGroup`), поля подписи подменю без пиктограммы — по 11 (у группы вида 1 было 12: «Заполнить в строках» 159→157), двоичный разбор колонки читает `<HeaderPicture>` из 29-го поля записи (30-е — картинка колонки): значок шапки «Оплаты поставщикам» 195 px стали 0. Таблица раскладки обеих форм — 0 расхождений на 1148 и 768 px (было 14 строк вида подменю и 2 строки ширины 159/157, у формы списка — 8 строк), страницы 1–5 формы документа совпали попиксельно | implemented, закрывает ограничения [0214](0214-form-layout-service-items-and-group-vertical-align.md) (вид подменю) и [0157](0157-form-column-header-picture.md) (картинка шапки из записи); остались метрики шрифта и `<ValuesPicture>` в строках |
| [0216](0216-form-model-dump-and-label-synonym.md) | Две модели одной формы: `--form-model-dump` печатает модель (путь, вид, `type`/`groupKind`/`fieldKind`, `visible`/`showTitle`/`titleLocation`/`representation`, заголовок, синоним, путь данных), `tools/form-sweep/sweep.ps1` сверяет обе дороги по формам выгрузки (`-Model` — ещё и модели); `applySchemaInfo` переносит синоним реквизита формы в поле (надпись «Валюта» без `<Title>` пропадала из раскладки — 5 расхождений стали 4), словарь стандартных команд панели таблицы дополнен `Find`/`CancelSearch`/`AdvancedSearch`/`EndEdit`/`SortAsc`/`SortDesc` («Find» 53 px → «Найти» 63). Первый прогон по УТ 11.5.22: 40 форм — 9 совпало, 31 расходится; страницы формы документа авансового отчёта — по-прежнему 0 | implemented; открыты классы: подпись кнопки панели таблицы из базы берётся у предыдущей команды, `multiLine` по неограниченной строке, пустая группа пользовательских настроек динамического списка, пустой `dataPath` в двоичном разборе |
| [0217](0217-form-command-reference-guid-and-value-table-column-paths.md) | Ссылка кнопки на команду — пара `{номер, GUID коллекции}`: у команды формы коллекция одна на форму, у стандартной команды платформы — своя, и номер без GUID давал подпись чужой команды («Найти» подписывалась «Исключить строки» и рисовалась значком 30 px). `Item::commandRefGuid`/`Command::collectionGuid`, словарь стандартных команд из 29 имён с поиском по хвосту имени кнопки (`СписокРаспоряженийНайти`, `ФормаСправка`), общий словарь подписей `standardCommandTitle`; колонки таблицы значения получают подпись и путь `<реквизит>.<колонка>` по всему поддереву таблицы (включая `ColumnGroup`) — у выгрузки `applySchemaInfo.fillTable` тоже обходит поддерево; в таблицу модели добавлена колонка `caption` (заголовок→синоним→имя), чтобы сверка мерила подпись, а не способ записи. Замер: 40 форм — 9/31 → **12/28**, модель 1212 → **838** строк, «Подбор документов закупки» 4 → 0, «Подбора услуг из заказа» 66 → 18 | implemented; открыты: путь данных по GUID (381 строка), имена стандартных реквизитов (130), вид подменю (258, осознанно по [0215](0215-form-submenu-kind-tree-and-column-header-picture.md)), `showTitle` (93), собственный заголовок кнопки (36), `multiLine` ([0216](0216-form-model-dump-and-label-synonym.md)) |
| [0218](0218-form-data-path-names-and-default-show-title.md) | Имена реквизитов в пути данных: `applyObjectPathNames` переносит их из описания объекта — `Объект.<guid>` → `Объект.ОплатаПоставщикам`, `Объект.Code`/`Description` у документа → `Number`/`Date`, `-2` колонки табличной части → `LineNumber`, одиночный UUID колонки получает имя таблицы; `linkDynamicListColumns` снимает приставку реквизита-списка с имени колонки («СписокВыполненныхРабот.Организация» вместо «…СписокВыполненныхРаботОрганизация»), поэтому шапка списка получает синоним реквизита; `showTitle` поля больше не выводится из `TitleLocation` — в 1228 формах `Documents` `<ShowTitle>` у полей не пишется, умолчание — true, а `TitleLocation=None` лишь не выводит заголовок. Замер: модель 838 → **361** строка, `dataPath` 605 → **167**, `showTitle` 93 → 1, GUID-путей 381 → 0, ни одна форма не хуже (23 улучшились); раскладка 12/28 без изменений, страницы 0…5 формы документа — по 0 расхождений | implemented; открыты: пустой путь у базы 94, имена стандартных полей динамического списка 42 (псевдоним задают настройки списка), `synonym` 43, `caption` 38, вид подменю 258 (осознанно по [0215](0215-form-submenu-kind-tree-and-column-header-picture.md)) |
| [0219](0219-form-additional-columns-totals-and-current-row-paths.md) | Дополнительные колонки, итоги и текущая строка в пути данных: `pathSegmentName` принимает пару `{номер,guid}` как реквизит при любом номере и пару с GUID коллекции `5bdad865-…` как номер колонки (имя — из раздела реквизитов формы, `collectAdditionalColumns`), отрезок `{101000000,guid}` — `Total<имя колонки>` (`applyObjectPathNames`), вид 4 — путь в три отрезка (`Объект.Услуги.Номенклатура.Code`), вид `{2,{номер,G},{поле}}` — `Items.<таблица>.CurrentData.<поле>` (`resolvePathMarkers`, `applyCurrentDataPathNames`); таблица номеров элементов собирает только таблицы — номера уникальны внутри коллекции. Замер: модель 361 → **265** строк, `dataPath` 167 → **71**, `synonym` 43 → **35**, остальные свойства без изменений, ни одна форма не хуже (11 улучшились); раскладка 12/28 без изменений, форма документа авансового отчёта — 0 расхождений | implemented, закрывает «пустой путь у базы 94» из [0218](0218-form-data-path-names-and-default-show-title.md); открыты псевдонимы полей списка 58, путь у кнопки 5, составной `Период` 3, имя вложенного реквизита 1, `caption` 38, `synonym` 35 |
| [0220](0220-form-dynamic-list-field-names-and-standard-period.md) | Поля динамического списка и стандартного периода в пути данных: `readDynamicListFields` читает таблицу полей из блока настроек реквизита (`FieldsMapItemId/N/SecondaryName` и дубль с опечаткой `Fileds…`), `linkDynamicListColumns` берёт имя поля по номеру (`findFormColumn`), а `applyFormTableColumns` у списка ищет колонку только по номеру — имя элемента совпадает с другой колонкой списка; `fillStandardPeriodColumns` по GUID `2fdc88ec-7c9b-43cd-8ba5-873f043bdd88` ставит три части периода (0 `Variant`, 1 `StartDate`, 2 `EndDate`), путь `Период.StartDate/EndDate/Variant`, подпись реквизита полю части не ставится. Замер: модель 265 → **200** строк (203 после таблицы полей, 200 после периода), `dataPath` 71 → **6** (−92 %), `synonym` 35 → **23**, `caption` 38 → 36; раскладка 12/28 без изменений, форма документа авансового отчёта — 147 строк, 0 расхождений | implemented, закрывает «псевдонимы полей списка 58» и «составной `Период` 3» из [0219](0219-form-additional-columns-totals-and-current-row-paths.md); открыты вид подменю и командных панелей 180, `caption` 36, `synonym` 23, `representation` 14, `visible` 6, путь у кнопки 3, имя вложенного реквизита 1 |
| [0221](0221-form-submenu-and-command-bar-kinds.md) | Вид подменю и командных панелей — один у базы и выгрузки: `alignGroupKinds` после `markCommandBarButtons` приводит вид группы 0 (в записи — командная панель, в выгрузке `<CommandBar>`) к 9, вид 9 — к `ItemType::AutoCommandBar` (`<AutoCommandBar>`), вид 1 — к `Button` с `popup` (`<Popup>`); замер 40 форм: 10/124/46 элементов, других групп с этими видами нет, документ формата, называвший вид 0 «обычной обёрткой», исправлен. Замер: модель 200 → **68** строк, `type` 124 → **0**, `groupKind` 134 → **0**, `kind` 10 → **0**; раскладка 12/28 → **16/24**, сумма различающихся строк 1005 → 894, улучшились 10 форм и ни одна не хуже, форма документа авансового отчёта — 0 расхождений; два прежних теста ждали группу у панели и переписаны под общий вид | implemented, закрывает «вид подменю и командных панелей 180» из [0220](0220-form-dynamic-list-field-names-and-standard-period.md); открыты `caption` 36, `synonym` 23, `representation` 14, `dataPath` 6, `visible` 6, `showTitle` 1 |

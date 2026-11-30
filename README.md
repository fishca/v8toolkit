# v8toolkit

Открытое ядро среды разработки «в духе 1С:Предприятие»: C++20, Qt 6, MIT.

> **Статус: ранний M0.** Это каркас платформы и сквозной вертикальный срез
> «модуль на BSL → интерпретатор → сообщения → конфигуратор», а не готовая
> замена 1С. Уровни совместимости и честные границы описаны в
> [docs/compatibility.md](docs/compatibility.md) и [docs/roadmap.md](docs/roadmap.md).

## Что уже работает

![Дерево метаданных с иконками в конфигураторе v8toolkit](docs/images/designer-tree-icons.png)

- **Язык BSL (подмножество):** процедуры, функции, параметры по умолчанию,
  `Если/ИначеЕсли/Иначе`, `Пока`, `Для`, `Для Каждого`, `Прервать/Продолжить`,
  `Возврат`, массивы, структуры, даты, строки, числа (десятичные), комментарии,
  русские и английские ключевые слова, регистронезависимые идентификаторы.
- **Диагностика:** ошибки лексера, парсера и времени выполнения с позицией
  (строка/колонка), коды возврата CLI.
- **Конфигуратор (Qt):** дерево метаданных с иконками (конфигурация → вид →
  объект → реквизиты), палитра свойств объекта с разделами, как в конфигураторе
  1С, инспектор для остальных узлов, редактор модуля с подсветкой синтаксиса,
  запуск и просмотр сообщений. Открывает реальную конфигурацию из `.1CD` или
  `.cf`: «Файл → Открыть файл базы 1CD…», «Файл → Открыть папку файловой базы
  1С…» либо `v8designer.exe <папка базы | файл>` — файловая база 1С адресуется
  папкой, `1Cv8.1CD` в ней находится сам (ADR-0012). Палитра пока только для
  чтения: основной состав, формы, макеты, команды, модули (ADR-0018).

  ![Палитра свойств справочника в конфигураторе v8toolkit](docs/images/designer-object-palette.png)

- **Чтение баз 1С (`.1CD`):** каталог таблиц, дескрипторы, строки, NULL-флаги,
  типы `N`/`NC`/`NVC`/`DT`/`L`/`RV`/`B`/`VB`, GUID-поля и blob-значения
  (`NT`/`T`/`I`). Поддержаны раскладки 8.0–8.2.14 и 8.3.8+ с размером страницы
  4–64 КиБ; только чтение, без изменения файла. Демо:

  ```text
  $ v8tool 1cd info 8-3-8_4K.1CD
  Файл:      C:\demo\8-3-8_4K.1CD
  Версия:    8.3.8.0 (формат 8.3.8)
  Страницы:  4096 Б, 5581 шт, 21.8 МБ
  Язык:      ru_RU
  Таблиц:    133
  ```

- **Контейнеры 1С (`.cf`, `.cfe`, `.epf`, `.erf`):** версии 1.5 (8.0–8.3.15)
  и 1.6 (8.3.16+), TOC, цепочки страниц, имена в UTF-16LE, вложенные
  контейнеры, raw DEFLATE и `.cfu`. Только чтение. Демо:

  ```text
  $ v8tool cf info conf.cf
  Формат:    1.5 (1C 8.0 - 8.3.15)
  Элементов: 478
  ```

- **Метаданные из `.cf`, `.cfe`, `.epf`, `.erf`:** корневой объект, 48
  коллекций, описатели объектов и состав (реквизиты, измерения, ресурсы,
  табличные части, формы, макеты, команды) с типами вида
  `СправочникСсылка.Валюты`. Разбор портирован из MIT-проекта `qtv8reader`
  (ADR-0011), только чтение. Демо:

  ```text
  $ v8tool cf config conf.cf
  Имя:        ДемонстрационнаяКонфигурацияУправляемоеПриложение
  Формат:     1.5 (1C 8.0 - 8.3.15)
  Объектов:   148

  $ v8tool cf object conf.cf Товары
  Реквизиты (6)
    Артикул — Строка(15)
    Поставщик — СправочникСсылка.Контрагенты
    ...
  ```

- **Конфигурация из `.1CD`:** `v8tool 1cd config` перебирает таблицу `CONFIG`,
  распаковывает `BINARYDATA` и показывает текст 1С, контейнеры и MOXCEL;
  `--extract <каталог>` сохраняет элементы. Извлечённые 478 элементов
  побайтово совпадают с элементами `conf.cf`. Тот же `CONFIG` читается как
  метаданные (ADR-0012), поэтому `v8tool cf config|tree|object` и
  конфигуратор работают прямо с базой:

  ```text
  $ v8tool cf config 8-3-8_4K.1CD
  Вид:        Конфигурация
  Формат:     1CD 8.3.8.0
  Имя:        ДемонстрационнаяКонфигурацияУправляемоеПриложение
  Объектов:   148

  $ v8tool cf object 8-3-8_4K.1CD Товары
  Реквизиты (6)
    Артикул — Строка(15)
    Поставщик — СправочникСсылка.Контрагенты
    ...
  ```

- **Модули из базы:** `v8tool cf modules` печатает корневые модули
  конфигурации, `--object <имя|GUID>` — модули объекта в формулировках 1С
  («Модуль объекта», «Модуль набора записей», …), `--category <имя>` — обзор
  по категории. Конфигуратор открывает их по правой кнопке на узле дерева в
  вкладке только для чтения (ADR-0015, ADR-0016), а общий модуль — ещё и
  двойным кликом: у него нет состава, и текст модуля и есть весь объект
  (ADR-0017):

  ```text
  $ v8tool cf modules conf.cf --object Склады
  === Модуль объекта ===
    (в файле нет: 60a6f9a9-2886-4126-8867-57019f80c8c2.0)
  === Модуль менеджера ===
    Элемент: 60a6f9a9-2886-4126-8867-57019f80c8c2.3, символов: 1234
  ```

- **Формы и макеты из базы (просмотр):** двойной клик по узлу «Формы»
  открывает управляемую форму: дерево элементов, макет из Qt-виджетов,
  реквизиты, команды и модуль формы; по узлу «Макеты» — табличный документ MXL
  с сеткой, форматами, объединениями, областями и масштабом. Тело читается из
  элемента `<GUID>.0` контейнера или `CONFIG`-таблицы, разбор — Qt-независимые
  `libs/form` и `libs/mxl` (порт MIT-проекта `qtv8reader`, ADR-0019). Только
  чтение; точная раскладка 1С, стили и пути к данным полей — следующие шаги.

  ![Просмотр управляемой формы в конфигураторе v8toolkit](docs/images/designer-form-view.png)

  ![Табличный документ MXL из макета](docs/images/designer-mxl-view.png)

- **CLI `v8tool`:** `version`, `check`, `lex`, `run`; `1cd
  info/tables/fields/dump/config`; `cf
  info/list/extract/config/tree/object/modules/form/mxl`.
- **Тесты:** 107 unit-тестов (GUID, Decimal, UTF-16/UTF-8, лексер, парсер,
  интерпретатор, метаданные, текст 1С и категории `.cf`, DEFLATE, страницы,
  синтетические базы 1CD двух раскладок и конфигурация в таблице `CONFIG`,
  контейнеры 1.5/1.6, вложенность и цепочки блоков, управляемые формы и MXL).

Демо-модуль из `examples/demo-module.bsl` выглядит так:

```bsl
Функция Скидка(Сумма)
    Если Сумма >= 1000 Тогда
        Возврат 10;
    ИначеЕсли Сумма >= 500 Тогда
        Возврат 5;
    Иначе
        Возврат 0;
    КонецЕсли;
КонецФункции

Товары = Новый Массив(3);
Товары[0] = "Чай";
Товары[1] = "Кофе";
Товары[2] = "Печенье";

Для Каждого Товар Из Товары Цикл
    Сообщить("Товар: " + Товар);
КонецЦикла;
```

## Готовые сборки

Портативные сборки собираются workflow
[Release](.github/workflows/release.yml) и публикуются в
[GitHub Releases](https://github.com/fishca/v8toolkit/releases):

- **Windows x64** — `v8toolkit-*-windows-x86_64.zip`: Qt и MinGW runtime внутри,
  распаковать и запустить `v8designer.exe`; CLI — `v8tool.exe`.
- **Linux x64** — `v8toolkit-*-linux-x86_64.AppImage` (один файл) и
  `v8toolkit-*-linux-x86_64.tar.gz` (те же бинарники с библиотеками).

Установка Qt для запуска не требуется. Для сборки из исходников см. ниже.

## Быстрый старт

### Windows (MSVC + Qt 6)

Требования: Visual Studio 2022 (C++), CMake ≥ 3.25, Qt 6.5+ (MSVC x64).

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
      -DV8_BUILD_UI=ON -DCMAKE_PREFIX_PATH=E:/qt
cmake --build build --config Debug --parallel

# CLI
.\build\apps\cli\Debug\v8tool.exe version
.\build\apps\cli\Debug\v8tool.exe run examples\hello.bsl
.\build\apps\cli\Debug\v8tool.exe check examples\demo-module.bsl
.\build\apps\cli\Debug\v8tool.exe lex examples\hello.bsl

# Конфигуратор
.\build\apps\designer\Debug\v8designer.exe
# Конфигуратор с открытой базой 1CD
.\build\apps\designer\Debug\v8designer.exe 8-3-8_4K.1CD
```

### Linux / macOS (ядро без Qt)

```bash
cmake -S . -B build -DV8_BUILD_UI=OFF -DV8_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/apps/cli/v8tool run examples/hello.bsl
```

CMake-пресеты: `cmake --preset windows-core` (или `windows-ui`, `linux-core`),
для UI-пресета задайте переменную окружения `QT_ROOT`.

## Структура репозитория

```
libs/base        GUID, Decimal, UTF-16/UTF-8, диагностика
libs/bsl         лексер, парсер, AST, значения, интерпретатор
libs/metadata    модель метаданных и чтение конфигурации из `.cf`/`.1CD`
libs/form        разбор управляемых форм: элементы, реквизиты, команды, модуль
libs/mxl         табличные документы 1С (MXL8): строки, форматы, области, печать
apps/cli         v8tool: version / check / lex / run / 1cd / cf
apps/designer    Qt-конфигуратор (дерево, формы, макеты, свойства, модули)
tests            минимальный тестовый каркас + CTest
examples         модули BSL для запуска и демонстрации
docs             архитектура, совместимость, roadmap, ADR
```

Правило слоёв: **Qt живёт только в `apps/`**. `libs/` не зависят от Qt и
собираются в headless-окружении — это зафиксировано в
[ADR-0001](docs/adr/0001-cpp20-cmake-qt6.md).

## Документация

| Документ | О чём |
|---|---|
| [docs/architecture/00-vision.md](docs/architecture/00-vision.md) | Зачем проект, что считается совместимостью, границы |
| [docs/architecture/01-layers.md](docs/architecture/01-layers.md) | Слои, зависимости, потоки данных, расширяемость |
| [docs/architecture/02-metadata-and-formats.md](docs/architecture/02-metadata-and-formats.md) | Метаданные, EDT XML, `.cf`, `.1CD`, lossless-подход |
| [docs/internal/1c-metadata-format.md](docs/internal/1c-metadata-format.md) | Текст 1С внутри `.cf`: коллекции, описатели, состав объекта |
| [docs/internal/1c-form-and-mxl.md](docs/internal/1c-form-and-mxl.md) | Тела форм и макетов: `<GUID>.0`, формат формы, MXL8 |
| [docs/architecture/03-language.md](docs/architecture/03-language.md) | Грамматика и семантика BSL, отклонения, план рантайма |
| [docs/architecture/04-storage.md](docs/architecture/04-storage.md) | SQLite-схема, транзакции, реструктуризация |
| [docs/architecture/05-forms.md](docs/architecture/05-forms.md) | Управляемые формы и Qt-рендеринг |
| [docs/architecture/06-designer.md](docs/architecture/06-designer.md) | UX конфигуратора и путь к полной IDE |
| [docs/architecture/07-testing.md](docs/architecture/07-testing.md) | Пирамида тестов, compatibility suite, fuzzing |
| [docs/compatibility.md](docs/compatibility.md) | Матрица форматов, языка и данных |
| [docs/roadmap.md](docs/roadmap.md) | M0–M5 с критериями выхода |
| [docs/adr/](docs/adr/) | Принятые архитектурные решения |

## Лицензия

MIT, см. [LICENSE](LICENSE). Проект не аффилирован с ООО «1С»; «1С» и
«1С:Предприятие» — товарные знаки правообладателя. Политика работы с
проприетарными форматами описана в
[ADR-0008](docs/adr/0008-proprietary-formats-policy.md).

Иконки дерева метаданных — набор metadata-icons из
[vscode-1c-metadata-viewer](https://github.com/zerobig/vscode-1c-metadata-viewer)
под лицензией MIT; текст — в
[apps/designer/resources/icons/metadata/LICENSE-METADATA-ICONS.txt](apps/designer/resources/icons/metadata/LICENSE-METADATA-ICONS.txt).
Часть разбора форматов и просмотра портирована из
[qtv8reader](https://github.com/fishca/qtv8reader) (MIT, тот же автор); в файлах
исходников указан первоисточник.
Полный перечень сторонних компонентов — в
[packaging/THIRD-PARTY-NOTICES.txt](packaging/THIRD-PARTY-NOTICES.txt).

# Содержимое пустой базы 1С

Утилита разработчика: снимает структуру пустой файловой базы, которую создала
платформа, и записывает её в исходник `libs/storage/src/empty_base_content.cpp`.
Из этого исходника `v8::storage::createEmptyDatabase` собирает такую же базу без
платформы (ADR-0084). Сама база в репозиторий не коммитится (ADR-0008, п. 5):
коммитится только описание структуры — дескрипторы таблиц, текст схемы и
служебные значения.

## Как получить эталон

Платформа нужна только на машине разработчика и только для создания эталона.
Достаточно распаковать дистрибутив 8.3.27 (`msiexec /a` установщика
`1CEnterprise 8 (x86-64).msi`) и запустить клиент из `bin` — установка не
требуется, лицензия для `CREATEINFOBASE` не нужна:

```powershell
& '<...>\bin\1cv8.exe' CREATEINFOBASE File=C:\temp\empty
```

`CREATEINFOBASE` создаёт папку с `1Cv8.1CD` (3 203 072 байта, 66 таблиц) и
служебными файлами; для утилиты нужен только `1Cv8.1CD`.

## Сборка и запуск

Из корня репозитория (MSYS2/MinGW; библиотеки должны быть собраны):

```powershell
c++ -std=c++20 -O2 -municode `
    -Ilibs/base/include -Ilibs/storage/include -Ilibs/storage/src `
    tools/empty-base-content/main.cpp `
    build/libs/storage/libv8_storage.a build/libs/base/libv8_base.a `
    -o build/empty-base-content.exe

build/empty-base-content.exe C:\temp\empty\1Cv8.1CD libs/storage/src/empty_base_content.cpp
```

Утилита печатает число таблиц, индексов, файлов `PARAMS` и размер текста
схемы. После пересоздания содержимого нужно пересобрать `v8_storage` и `v8tool`
и прогнать `v8_tests` и `v8_designer_tests` — тесты `storage_create_empty_*`
сверяют структуру и первые правки.

## Что снимается и что генерируется

- **Снимается побайтово:** 66 дескрипторов таблиц (узел `{"Files",…}`
  обнуляется: номера страниц выдаст писатель), текст `DBSCHEMA`, `DBNames`,
  `locale.inf`, `evlogparams.inf`, `NEWGENCREATED`/`NEWGENDROPPED`, значения
  `IBVERSION` и `SCHEMASTORAGE`.
- **Заменяется шаблонами:** `log.inf` — GUID меняется на `@GUID@`,
  `ibparams.inf` — длинное число на `@U64@`, `DBNamesVersion-DBNames` — GUID на
  `@GUID@`. Эти три значения платформа генерирует для каждой базы заново.
- **BOM** у всех текстов снимается и дописывается писателем: платформа хранит
  тексты с BOM, а в исходнике он мешает читать diff.

## Проверка снятого содержимого

Созданная база сравнивается с эталоном так: `1cd tables` и `1cd desc` всех
таблиц (номера страниц в `{"Files",…}` и в заголовке `desc` игнорируются),
`1cd verify --indexes`, а также побайтовое сравнение `DBSCHEMA`,
`CURRENTSCHEMA`, `locale.inf`, `evlogparams.inf`, `DBNames` и
`NEWGENCREATED`/`NEWGENDROPPED`. Платформенная проверка — `ibcmd infobase
dump`, `config save --db` и применение реальной конфигурации в созданную базу
(см. ADR-0084).

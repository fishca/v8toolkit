# Шаблоны описателей видов объектов

Инструмент для следующего этапа плана issue #7–#44: снять с эталонной
конфигурации описатель нового вида и превратить его в C++-шаблон с
заполнителями.  Протокол замера описан в
[ADR-0104](../../docs/adr/0104-object-templates.md).

## Как получить эталонную конфигурацию

1. Создать файловую базу платформой 8.3.27.1989:

   ```
   1cv8 CREATEINFOBASE File="C:\temp\ref\base"; /DisableStartupDialogs
   ```

2. Загрузить в неё конфигурацию с объектами нужных видов (демонстрационная
   `conf.cf` содержит 29 коллекций) и обновить конфигурацию базы данных:

   ```
   1cv8 DESIGNER /F C:\temp\ref\base /LoadCfg conf.cf /DisableStartupDialogs
   1cv8 DESIGNER /F C:\temp\ref\base /UpdateDBCfg /DisableStartupDialogs
   ```

3. Распаковать тексты `CONFIG`:

   ```
   v8tool 1cd config C:\temp\ref\base\1Cv8.1CD --extract C:\temp\ref\config --all
   ```

4. Найти в корне (`root` → имя файла конфигурации) список класса нужной
   коллекции, взять первый UUID и прочитать его файл.

## Как снять соответствие «имя → число»

Свойства-перечисления проверяются одной выгрузкой: создать объекты со
значениями 0…N, выгрузить конфигурацию и прочитать XML.

```
v8tool 1cd addobject <база> CommandGroup Кат3 --property category=3
1cv8 DESIGNER /F <база> /DumpConfigToFiles C:\temp\ref\dump /DisableStartupDialogs
```

В XML `<Category>`/`<Representation>` будет имя платформы либо `xsi:nil` для
недопустимого числа (замер групп команд: 1/2/4/8 и 0/1/2/3).

## Что коммитим

Только короткие тексты описателей и таблицы соответствий — как
`kExchangePlanTemplate` и `empty_base_content.cpp`.  Бинарные базы, `.cf` и
XML-выгрузки в репозиторий не попадают (ADR-0008).

## Скрипт

`extract.py` читает каталог из шага 3: находит список класса по GUID коллекции,
берёт первый объект, заменяет UUID объекта и поля «имя / синоним / комментарий»
заполнителями и печатает C++-шаблон и список прочих UUID, которые надо
генерировать при создании.  Проверен на группе команд: результат совпал с
шаблоном `libs/metadata/src/kinds/command_group.inc`, снятым вручную.

```
python tools/object-template/extract.py C:/temp/ref/config \
    1c57eabe-7349-44b3-b1de-ebfeab67b47d CommandGroup
```

Заголовки, `storage`, `createsTables` и `defaults` записи реестра скрипт не
выводит — они заполняются по замеру: `storage`/`createsTables` — по тому,
создаёт ли вид таблицы, `defaults` — по значениям полей в эталонном объекте.

## Проверка результата

Записать объект без платформы, затем:

```
1cv8 DESIGNER /F <база> /DumpConfigToFiles <каталог>   — код 0
1cv8 DESIGNER /F <база> /UpdateDBCfg                    — код 0
v8tool 1cd verify <база> --indexes                      — замечаний нет
```

В выгрузке объект должен появиться с теми же свойствами, что записаны.

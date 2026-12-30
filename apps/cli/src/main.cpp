#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "v8/base/diagnostic.h"
#include "v8/base/string_utils.h"
#include "v8/base/version.h"
#include "v8/bsl/interpreter.h"
#include "v8/bsl/lexer.h"
#include "v8/bsl/parser.h"
#include "v8/form/form.h"
#include "v8/form/form_dump_create.h"
#include "v8/form/form_styles.h"
#include "v8/form/form_types.h"
#include "v8/form/form_xml_writer.h"
#include "v8/metadata/cf_catalog.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/edt_project.h"
#include "v8/metadata/config_writer.h"
#include "v8/metadata/external_object.h"
#include "v8/metadata/object_kinds.h"
#include "v8/metadata/object_templates.h"
#include "v8/metadata/platform_cache.h"
#include "v8/metadata/db_schema.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/mxl/mxl_edit.h"
#include "v8/mxl/mxl_validate.h"
#include "v8/mxl/mxl_writer.h"
#include "v8/storage/bytes.h"
#include "v8/storage/deflate.h"
#include "v8/storage/container.h"
#include "v8/storage/database.h"
#include "v8/storage/database_create.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/free_pages.h"
#include "v8/storage/index.h"
#include "v8/storage/inflate.h"
#include "v8/storage/page_file.h"
#include "v8/xml/document.h"

#include "mxl_command.h"

namespace {

std::u16string u16Number(std::uint32_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}


void setupConsole() {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

void printLine(std::u16string_view text) {
    std::cout << v8::base::toUtf8(text) << '\n';
}

void printError(std::u16string_view text) {
    std::cerr << v8::base::toUtf8(text) << '\n';
}

// Консольный приёмник вывода команды `mxl`: тот же код, что проверяют тесты,
// пишет здесь в stdout/stderr.
class ConsoleMxlOutput final : public v8::cli::MxlOutput {
public:
    void line(std::u16string_view text) override {
        printLine(text);
    }
    void error(std::u16string_view text) override {
        printError(text);
    }
};

#if defined(_WIN32)
std::string toUtf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(),
                          size, nullptr, nullptr);
    return result;
}
#endif

std::u16string readSource(const std::filesystem::path& path, std::u16string* error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        *error = u"Не удалось открыть файл: " + path.u16string();
        return {};
    }

    std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }
    return v8::base::fromUtf8(bytes);
}

/// Файл payload байтами: картинка и макет пишутся как есть, без разбора
/// кодировки.
bool readBytesFile(const std::filesystem::path& path, std::vector<std::uint8_t>* bytes,
                   std::u16string* error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        *error = u"Не удалось открыть файл: " + path.u16string();
        return false;
    }
    bytes->assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return true;
}

void printDiagnostics(const v8::base::DiagnosticSink& diagnostics) {
    for (const v8::base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
        printError(v8::base::formatDiagnostic(diagnostic));
    }
}

void printUsage() {
    printLine(u"v8toolkit " + v8::base::fromUtf8(std::string(v8::base::kVersion)) +
              u" — инструменты открытого ядра платформы");
    printLine(u"");
    printLine(u"Использование:");
    printLine(u"  v8tool version              версия и сведения о сборке");
    printLine(u"  v8tool check <файл.bsl>     проверить синтаксис модуля");
    printLine(u"  v8tool lex <файл.bsl>       вывести поток токенов");
    printLine(u"  v8tool run <файл.bsl>       выполнить модуль");
    printLine(u"");
    printLine(u"  v8tool 1cd info <файл.1CD>            сведения о базе");
    printLine(u"  v8tool 1cd tables <файл.1CD>          список таблиц");
    printLine(u"  v8tool 1cd fields <файл.1CD> <таблица> описание полей таблицы");
    printLine(u"  v8tool 1cd desc <файл.1CD> [таблица]   дескриптор таблицы и номера её объектов");
    printLine(u"  v8tool 1cd index <файл.1CD> <таблица>   индексы: ключи, дерево, проверка");
    printLine(u"                                                (--check, --entries, --raw, --tree, "
              u"--index N, --limit N)");
    printLine(u"  v8tool 1cd record <файл.1CD> <таблица> <запись>  сырые байты записи");
    printLine(u"                                                (--write <hex> — диагностическая "
              u"перезапись без индексов)");
    printLine(u"  v8tool 1cd dump <файл.1CD> <таблица>  строки (--limit, --offset, --json, --all, "
              u"--blobs)");
    printLine(u"  v8tool 1cd config <файл.1CD>          конфигурация (--extract <каталог>, "
              u"--limit, --all)");
    printLine(u"  v8tool 1cd blobs <файл.1CD> <таблица> <каталог>");
    printLine(u"                                                выгрузить BLOB-поля строк в файлы");
    printLine(u"  v8tool 1cd verify <файл.1CD>          проверка структуры базы (--indexes)");
    printLine(u"  v8tool 1cd set <файл.1CD> <таблица> <запись> <поле> <значение>");
    printLine(u"                                                правка поля (--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd putblob <файл.1CD> <таблица> <запись> <поле> <файл>");
    printLine(u"                                                заменить BLOB-значение");
    printLine(u"  v8tool 1cd addrow <файл.1CD> <таблица> --value \"поле=значение\"");
    printLine(u"                                                добавить строку");
    printLine(u"  v8tool 1cd delrow <файл.1CD> <таблица> <запись>");
    printLine(u"                                                пометить строку удалённой");
    printLine(u"  v8tool 1cd repack <файл.1CD> --out <новый.1CD>  пересобрать файл базы");
    printLine(u"  v8tool 1cd update <файл.1CD> <справочник>  правка справочника (--name, --synonym, --comment,");
    printLine(u"                                                 --object-presentation, --list-presentation,");
    printLine(u"                                                 --extended-object-presentation,");
    printLine(u"                                                 --extended-list-presentation, --explanation)");
    printLine(u"                                                 (--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd attributes <файл.1CD> <справочник>");
    printLine(u"                                                 реквизиты справочника");
    printLine(u"  v8tool 1cd addattribute <файл.1CD> <справочник> --name <имя> --type <тип>");
    printLine(u"                                                 добавить реквизит (--synonym, --comment,");
    printLine(u"                                                 --dry-run, --no-backup)");
    printLine(u"  v8tool 1cd setattribute <файл.1CD> <справочник> --name <имя> [--new-name|--type]");
    printLine(u"                                                 правка реквизита");
    printLine(u"  v8tool 1cd removeattribute <файл.1CD> <справочник> <имя>  удалить реквизит");
    printLine(u"  v8tool 1cd tabulars <файл.1CD> <справочник>  табличные части справочника");
    printLine(u"  v8tool 1cd addtabsection <файл.1CD> <справочник> <имя> "
              u"[--attribute <имя:тип>]…");
    printLine(u"                                                 (--synonym, --comment, "
              u"--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd removetabsection <файл.1CD> <справочник> <ТЧ>  удалить табличную часть");
    printLine(u"  v8tool 1cd addtsattribute|removetsattribute|settsattribute <файл.1CD> "
              u"<справочник> <ТЧ>");
    printLine(u"                                                 --name <имя> [--type …] "
              u"[--new-name …]");
    printLine(u"  v8tool 1cd module <файл.1CD> <справочник> <object|manager> [--out <файл>]");
    printLine(u"                                                 прочитать модуль объекта или менеджера");
    printLine(u"  v8tool 1cd setmodule <файл.1CD> <справочник> <object|manager> --file <файл.bsl>");
    printLine(u"                                                 записать модуль (--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd addmodule <файл.1CD> <имя>    создать общий модуль "
              u"(--synonym, --comment, --file, --dry-run, --no-backup)");
    printLine(u"  v8tool 1cd commonmodule <файл.1CD> <имя>   прочитать модуль (--out <файл>)");
    printLine(u"  v8tool 1cd setcommonmodule <файл.1CD> <имя> --file <модуль.bsl>  записать модуль");
    printLine(u"  v8tool 1cd setcommonprops <файл.1CD> <имя> [--new-name ...] [флаги]  свойства модуля");
    printLine(u"  v8tool 1cd removecommonmodule <файл.1CD> <имя>  удалить общий модуль");
    printLine(u"  v8tool 1cd rootmodule <файл.1CD> <managed|session|external|ordinary> [--out]");
    printLine(u"  v8tool 1cd setrootmodule <файл.1CD> <вид> --file <модуль.bsl>");
    printLine(u"  v8tool 1cd sessionparams <файл.1CD>  параметры сеанса");
    printLine(u"  v8tool 1cd addsessionparam <файл.1CD> <имя> [--type …] [--synonym]");
    printLine(u"  v8tool 1cd setsessionparam <файл.1CD> <имя> [--new-name|--type|…]");
    printLine(u"  v8tool 1cd commonattrs <файл.1CD>  общие реквизиты");
    printLine(u"  v8tool 1cd addcommonattr <файл.1CD> <имя> [--type …] [--synonym]");
    printLine(u"  v8tool 1cd setcommonattr <файл.1CD> <имя|uuid> [--new-name|--type|…]");
    printLine(u"  v8tool 1cd removecommonattr <файл.1CD> <имя|uuid>  удалить общий реквизит");
    printLine(u"  v8tool 1cd exchangeplans <файл.1CD>  планы обмена");
    printLine(u"  v8tool 1cd addexchangeplan <файл.1CD> <имя> [--synonym|--comment|--content|…]");
    printLine(u"  v8tool 1cd setexchangeplan <файл.1CD> <имя|uuid> [--new-name|…]");
    printLine(u"  v8tool 1cd removeexchangeplan <файл.1CD> <имя|uuid>  удалить план обмена");
    printLine(u"  v8tool 1cd planattrs <файл.1CD> <план>  реквизиты плана обмена");
    printLine(u"  v8tool 1cd addplanattr <файл.1CD> <план> <имя> [--type …] [--synonym]");
    printLine(u"  v8tool 1cd setplanattr <файл.1CD> <план> <имя> [--new-name|--type|…]");
    printLine(u"  v8tool 1cd removeplanattr <файл.1CD> <план> <имя>  удалить реквизит плана");
    printLine(u"  v8tool 1cd documentattrs <файл.1CD> <документ>  реквизиты документа");
    printLine(u"  v8tool 1cd adddocumentattr <файл.1CD> <документ> <имя> [--type …] [--synonym]");
    printLine(u"  v8tool 1cd setdocumentattr <файл.1CD> <документ> <имя> [--new-name|--type|…]");
    printLine(u"  v8tool 1cd removedocumentattr <файл.1CD> <документ> <имя>  удалить реквизит");
    printLine(u"  v8tool 1cd documenttabulars <файл.1CD> <документ>  табличные части документа");
    printLine(u"  v8tool 1cd adddocumenttabular <файл.1CD> <документ> <имя> [--attribute <имя:"
              u"тип>]");
    printLine(u"  v8tool 1cd removedocumenttabular <файл.1CD> <документ> <ТЧ>  удалить ТЧ");
    printLine(u"  v8tool 1cd adddocumenttabularattr <файл.1CD> <документ> <ТЧ> <имя> --type …");
    printLine(u"  v8tool 1cd setdocumenttabularattr|removedocumenttabularattr <база> <док> <ТЧ> "
              u"<имя>");
    printLine(u"  v8tool 1cd journalcolumns <файл.1CD> <журнал>  графы журнала документов");
    printLine(u"  v8tool 1cd addjournalcolumn <файл.1CD> <журнал> <имя> --references "
              u"Document.<имя>.Attribute.<имя>[;…]");
    printLine(u"  v8tool 1cd setjournalcolumn|removejournalcolumn <база> <журнал> <имя> "
              u"[--new-name|--references|--synonym|--comment]");
    printLine(u"  v8tool 1cd inforegisters <файл.1CD>  регистры сведений");
    printLine(u"  v8tool 1cd inforegisterfields <файл.1CD> <имя>  измерения и ресурсы");
    printLine(u"  v8tool 1cd addinforegister <файл.1CD> <имя> --dimension <имя:тип> "
              u"[--resource <имя:тип>]… [--periodicity …]");
    printLine(u"  v8tool 1cd accumregisters <файл.1CD>  регистры накопления");
    printLine(u"  v8tool 1cd accumregisterfields <файл.1CD> <имя>  измерения и ресурсы");
    printLine(u"  v8tool 1cd addaccumregister <файл.1CD> <имя> --recorder <Документ> "
              u"--resource <имя:тип> [--dimension <имя:тип>]… [--kind …]");
    printLine(u"  v8tool 1cd chartsaccounts <файл.1CD>  планы счетов");
    printLine(u"  v8tool 1cd addchartofaccounts <файл.1CD> <имя> [--synonym <текст>] "
              u"[--comment <текст>]");
    printLine(u"  v8tool 1cd chartsofcharacteristictypes <файл.1CD>  планы видов характеристик");
    printLine(u"  v8tool 1cd addchartofcharacteristictypes <файл.1CD> <имя> [--code-length N] "
              u"[--description-length N] [--hierarchical] [--type Catalog.<имя>;…] "
              u"[--synonym <текст>] [--comment <текст>]");
    printLine(u"  v8tool 1cd accountingregisters <файл.1CD>  регистры бухгалтерии");
    printLine(u"  v8tool 1cd accountingregisterfields <файл.1CD> <имя>  измерения и ресурсы");
    printLine(u"  v8tool 1cd addaccountingregister <файл.1CD> <имя> --chart <План> "
              u"--recorder <Документ> --resource <имя:тип> [--dimension <имя:тип>]… "
              u"[--correspondence] [--totals-splitting] [--period-adjustment N]");
    printLine(u"  v8tool 1cd planforms <файл.1CD> <план>  формы плана обмена");    printLine(u"  v8tool 1cd addplanform <файл.1CD> <план> <имя> [--synonym] [--from]");
    printLine(u"  v8tool 1cd setplanform <файл.1CD> <план> <имя> [--new-name|--synonym]");
    printLine(u"  v8tool 1cd removeplanform <файл.1CD> <план> <имя>  удалить форму плана");
    printLine(u"  v8tool 1cd plantabulars <файл.1CD> <план>  табличные части плана");
    printLine(u"  v8tool 1cd plancommands <файл.1CD> <план>  команды плана");
    printLine(u"  v8tool 1cd addplancommand <файл.1CD> <план> <имя> [--synonym] [--comment]");
    printLine(u"  v8tool 1cd setplancommand <файл.1CD> <план> <имя> [--new-name|--synonym|--comment]");
    printLine(u"  v8tool 1cd removeplancommand <файл.1CD> <план> <имя>");
    printLine(u"  v8tool 1cd plancommandmodule <файл.1CD> <план> <команда> [--out <файл>]");
    printLine(u"  v8tool 1cd setplancommandmodule <файл.1CD> <план> <команда> --file <модуль.bsl>");
    printLine(u"  v8tool 1cd filtercriteria <файл.1CD>  критерии отбора");
    printLine(u"  v8tool 1cd addfiltercriterion <файл.1CD> <имя> --type Catalog.<справочник> [--synonym <текст>] [--comment <текст>] [--content <пути>]");
    printLine(u"  v8tool 1cd setfiltercriterion <файл.1CD> <имя> [--new-name <имя>] [--type ...] [--synonym <текст>] [--comment <текст>] [--content <пути>]");
    printLine(u"  v8tool 1cd removefiltercriterion <файл.1CD> <имя>");
    printLine(u"  v8tool 1cd eventsubscriptions <файл.1CD>  подписки на события");
    printLine(u"  v8tool 1cd addeventsubscription <файл.1CD> <имя> --source Catalog.<имя> --event BeforeWrite --handler CommonModule.<модуль>.<метод> [--source ...] [--synonym <текст>] [--comment <текст>]");
    printLine(u"  v8tool 1cd seteventsubscription <файл.1CD> <имя> [--new-name <имя>] [--source ...] [--event <событие>] [--handler <модуль>.<метод>] [--synonym <текст>] [--comment <текст>]");
    printLine(u"  v8tool 1cd removeeventsubscription <файл.1CD> <имя>");
    printLine(u"  v8tool 1cd scheduledjobs <файл.1CD>  регламентные задания");
    printLine(u"  v8tool 1cd addscheduledjob <файл.1CD> <имя> --method CommonModule.<модуль>.<метод> [--synonym <текст>] [--comment <текст>] [--no-use] [--predefined] [--restart-count N] [--restart-interval N] [--schedule <every:сек|daily[:ЧЧ:ММ]|weekly:дни|monthly:день>]");
    printLine(u"  v8tool 1cd setscheduledjob <файл.1CD> <имя> [--new-name <имя>] [--method <модуль>.<метод>] [--use|--no-use] [--predefined|--no-predefined] [--restart-count N] [--restart-interval N] [--schedule ...] [--begin-time ЧЧ:ММ] [--weekdays 1,3,5]");
    printLine(u"  v8tool 1cd removescheduledjob <файл.1CD> <имя>");
    printLine(u"  v8tool 1cd objects <файл.1CD> [вид]  объекты вида (--kind <вид>)");
    printLine(u"  v8tool 1cd object <файл.1CD> <вид> <имя>  свойства объекта вида");
    printLine(u"  v8tool 1cd addobject <файл.1CD> <вид> <имя> [--synonym <текст>] [--comment <текст>]");
    printLine(u"                                                 [--uuid <uuid>] [--property ключ=значение]");
    printLine(u"                                                 [--value <значение>]… — значения перечисления");
    printLine(u"  v8tool 1cd setobject <файл.1CD> <вид> <имя> [--new-name <имя>] [--synonym <текст>] [--comment <текст>]");
    printLine(u"                                                 [--property ключ=значение]");
    printLine(u"  v8tool 1cd removeobject <файл.1CD> <вид> <имя>");
    printLine(u"                                                 вид — CommonForm («Общие формы»), "
              u"CommonTemplate («Общие макеты»),");
    printLine(u"                                                 CommonPicture («Общие картинки»), "
              u"CommonCommand («Общие команды»),");
    printLine(u"                                                 CommandGroup («Группы команд»), "
              u"SettingsStorage («Хранилища настроек»),");
    printLine(u"                                                 FunctionalOption («Функциональные "
              u"опции»), FunctionalOptionsParameter («Параметры");
    printLine(u"                                                 функциональных опций»), "
              u"DefinedType («Определяемые типы»),");
    printLine(u"                                                 XDTOPackage («XDTO-пакеты»), "
              u"WebService («Web-сервисы»),");
    printLine(u"                                                 HTTPService («HTTP-сервисы»), "
              u"WSReference («WS-ссылки»),");
    printLine(u"                                                 WebSocketClient "
              u"(«WebSocket-клиенты»), IntegrationService («Сервисы интеграции»),");
    printLine(u"                                                 Style («Стили»), "
              u"Enum («Перечисления»);");
    printLine(u"                                                 свойства-ссылки задаются путём "
              u"объекта:");
    printLine(u"                                                 --property use=Catalog.Организации "
              u"(список — через «;»),");
    printLine(u"                                                 --property location=Constant.Имя,");
    printLine(u"                                                 --property group=CommandGroup.Имя "
              u"(группа общей команды обязательна),");
    printLine(u"                                                 --property type=Catalog.Товары "
              u"(набор типов определяемого типа — через «;»)");
    printLine(u"                                                 --property type=TextDocument "
              u"(тип общего макета),");
    printLine(u"                                                 --property choice=true "
              u"(доступность картинки для выбора),");
    printLine(u"                                                 --property namespace=http://… "
              u"(пространство имён XDTO-пакета или web-сервиса),");
    printLine(u"                                                 --property rooturl=api "
              u"(корневой URL HTTP-сервиса),");
    printLine(u"                                                 --property file=svc.1cws "
              u"(файл публикации web-сервиса; по умолчанию <имя>.1cws),");
    printLine(u"                                                 --property reuse=AutoUse "
              u"(использование сеансов сервиса),");
    printLine(u"                                                 --property locationurl=http://… "
              u"(адрес описания WS-ссылки),");
    printLine(u"                                                 --property address=http://… "
              u"(адрес сервиса интеграции),");
    printLine(u"                                                 --property url=ws://…, user=…, "
              u"password=…, osauth=true (WebSocket-клиент)");
    printLine(u"                                                 (--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd values <файл.1CD> <вид> <имя>  значения перечисления");
    printLine(u"  v8tool 1cd addvalue <файл.1CD> <вид> <имя> <значение> [--synonym <текст>] [--comment <текст>] [--uuid <uuid>]");
    printLine(u"  v8tool 1cd setvalue <файл.1CD> <вид> <имя> <значение> [--new-name <имя>] [--synonym <текст>] [--comment <текст>]");
    printLine(u"  v8tool 1cd removevalue <файл.1CD> <вид> <имя> <значение>");
    printLine(u"  v8tool 1cd movevalue <файл.1CD> <вид> <имя> <значение> <позиция>");
    printLine(u"                                                 значения пишутся в описатель вида, "
              u"порядок — порядок списка");
    printLine(u"                                                 (сейчас есть у Enum — "
              u"«Перечисления»; --dry-run, --no-backup)");
    printLine(u"  v8tool 1cd payload <файл.1CD> <вид> <имя> <суффикс> [--out <файл>]");
    printLine(u"                                                 текст payload: у формы — тело "
              u"формы, у модуля — BSL;");
    printLine(u"                                                 у картинки и макета — байты, "
              u"выгружаются в файл --out");
    printLine(u"  v8tool 1cd setpayload <файл.1CD> <вид> <имя> <суффикс>");
    printLine(u"                                                 (--text <текст>|--file <файл>) "
              u"(--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd templates <файл.1CD> <вид> <объект>  макеты справочника, документа, "
              u"отчёта, обработки и планов");
    printLine(u"  v8tool 1cd addtemplate <файл.1CD> <вид> <объект> <имя> [--type …] [--synonym] "
              u"[--comment] [--uuid]");
    printLine(u"                                                 вид — Catalog, Document, Report, "
              u"DataProcessor, ExchangePlan, ChartOfAccounts, ChartOfCharacteristicTypes;");
    printLine(u"                                                 тип — SpreadsheetDocument по умолчанию");
    printLine(u"                                                 (--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd templatepayload <файл.1CD> <вид> <объект> <имя> [--out <файл>]  "
              u"тело макета байтами");
    printLine(u"  v8tool 1cd settemplatepayload <файл.1CD> <вид> <объект> <имя> "
              u"(--file <файл>|--text <текст>)");
    printLine(u"                                                 (--dry-run, --no-backup)");
    printLine(u"  v8tool 1cd removetemplate <файл.1CD> <вид> <объект> <имя>  удалить макет "
              u"у объекта");
    printLine(u"  v8tool 1cd addplantabular <файл.1CD> <план> <имя> [--synonym]");
    printLine(u"  v8tool 1cd removeplantabular <файл.1CD> <план> <имя>");
    printLine(u"  v8tool 1cd addplantabattr <файл.1CD> <план> <ТЧ> <имя> [--type …]");
    printLine(u"  v8tool 1cd removeplantabattr <файл.1CD> <план> <ТЧ> <имя>");
    printLine(u"  v8tool 1cd addcatalog <файл.1CD> <имя>   добавить справочник (--stage — только неприменённая)");
    printLine(u"                                                (--uuid, --dry-run, --no-backup)");
    printLine(u"                                                таблицы создаст платформа при "
              u"применении конфигурации");
    printLine(u"  v8tool 1cd initconfig <файл.1CD>        создать первую конфигурацию пустой базы");
    printLine(u"                                                (--name, --uuid, --dry-run, "
              u"--no-backup)");
    printLine(u"  v8tool 1cd createbase <файл.1CD>        создать пустую базу без платформы");
    printLine(u"  v8tool 1cd apply <файл.1CD>             применить неприменённую конфигурацию");
    printLine(u"  v8tool 1cd syncschema <файл.1CD>        дописать недостающие поля в схему");
    printLine(u"  v8tool 1cd clearcaches|purgecache <файл.1CD>  сбросить кэши 1С (--all)");
    printLine(u"  v8tool 1cd getblob|putraw|blobfield|addfield <файл.1CD> …  "
              u"низкоуровневые BLOB и поля");
    printLine(u"");
    printLine(u"  v8tool cf info <файл.cf|.cfe|.epf|.erf>     сведения о контейнере");
    printLine(u"  v8tool cf list <файл> [--limit N]           элементы контейнера");
    printLine(u"  v8tool cf extract <файл> <каталог>          распаковать элементы "
              u"(--name <элемент>)");
    printLine(u"  v8tool cf config <файл.cf|.1CD>             метаданные конфигурации");
    printLine(u"  v8tool cf modules <файл.cf|.1CD>            корневые модули конфигурации");
    printLine(u"                                                 (--object <имя|GUID> — модули "
              u"объекта, --category <имя> — обзор по категории)");
    printLine(u"  v8tool cf tree <файл.cf|.1CD>               дерево метаданных (--depth 1..3, "
              u"--limit N, --all, --category)");
    printLine(u"  v8tool cf object <файл.cf|.1CD> <имя|GUID>  состав объекта метаданных");
    printLine(u"  v8tool cf form <файл.cf|.1CD> <объект>      формы объекта или разбор одной");
    printLine(u"                                                (--form <имя|GUID>): элементы, "
              u"реквизиты, команды;");
    printLine(u"                                                (--form <имя> --node <элемент>): "
              u"узел сериализации (ALL — вся форма);");
    printLine(u"                                                (--attribute <реквизит>): узел "
              u"реквизита формы");
    printLine(u"  v8tool cf mxl <файл.cf|.1CD> <объект>       макеты объекта или сводка MXL");
    printLine(u"                                                (--template <имя|GUID>)");
    printLine(u"  v8tool ext info <файл.epf|.erf>             свойства внешнего объекта");
    printLine(u"  v8tool ext new <файл.epf|.erf> <имя>        создать внешнюю обработку");
    printLine(u"                                                или отчёт (--synonym, --comment)");
    printLine(u"  v8tool ext set <файл> [--name имя] [--synonym текст] [--comment текст]");
    printLine(u"  v8tool ext attr add|set|remove <файл> <имя>  реквизиты объекта");
    printLine(u"                                                (--type string|number|date|boolean|"
              u"reference,");
    printLine(u"                                                --length, --digits, --fraction, "
              u"--ref-guid <GUID>)");
    printLine(u"  v8tool ext tab add|set|remove <файл> <имя>  табличные части");
    printLine(u"  v8tool ext tab-attr add|set|remove <файл> <табличная часть> <имя>");
    printLine(u"                                                тип и --ref-guid — как у attr");
    printLine(u"                                                remove --clear-references — "
              u"очистить ссылки в формах и copyinfo");
    printLine(u"  v8tool ext form add|set|remove <файл> <имя>  управляемые формы "
              u"(--synonym, --comment)");
    printLine(u"  v8tool ext form set-default <файл> <форма>  назначить основную форму");
    printLine(u"  v8tool ext form-attr add|set|remove|list|use-always <файл> <форма> [<имя>]");
    printLine(u"                                                реквизиты управляемой формы "
              u"(--type, --length, --digits,");
    printLine(u"                                                --fraction, --ref-guid; list — "
              u"список реквизитов)");
    printLine(u"                                                remove --clear-references — "
              u"очистить ссылки в форме");
    printLine(u"  v8tool ext form-field add <файл> <форма> <реквизит>  поле ввода на форме");
    printLine(u"                                                (--name <поле>, "
              u"--title <заголовок>, --source form|object|column, --tabular <ТЧ>)");
    printLine(u"  v8tool ext form-table add <файл> <форма> <ТЧ>  табличная часть таблицей на "
              u"форме");
    printLine(u"                                                (--name <таблица>, "
              u"--title <заголовок>, --no-line-number)");
    printLine(u"  v8tool ext form set-item <файл> <форма> <элемент>  свойства элемента формы");
    printLine(u"                                                (--title, --tooltip, --visible, "
              u"--enabled, --read-only,");
    printLine(u"                                                --font, --title-font, --event "
              u"Имя=Процедура, --remove-event,");
    printLine(u"                                                --clear-events, --no-handlers; "
              u"остальные свойства — как у");
    printLine(u"                                                form set-item-db)");
    printLine(u"  v8tool ext form set-group <файл> <форма> <группа> [<новое имя>] "
              u"[--title текст]");
    printLine(u"  v8tool ext form set-events|set-header <файл> <форма> …");
    printLine(u"                                                события и заголовок формы — "
              u"как у form *-db");
    printLine(u"  v8tool ext form add-group|add-button|add-decoration|add-pages|add-page "
              u"<файл> <форма> …");
    printLine(u"                                                свойства и контейнеры — как у "
              u"form *-db");
    printLine(u"  v8tool ext form remove-item|move-item|move-field-to-group|");
    printLine(u"    move-field-out-of-group|move-field-in-group <файл> <форма> …");
    printLine(u"                                                состав, порядок и вложенность "
              u"элементов");
    printLine(u"  v8tool ext form command list|add|set|remove <файл> <форма> [<команда>]");
    printLine(u"                                                команды формы (add: --synonym, "
              u"--action, --no-handlers; set: --new-name)");
    printLine(u"  v8tool ext form-module get|set <файл> <форма> [<файл.bsl>] [--out <файл>]");
    printLine(u"                                                модуль управляемой формы");
    printLine(u"  v8tool ext template add|set|remove|get <файл> <имя>  макеты объекта "
              u"(--type spreadsheet|text|dcs|html|active|graphic|binary, --file <тело>; "
              u"get --out <файл>)");
    printLine(u"  v8tool ext module get|set <файл> [<файл.bsl>]  модуль объекта "
              u"(--out <файл> для get)");
    printLine(u"  v8tool mxl <файл.mxl>                       сводка отдельного табличного "
              u"документа");
    printLine(u"  v8tool mxl summary|new|set|format|merge|    сборка и правка макета "
              u"(v8tool mxl help)");
    printLine(u"    unmerge|size|rows|cols|area|print|save|");
    printLine(u"    verify|diff");
    printLine(u"");
    printLine(u"  v8tool inspect <проект>     проект 1C:EDT: конфигурация, объекты, состав");
    printLine(u"                                                 (--all — реквизиты и формы каждого объекта)");
    printLine(u"  v8tool xml check <файл.xml> проверить XML и байтовый round-trip");
    printLine(u"  v8tool form set <Form.xml> <id> [--name имя] [--title текст] "
              u"[--tooltip текст] [--visible true|false] [--enabled true|false] "
              u"[--readonly true|false] [--multi-line true|false] "
              u"[--show-title true|false] [--title-location 0..5] "
              u"[--orientation Vertical|Horizontal] [--representation None|Strong|Weak|Normal] "
              u"[--behavior Usual|Collapsible] [--collapsed true|false] "
              u"[--columns N] [--width N] [--height N] "
              u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events]");
    printLine(u"  v8tool form add-button <Form.xml> <id-родителя> <имя> "
              u"[--title текст] [--command команда] [--default]");
    printLine(u"  v8tool form set-form <Form.xml> [--title текст] "
              u"[--auto-title true|false] [--command-bar none|auto|top|bottom] "
              u"[--vertical-scroll auto|use|use-if-necessary|use-without-stretch] "
              u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events]");
    printLine(u"                                                свойства заголовка и "
              u"события самой формы в XML-выгрузке");
    printLine(u"  v8tool form create <выгрузка> <справочник> <имя> [--synonym текст]");
    printLine(u"  v8tool form create-db <база> <справочник> <имя> [--synonym текст] [--from форма] [--apply]");
    printLine(u"                                                без выгрузки и Конфигуратора: "
              u"форма в CONFIGSAVE");
    printLine(u"  v8tool form rename-db <база> <справочник> <форма> <новое имя> [--synonym текст] [--apply]");
    printLine(u"  v8tool form delete-db <база> <справочник> <форма> [--apply]");
    printLine(u"  v8tool form add-field-db <база> <справочник> <форма> <поле> "
              u"[--attribute реквизит] [--title текст] [--group группа] [--apply]");
    printLine(u"  v8tool form remove-field-db <база> <справочник> <форма> <поле> [--apply]");
    printLine(u"  v8tool form move-field-db <база> <справочник> <форма> <поле> "
              u"--up|--down [--apply]");
    printLine(u"  v8tool form set-field-db <база> <справочник> <форма> <поле> "
              u"[--new-name имя] [--title текст] [--visible true|false] [--apply]");
    printLine(u"  v8tool form set-item-db <база> <справочник> <форма> <элемент> "
              u"[--title текст] [--tooltip текст] [--visible true|false] "
              u"[--enabled true|false] [--read-only true|false] [--multi-line true|false] "
              u"[--title-location 0..5] [--width N] [--height N] "
              u"[--show-title true|false] [--orientation 0..3] "
              u"[--representation 0..3] [--behavior 0..2] "
              u"[--collapsed true|false] [--title-font спека] [--font спека] "
              u"[--pages-representation None|TabsOnTop|TabsOnBottom] "
              u"[--button-group-representation Auto|Compact] "
                   u"[--command-source None|Form|FormCommandPanelGlobalCommands|Item.<имя>] "
                   u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events] "
                   u"[--no-handlers] [--apply]");
    printLine(u"  v8tool form set-events-db <база> <справочник> <форма> "
              u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events] "
              u"[--no-handlers] [--apply]");
    printLine(u"                                                события самой формы "
              u"в CONFIGSAVE");
    printLine(u"  v8tool form set-header-db <база> <справочник> <форма> "
              u"[--title текст] [--auto-title true|false] "
              u"[--command-bar none|auto|top|bottom] "
              u"[--vertical-scroll auto|use|use-if-necessary|use-without-stretch] "
              u"[--apply]");
    printLine(u"                                                заголовок формы "
              u"в CONFIGSAVE");
    printLine(u"  v8tool form module-db <база> <владелец> <форма> [--out <файл>]");
    printLine(u"                                                модуль формы из базы "
              u"(как Ext/Form/Module.bsl)");
    printLine(u"  v8tool form payload-db <база> <владелец> <форма> [--out <файл>]");
    printLine(u"                                                текст двоичной записи "
              u"формы из базы");
    printLine(u"  v8tool form set-module-db <база> <владелец> <форма> --file <модуль.bsl>");
    printLine(u"                                                [--check] [--apply] — "
              u"записать модуль формы");
    printLine(u"  v8tool form add-group-db <база> <справочник> <форма> <группа> "
              u"[--title текст] [--orientation Vertical|Horizontal|AlwaysHorizontal|"
              u"HorizontalIfPossible] [--behavior Usual|Collapsible|PopUp] "
              u"[--representation None|Strong|Weak|Normal] [--show-title true|false] "
              u"[--collapsed true|false] [--hspacing 0..5] [--halign 0..3] "
              u"[--title-font style:NormalTextFont|face:Arial,size:12] "
              u"[--shortcut Ctrl+S] [--format текст] [--current-row-use Use|DontUse|Auto] "
              u"[--title-data-path Объект.Наименование] [--apply]");
    printLine(u"  v8tool form move-field-group-db <база> <справочник> <форма> "
              u"<поле> <группа|страница> [--apply]");
    printLine(u"  v8tool form move-field-in-group-db <база> <справочник> "
              u"<форма> <группа|страница> <поле> --up|--down [--apply]");
    printLine(u"  v8tool form move-field-out-group-db <база> <справочник> "
              u"<форма> <поле> [<группа|страница>] [--apply]");
    printLine(u"  v8tool form rename-group-db <база> <справочник> <форма> "
              u"<группа> <новое имя> [--title текст] [--apply]");
    printLine(u"  v8tool form remove-group-db <база> <справочник> <форма> "
              u"<группа> [--apply]");
    printLine(u"  v8tool form add-button-db <база> <владелец> <форма> <кнопка> "
              u"[--title текст] [--command команда] [--action обработчик] "
              u"[--group контейнер] [--apply]");
    printLine(u"  v8tool form add-decoration-db <база> <владелец> <форма> <надпись> "
              u"[--title текст] [--group группа] [--apply]");
    printLine(u"  v8tool form add-pages-db <база> <владелец> <форма> <страницы> "
              u"[--title текст] [--group группа] [--apply]");
    printLine(u"  v8tool form add-page-db <база> <владелец> <форма> <страницы> "
              u"<страница> [--title текст] [--apply]");
    printLine(u"  v8tool form remove-item-db <база> <владелец> <форма> <элемент> [--apply]");
    printLine(u"  v8tool form move-item-db <база> <владелец> <форма> <элемент> "
              u"--up|--down [--apply]");
    printLine(u"");
    printLine(u"  v8tool help                 эта справка");
}

int runCheck(const std::filesystem::path& path) {
    std::u16string readError;
    const std::u16string source = readSource(path, &readError);
    if (!readError.empty()) {
        printError(readError);
        return 1;
    }

    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    printDiagnostics(diagnostics);
    if (module == nullptr) {
        return 1;
    }
    printLine(u"Синтаксис корректен.");
    return 0;
}

int runLex(const std::filesystem::path& path) {
    std::u16string readError;
    const std::u16string source = readSource(path, &readError);
    if (!readError.empty()) {
        printError(readError);
        return 1;
    }

    v8::base::DiagnosticSink diagnostics;
    const std::vector<v8::bsl::Token> tokens = v8::bsl::tokenize(source, diagnostics);
    printDiagnostics(diagnostics);

    for (const v8::bsl::Token& token : tokens) {
        if (token.kind == v8::bsl::TokenKind::EndOfFile) {
            continue;
        }
        std::u16string line = u16Number(token.span.begin.line);
        line += u":";
        line += u16Number(token.span.begin.column);
        line += u"  ";
        line += v8::base::fromUtf8(v8::bsl::tokenKindName(token.kind));
        line += u"  ";
        line += token.text;
        printLine(line);
    }
    return diagnostics.hasErrors() ? 1 : 0;
}

int runModule(const std::filesystem::path& path) {
    std::u16string readError;
    const std::u16string source = readSource(path, &readError);
    if (!readError.empty()) {
        printError(readError);
        return 1;
    }

    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    printDiagnostics(diagnostics);
    if (module == nullptr) {
        return 1;
    }

    v8::bsl::Interpreter interpreter;
    interpreter.setOutput([](const std::u16string& message) { printLine(message); });

    const v8::bsl::RunResult result = interpreter.run(*module);
    if (!result.success) {
        printError(u"Ошибка: " + result.error);
        return 1;
    }
    return 0;
}

std::u16string u16Number(std::uint64_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

std::u16string padRight(std::u16string text, std::size_t width) {
    if (text.size() < width) {
        text.append(width - text.size(), u' ');
    }
    return text;
}

std::u16string humanSize(std::uint64_t bytes) {
    const std::uint64_t tenths = (bytes * 10 + 512 * 1024) / (1024 * 1024);
    return u16Number(tenths / 10) + u"." + u16Number(tenths % 10) + u" МБ";
}

std::u16string jsonEscape(std::u16string_view text) {
    std::u16string escaped;
    escaped.reserve(text.size() + 8);
    for (const char16_t ch : text) {
        switch (ch) {
        case u'"':
            escaped += u"\\\"";
            break;
        case u'\\':
            escaped += u"\\\\";
            break;
        case u'\n':
            escaped += u"\\n";
            break;
        case u'\r':
            escaped += u"\\r";
            break;
        case u'\t':
            escaped += u"\\t";
            break;
        default:
            if (ch < 0x20) {
                static constexpr char16_t kHex[] = u"0123456789abcdef";
                escaped += u"\\u00";
                escaped.push_back(kHex[(ch >> 4) & 0x0F]);
                escaped.push_back(kHex[ch & 0x0F]);
            } else {
                escaped.push_back(ch);
            }
            break;
        }
    }
    return escaped;
}

std::u16string jsonString(std::u16string_view text) {
    return u"\"" + jsonEscape(text) + u"\"";
}

std::u16string blobText(const v8::storage::Table& table, const v8::storage::Value& value,
                        bool withContent) {
    using v8::storage::ValueKind;
    if (!withContent || value.kind == ValueKind::Image) {
        return value.presentation();
    }
    std::vector<std::uint8_t> bytes;
    std::u16string error;
    if (!table.readBlob(value.blob, bytes, &error)) {
        return u"<ошибка: " + error + u">";
    }
    if (value.kind == ValueKind::Memo) {
        std::u16string text = v8::storage::decodeUtf16Le(bytes);
        while (!text.empty() && text.back() == u'\0') {
            text.pop_back();
        }
        return text;
    }
    return v8::base::fromUtf8(std::string(bytes.begin(), bytes.end()));
}

std::u16string jsonValue(const v8::storage::Table& table, const v8::storage::Value& value,
                         bool withBlobs) {
    using v8::storage::ValueKind;
    switch (value.kind) {
    case ValueKind::Null:
        return u"null";
    case ValueKind::Boolean:
        return value.boolean ? u"true" : u"false";
    case ValueKind::Number:
        return value.text;
    case ValueKind::Binary:
        return jsonString(v8::storage::toHexLower(value.bytes));
    case ValueKind::Memo:
    case ValueKind::Text:
    case ValueKind::Image:
        return jsonString(blobText(table, value, withBlobs));
    case ValueKind::DateTime:
    case ValueKind::Version:
    case ValueKind::Guid:
    case ValueKind::String:
        return jsonString(value.text);
    }
    return u"null";
}

struct DumpOptions {
    std::uint64_t limit = 100;
    std::uint64_t offset = 0;
    bool showDeleted = false;
    bool json = false;
    bool blobs = false;
};

bool parseCount(const std::string& text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t result = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        result = result * 10 + static_cast<std::uint64_t>(ch - '0');
    }
    value = result;
    return true;
}

bool parseDumpOptions(const std::vector<std::string>& args, std::size_t start, DumpOptions& options,
                      std::u16string& error) {
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& arg = args[i];
        auto valueOf = [&](const char* name, std::uint64_t& target) -> bool {
            const std::string prefix = std::string(name) + "=";
            if (arg.rfind(prefix, 0) == 0) {
                return parseCount(arg.substr(prefix.size()), target);
            }
            if (arg == name) {
                if (i + 1 >= args.size()) {
                    return false;
                }
                return parseCount(args[++i], target);
            }
            return false;
        };

        if (arg == "--all") {
            options.showDeleted = true;
        } else if (arg == "--json") {
            options.json = true;
        } else if (arg == "--blobs") {
            options.blobs = true;
        } else if (arg.rfind("--limit", 0) == 0) {
            if (!valueOf("--limit", options.limit)) {
                error = u"Неверное значение параметра --limit";
                return false;
            }
        } else if (arg.rfind("--offset", 0) == 0) {
            if (!valueOf("--offset", options.offset)) {
                error = u"Неверное значение параметра --offset";
                return false;
            }
        } else {
            error = u"Неизвестный параметр: " + v8::base::fromUtf8(arg);
            return false;
        }
    }
    return true;
}

int runOneCdInfo(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::DatabaseInfo& info = database->info();
    printLine(u"Файл:      " + path.u16string());
    printLine(u"Версия:    " + info.versionText + u" (формат " +
              v8::storage::databaseFormatName(info.format) + u")");
    printLine(u"Страницы:  " + u16Number(info.pageSize) + u" Б, " + u16Number(info.pageCount) +
              u" шт, " + humanSize(info.fileSize));
    printLine(u"Язык:      " + info.locale);
    printLine(u"Таблиц:    " + u16Number(info.tableCount));
    if (info.format == v8::storage::DatabaseFormat::Version8_3_8) {
        const std::shared_ptr<v8::storage::PageFile> pageFile =
            v8::storage::PageFile::open(path, &error);
        if (pageFile != nullptr) {
            pageFile->setPageSize(info.pageSize);
            v8::storage::FreePageList freePages;
            if (v8::storage::readFreePageList(pageFile, freePages, &error)) {
                printLine(u"Свободно:  " + u16Number(freePages.count) + u" страниц");
            } else {
                printError(u"Список свободных страниц: " + error);
            }
        }
    }
    for (const std::u16string& warning : info.warnings) {
        printError(warning);
    }
    if (const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE")) {
        std::uint64_t live = 0;
        for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
            v8::storage::Record row;
            if (staged->readRecord(record, row, nullptr) && !row.deleted) {
                ++live;
            }
        }
        if (live != 0) {
            printLine(u"Конфиг.:   есть неприменённая (CONFIGSAVE, файлов " + u16Number(live) +
                      u") — примените её платформой");
        }
    }
    return 0;
}

int runOneCdTables(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    printLine(padRight(u"Имя", 34) + padRight(u"Полей", 7) + padRight(u"Записей", 9) +
              padRight(u"Запись", 8) + u"Тип");
    for (const auto& table : database->tables()) {
        std::u16string line = padRight(table->name(), 34);
        line += padRight(u16Number(table->fields().size()), 7);
        line += padRight(u16Number(table->recordCount()), 9);
        line += padRight(u16Number(table->recordLength()), 8);
        line += table->isSystem() ? u"системная" : u"прикладная";
        printLine(line);
    }
    for (const std::u16string& warning : database->info().warnings) {
        printError(warning);
    }
    return 0;
}

int runOneCdDump(const std::filesystem::path& path, const std::string& tableNameUtf8,
                 const DumpOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table = database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    const std::vector<v8::storage::Field>& fields = table->fields();
    const std::uint64_t total = table->recordCount();

    std::vector<std::u16string> rows;
    std::uint64_t matched = 0;
    for (std::uint64_t index = 0; index < total && rows.size() < options.limit; ++index) {
        v8::storage::Record record;
        if (!table->readRecord(static_cast<std::uint32_t>(index), record, &error)) {
            printError(error);
            return 1;
        }
        if (record.deleted && !options.showDeleted) {
            continue;
        }
        if (matched < options.offset) {
            ++matched;
            continue;
        }
        ++matched;
        if (options.json) {
            std::u16string object = u"{";
            for (std::size_t i = 0; i < fields.size(); ++i) {
                if (i != 0) {
                    object += u",";
                }
                object += jsonString(fields[i].name);
                object += u":";
                object += jsonValue(*table, record.values[i], options.blobs);
            }
            object += u"}";
            rows.push_back(std::move(object));
            continue;
        }
        std::u16string line;
        if (options.showDeleted) {
            line += record.deleted ? u"del\t" : u"    \t";
        }
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (i != 0) {
                line += u"\t";
            }
            const v8::storage::Value& value = record.values[i];
            const bool blobField = value.kind == v8::storage::ValueKind::Memo ||
                                   value.kind == v8::storage::ValueKind::Text ||
                                   value.kind == v8::storage::ValueKind::Image;
            line += blobField ? blobText(*table, value, options.blobs) : value.presentation();
        }
        rows.push_back(std::move(line));
    }

    if (options.json) {
        printLine(u"[");
        for (std::size_t i = 0; i < rows.size(); ++i) {
            printLine((i == 0 ? u"  " : u" ,") + rows[i]);
        }
        printLine(u"]");
        return 0;
    }

    std::u16string header;
    if (options.showDeleted) {
        header += u"del\t";
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) {
            header += u"\t";
        }
        header += fields[i].name;
    }
    printLine(header);
    for (const std::u16string& row : rows) {
        printLine(row);
    }
    return 0;
}

int runOneCdFields(const std::filesystem::path& path, const std::string& tableNameUtf8) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table = database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    printLine(u"Таблица: " + table->name() + u", записей " + u16Number(table->recordCount()) +
              u", длина записи " + u16Number(table->recordLength()));
    printLine(padRight(u"Имя", 24) + padRight(u"Тип", 5) + padRight(u"Длина", 7) +
              padRight(u"Точность", 9) + padRight(u"Смещение", 9) + padRight(u"Размер", 7) +
              padRight(u"NULL", 6) + u"GUID");
    for (const v8::storage::Field& field : table->fields()) {
        printLine(padRight(field.name, 24) + padRight(v8::storage::fieldTypeCode(field.type), 5) +
                  padRight(u16Number(field.length), 7) + padRight(u16Number(field.precision), 9) +
                  padRight(u16Number(field.offset), 9) + padRight(u16Number(field.size), 7) +
                  padRight(field.nullable ? u"да" : u"нет", 6) + (field.guid ? u"да" : u"нет"));
    }
    return 0;
}

/// Prints the stored descriptor of one table or of every table: the writer
/// derives new tables from existing descriptors, and the `Files` node is the
/// only place where the physical objects of a table are listed.
int runOneCdDesc(const std::filesystem::path& path, const std::string& tableNameUtf8) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const std::u16string wanted = v8::base::fromUtf8(tableNameUtf8);
    std::size_t shown = 0;
    for (const auto& table : database->tables()) {
        if (!wanted.empty() && !v8::base::equalsIgnoreCase(table->name(), wanted)) {
            continue;
        }
        ++shown;
        printLine(u"=== " + table->name() + u" (записи " +
                  u16Number(static_cast<std::uint64_t>(table->files().data)) + u", blob " +
                  u16Number(static_cast<std::uint64_t>(table->files().blob)) + u", индексы " +
                  u16Number(static_cast<std::uint64_t>(table->files().index)) + u", длина " +
                  u16Number(static_cast<std::uint64_t>(table->descriptor().size())) + u")");
        printLine(table->descriptor());
    }
    if (shown == 0) {
        printError(u"Таблица не найдена: " + wanted);
        return 1;
    }
    return 0;
}

std::filesystem::path pathFromU16(std::u16string_view text) {
#if defined(_WIN32)
    return std::filesystem::path(std::wstring(text.begin(), text.end()));
#else
    return std::filesystem::path(v8::base::toUtf8(text));
#endif
}

/// Keeps extracted file names inside the target directory and valid on
/// Windows: element names are normally GUIDs, but a damaged file may contain
/// anything.
std::u16string sanitizeFileName(std::u16string_view name) {
    std::u16string result;
    result.reserve(name.size());
    for (const char16_t ch : name) {
        const bool invalid = ch < 0x20 || ch == u'<' || ch == u'>' || ch == u':' || ch == u'"' ||
                             ch == u'/' || ch == u'\\' || ch == u'|' || ch == u'?' || ch == u'*';
        result.push_back(invalid ? u'_' : ch);
    }
    while (!result.empty() && (result.back() == u'.' || result.back() == u' ')) {
        result.pop_back();
    }
    if (result.empty() || result == u"." || result == u"..") {
        result = u"_";
    }
    return result;
}

bool writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes,
                std::u16string* error) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        *error = u"Не удалось создать файл: " + path.u16string();
        return false;
    }
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        *error = u"Не удалось записать файл: " + path.u16string();
        return false;
    }
    return true;
}

std::filesystem::path uniqueTargetPath(const std::filesystem::path& dir, std::u16string_view name) {
    const std::u16string base = sanitizeFileName(name);
    std::filesystem::path target = dir / pathFromU16(base);
    if (!std::filesystem::exists(target)) {
        return target;
    }
    for (int suffix = 1; suffix < 1000; ++suffix) {
        const std::u16string candidate =
            base + u" (" + u16Number(static_cast<std::uint64_t>(suffix)) + u")";
        target = dir / pathFromU16(candidate);
        if (!std::filesystem::exists(target)) {
            return target;
        }
    }
    return dir / pathFromU16(base);
}

std::u16string payloadKind(std::span<const std::uint8_t> payload) {
    if (payload.empty()) {
        return u"пусто";
    }
    v8::storage::ContainerFormat format = v8::storage::ContainerFormat::Unknown;
    if (v8::storage::Container::looksLikeContainer(payload, &format)) {
        return format == v8::storage::ContainerFormat::Format16 ? u"контейнер 1.6"
                                                                : u"контейнер 1.5";
    }
    if (payload.size() >= 6 && std::equal(payload.begin(), payload.begin() + 6, "MOXCEL")) {
        return u"MOXCEL";
    }
    if (payload.size() >= 3 && payload[0] == 0xEF && payload[1] == 0xBB && payload[2] == 0xBF) {
        return u"текст UTF-8";
    }
    return u"двоичные данные";
}

int runCfInfo(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &error);
    if (container == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::ContainerInfo& info = container->info();
    printLine(u"Файл:      " + path.u16string());
    printLine(u"Формат:    " + v8::storage::containerFormatName(info.format));
    printLine(u"База:      " + u16Number(info.base_offset));
    printLine(u"Страница:  " + u16Number(info.page_size) + u" Б");
    printLine(u"Ревизия:   " + u16Number(info.revision));
    printLine(u"Элементов: " + u16Number(static_cast<std::uint64_t>(info.element_count)));
    printLine(u"Размер:    " + humanSize(info.file_size));
    return 0;
}

int runCfList(const std::filesystem::path& path, std::uint64_t limit) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &error);
    if (container == nullptr) {
        printError(error);
        return 1;
    }
    printLine(padRight(u"№", 5) + padRight(u"Имя", 40) + padRight(u"Данные", 10) + u"Заголовок");
    std::uint64_t shown = 0;
    for (const v8::storage::ContainerElement& element : container->elements()) {
        if (shown++ >= limit) {
            break;
        }
        const std::u16string size = element.has_data ? u16Number(element.data_size) : u"-";
        printLine(padRight(u16Number(shown - 1), 5) + padRight(element.name, 40) +
                  padRight(size, 10) + u16Number(element.header_size));
    }
    if (static_cast<std::uint64_t>(container->elements().size()) > limit) {
        printLine(u"... всего элементов: " +
                  u16Number(static_cast<std::uint64_t>(container->elements().size())));
    }
    return 0;
}

int runCfExtract(const std::filesystem::path& path, const std::filesystem::path& dir,
                 const std::string& nameUtf8) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &error);
    if (container == nullptr) {
        printError(error);
        return 1;
    }

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec && !std::filesystem::is_directory(dir)) {
        printError(u"Не удалось создать каталог: " + dir.u16string());
        return 1;
    }

    std::vector<const v8::storage::ContainerElement*> selected;
    if (nameUtf8.empty()) {
        for (const v8::storage::ContainerElement& element : container->elements()) {
            if (element.has_data) {
                selected.push_back(&element);
            }
        }
    } else {
        const std::u16string name = v8::base::fromUtf8(nameUtf8);
        const v8::storage::ContainerElement* element = container->find(name);
        if (element == nullptr) {
            printError(u"Элемент не найден: " + name);
            return 1;
        }
        selected.push_back(element);
    }

    std::uint64_t written = 0;
    std::uint64_t total = 0;
    for (const v8::storage::ContainerElement* element : selected) {
        std::vector<std::uint8_t> payload;
        if (!container->readPayload(*element, payload, nullptr, &error)) {
            printError(element->name + u": " + error);
            continue;
        }
        const std::filesystem::path target = uniqueTargetPath(dir, element->name);
        if (!writeBytes(target, payload, &error)) {
            printError(error);
            continue;
        }
        ++written;
        total += payload.size();
        printLine(element->name + u" -> " + target.u16string() + u" (" +
                  u16Number(static_cast<std::uint64_t>(payload.size())) + u" Б)");
    }
    printLine(u"Извлечено: " + u16Number(written) + u", байт: " + u16Number(total));
    return 0;
}

std::u16string entryLine(const v8::metadata::cf::Entry& entry) {
    std::u16string line = entry.displayName();
    if (!entry.synonym.empty() && entry.synonym != entry.name) {
        line += u" \"" + entry.synonym + u"\"";
    }
    if (!entry.typeText.empty()) {
        line += u" — " + entry.typeText;
    }
    if (entry.fillChecking == 1) {
        line += u" [проверка заполнения: ошибка]";
    } else if (entry.fillChecking == 2) {
        line += u" [проверка заполнения: предупреждение]";
    }
    return line;
}

void printEntries(const std::vector<v8::metadata::cf::Entry>& entries, std::u16string_view prefix,
                  std::uint64_t limit) {
    std::uint64_t shown = 0;
    for (const v8::metadata::cf::Entry& entry : entries) {
        if (limit != 0 && shown >= limit) {
            printLine(std::u16string(prefix) + u"... всего: " +
                      u16Number(static_cast<std::uint64_t>(entries.size())));
            break;
        }
        ++shown;
        printLine(std::u16string(prefix) + entryLine(entry));
        for (const v8::metadata::cf::Entry& child : entry.children) {
            printLine(std::u16string(prefix) + u"    " + entryLine(child));
        }
    }
}

int runCfConfig(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    printLine(u"Файл:       " + path.u16string());
    printLine(u"Вид:        " + configuration.kindTitle);
    printLine(u"Формат:     " + configuration.formatLabel);
    printLine(u"Имя:        " + configuration.displayName());
    if (!configuration.synonym.empty()) {
        printLine(u"Синоним:    " + configuration.synonym);
    }
    if (!configuration.comment.empty()) {
        printLine(u"Комментарий: " + configuration.comment);
    }
    if (!configuration.version.empty()) {
        printLine(u"Версия:     " + configuration.version);
    }
    printLine(u"GUID:       " + configuration.configGuid);
    printLine(u"Размер:     " + humanSize(configuration.fileSize));
    printLine(u"Объектов:   " + u16Number(static_cast<std::uint64_t>(configuration.objectCount())));

    if (!configuration.categories.empty()) {
        printLine(u"");
        printLine(u"Категории:");
        for (const v8::metadata::cf::Category& category : configuration.categories) {
            printLine(u"  " + padRight(category.title, 32) +
                      u16Number(static_cast<std::uint64_t>(category.objects.size())));
        }
    }
    for (const std::u16string& warning : configuration.warnings) {
        printError(warning);
    }
    return 0;
}

int runCfTree(const std::filesystem::path& path, std::uint64_t depth, std::uint64_t limit,
              const std::string& categoryFilter) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    const std::u16string filter = v8::base::fromUtf8(categoryFilter);
    std::u16string title = configuration.displayName();
    if (!configuration.version.empty()) {
        title += u" (" + configuration.version + u")";
    }
    printLine(u"Конфигурация: " + title);

    std::uint64_t objectsShown = 0;
    for (v8::metadata::cf::Category& category : configuration.categories) {
        if (!filter.empty() && !v8::base::equalsIgnoreCase(category.title, filter) &&
            !v8::base::equalsIgnoreCase(category.guid, filter)) {
            continue;
        }
        printLine(u"");
        printLine(category.title + u" (" +
                  u16Number(static_cast<std::uint64_t>(category.objects.size())) + u")");

        std::uint64_t shown = 0;
        for (v8::metadata::cf::Object& object : category.objects) {
            if (limit != 0 && shown >= limit) {
                printLine(u"  ... всего: " +
                          u16Number(static_cast<std::uint64_t>(category.objects.size())));
                break;
            }
            ++shown;
            ++objectsShown;

            std::u16string line = u"  " + object.displayName();
            if (!object.synonym.empty() && object.synonym != object.name) {
                line += u" \"" + object.synonym + u"\"";
            }
            if (!object.elementFound) {
                line += u" [нет элемента в контейнере]";
            }
            printLine(line);

            if (depth < 2) {
                continue;
            }
            if (!reader->loadSections(object)) {
                printLine(u"    [не удалось прочитать состав]");
                continue;
            }
            for (const v8::metadata::cf::Section& section : object.sections) {
                if (section.isEmpty()) {
                    continue;
                }
                printLine(u"    " + section.title + u" (" +
                          u16Number(static_cast<std::uint64_t>(section.entries.size())) + u")");
                if (depth >= 3) {
                    printEntries(section.entries, u"      ", limit);
                }
            }
        }
    }
    printLine(u"");
    printLine(u"Показано объектов: " + u16Number(objectsShown));
    for (const std::u16string& warning : configuration.warnings) {
        printError(warning);
    }
    return 0;
}

/// Finds an object by name, synonym, display name or GUID — the same lookup the
/// `cf object` command uses.
v8::metadata::cf::Object* findCfObject(v8::metadata::cf::Configuration& configuration,
                                       const std::string& query) {
    const std::u16string name = v8::base::fromUtf8(query);
    const std::u16string guid = v8::metadata::cf::normalizeGuidText(name);
    if (!guid.empty()) {
        if (v8::metadata::cf::Object* object = configuration.object(guid)) {
            return object;
        }
    }
    for (v8::metadata::cf::Category& category : configuration.categories) {
        for (v8::metadata::cf::Object& candidate : category.objects) {
            if (v8::base::equalsIgnoreCase(candidate.name, name) ||
                v8::base::equalsIgnoreCase(candidate.synonym, name) ||
                v8::base::equalsIgnoreCase(candidate.displayName(), name)) {
                return &candidate;
            }
        }
    }
    return nullptr;
}

int runCfObject(const std::filesystem::path& path, const std::string& query) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    const std::u16string name = v8::base::fromUtf8(query);
    v8::metadata::cf::Object* object = nullptr;
    const std::u16string guid = v8::metadata::cf::normalizeGuidText(name);
    if (!guid.empty()) {
        object = configuration.object(guid);
    }
    if (object == nullptr) {
        for (v8::metadata::cf::Category& category : configuration.categories) {
            for (v8::metadata::cf::Object& candidate : category.objects) {
                if (v8::base::equalsIgnoreCase(candidate.name, name) ||
                    v8::base::equalsIgnoreCase(candidate.synonym, name) ||
                    v8::base::equalsIgnoreCase(candidate.displayName(), name)) {
                    object = &candidate;
                    break;
                }
            }
            if (object != nullptr) {
                break;
            }
        }
    }
    if (object == nullptr) {
        printError(u"Объект не найден: " + name);
        return 1;
    }

    printLine(u"Объект:     " + object->displayName());
    printLine(u"Вид:        " + object->typeTitle);
    printLine(u"Категория:  " + object->categoryTitle);
    printLine(u"GUID:       " + object->guid);
    if (!object->synonym.empty()) {
        printLine(u"Синоним:    " + object->synonym);
    }
    if (!object->comment.empty()) {
        printLine(u"Комментарий: " + object->comment);
    }
    if (!object->typeText.empty()) {
        printLine(u"Тип:        " + object->typeText);
    }
    printLine(u"Элемент:    " +
              (object->elementFound ? object->elementName : std::u16string(u"не найден")));

    if (!reader->loadSections(*object)) {
        printError(u"Не удалось прочитать состав объекта.");
        return 1;
    }
    printLine(u"");
    printLine(u"Состав:");
    for (const v8::metadata::cf::Section& section : object->sections) {
        printLine(u"  " + section.title + u" (" +
                  u16Number(static_cast<std::uint64_t>(section.entries.size())) + u")");
        printEntries(section.entries, u"    ", 0);
    }
    return 0;
}

int runCfModules(const std::filesystem::path& path, const std::string& objectQuery,
                 const std::string& categoryQuery, std::uint64_t limit) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();

    // Модули объекта: тот же набор пунктов, что конфигуратор 1С показывает по
    // правой кнопке на объекте.  Номера элементов зависят от вида объекта,
    // поэтому печатаем их явно — так разметку источника видно без GUI.
    if (!objectQuery.empty()) {
        v8::metadata::cf::Object* object = findCfObject(configuration, objectQuery);
        if (object == nullptr) {
            printError(u"Объект не найден: " + v8::base::fromUtf8(objectQuery));
            return 1;
        }
        printLine(u"Объект:     " + object->displayName());
        printLine(u"Вид:        " + object->typeTitle);
        printLine(u"Категория:  " + object->categoryTitle);
        printLine(u"GUID:       " + object->guid);
        const std::vector<v8::metadata::cf::ObjectModule> modules = reader->objectModules(*object);
        if (modules.empty()) {
            printLine(u"");
            printLine(u"У объектов этого вида модулей нет.");
            return 0;
        }
        std::uint64_t present = 0;
        for (const v8::metadata::cf::ObjectModule& module : modules) {
            if (module.present) {
                ++present;
            }
            printLine(u"");
            printLine(u"=== " + module.title + u" ===");
            if (!module.present) {
                printLine(u"  (в файле нет: " + module.elementName + u")");
                continue;
            }
            printLine(u"  Элемент: " + module.elementName + u", символов: " +
                      u16Number(static_cast<std::uint64_t>(module.text.size())));
            if (!module.text.empty()) {
                printLine(module.text);
            }
        }
        printLine(u"");
        printLine(u"Модулей в файле: " + u16Number(present) + u" из " +
                  u16Number(static_cast<std::uint64_t>(modules.size())));
        return 0;
    }

    // Обзор по категории: у каждого объекта перечислены его модули с числом
    // символов, что позволяет проверить разметку на большой базе.
    if (!categoryQuery.empty()) {
        const std::u16string query = v8::base::fromUtf8(categoryQuery);
        const v8::metadata::cf::Category* category = nullptr;
        for (const v8::metadata::cf::Category& candidate : configuration.categories) {
            if (v8::base::equalsIgnoreCase(candidate.title, query) ||
                v8::base::equalsIgnoreCase(candidate.guid, query)) {
                category = &candidate;
                break;
            }
        }
        if (category == nullptr) {
            printError(u"Категория не найдена: " + query);
            return 1;
        }
        printLine(u"Категория: " + category->title + u" (" +
                  u16Number(static_cast<std::uint64_t>(category->objects.size())) + u")");
        std::uint64_t shown = 0;
        std::uint64_t withModules = 0;
        for (const v8::metadata::cf::Object& object : category->objects) {
            const std::vector<v8::metadata::cf::ObjectModule> modules =
                reader->objectModules(object);
            if (modules.empty()) {
                break;
            }
            if (limit != 0 && shown >= limit) {
                printLine(u"  ... всего: " +
                          u16Number(static_cast<std::uint64_t>(category->objects.size())));
                break;
            }
            ++shown;
            std::u16string line = u"  " + object.displayName() + u":";
            bool anyPresent = false;
            for (const v8::metadata::cf::ObjectModule& module : modules) {
                line += u" " + module.title + u" = ";
                if (!module.present) {
                    line += u"нет";
                    continue;
                }
                anyPresent = true;
                line += u16Number(static_cast<std::uint64_t>(module.text.size())) + u" симв.";
            }
            if (anyPresent) {
                ++withModules;
            }
            printLine(line);
        }
        printLine(u"");
        printLine(u"Объектов с модулями в файле: " + u16Number(withModules) + u" из " +
                  u16Number(shown));
        return 0;
    }

    printLine(u"Файл: " + path.u16string());
    printLine(u"Имя:  " + configuration.displayName());

    const std::vector<v8::metadata::cf::RootModule> modules = reader->rootModules();
    std::uint64_t present = 0;
    for (const v8::metadata::cf::RootModule& module : modules) {
        if (module.present) {
            ++present;
        }
        printLine(u"");
        printLine(u"=== " + module.title + u" ===");
        if (!module.present) {
            printLine(u"  (в файле нет)");
            continue;
        }
        printLine(u"  Элемент: " + module.elementName + u", символов: " +
                  u16Number(static_cast<std::uint64_t>(module.text.size())));
        if (!module.text.empty()) {
            printLine(module.text);
        }
    }
    printLine(u"");
    printLine(u"Модулей в файле: " + u16Number(present) + u" из " +
              u16Number(static_cast<std::uint64_t>(modules.size())));
    return 0;
}

const v8::metadata::cf::Entry* findCompositionEntry(const v8::metadata::cf::Object& object,
                                                   v8::metadata::cf::SectionKind kind,
                                                   const std::u16string& query) {
    const v8::metadata::cf::Section* section = object.section(kind);
    if (section == nullptr) {
        return nullptr;
    }
    const std::u16string guid = v8::metadata::cf::normalizeGuidText(query);
    for (const v8::metadata::cf::Entry& entry : section->entries) {
        if (!guid.empty() && entry.guid == guid) {
            return &entry;
        }
        if (v8::base::equalsIgnoreCase(entry.name, query) ||
            v8::base::equalsIgnoreCase(entry.synonym, query) ||
            v8::base::equalsIgnoreCase(entry.displayName(), query)) {
            return &entry;
        }
    }
    return nullptr;
}

std::u16string formItemKindTitle(const v8::form::Item& item) {
    return v8::form::itemKindTitle(item);
}

std::uint64_t countFormItems(const std::vector<v8::form::Item>& items) {
    std::uint64_t count = 0;
    for (const v8::form::Item& item : items) {
        count += 1 + countFormItems(item.children);
    }
    return count;
}

void printFormItems(const std::vector<v8::form::Item>& items, int depth) {
    const std::u16string indent(static_cast<std::size_t>(depth * 2), u' ');
    for (const v8::form::Item& item : items) {
        std::u16string line = indent + u"[" + formItemKindTitle(item) + u"] ";
        line += item.name.empty() ? std::u16string(u"(без имени)") : item.name;
        line += u" · код " + u16Number(static_cast<std::uint64_t>(item.typeCode));
        if (item.fieldKindCode > 0) {
            line += u" · вид поля " + u16Number(static_cast<std::uint64_t>(item.fieldKindCode));
        }
        if (!item.title.empty() && item.title != item.name) {
            line += u" \"" + item.title + u"\"";
        }
        if (!item.synonym.empty() && item.synonym != item.title) {
            line += u" · синоним \"" + item.synonym + u"\"";
        }
        // Путь к данным: у двоичной формы это номера реквизита формы/колонки.
        if (!item.dataPath.empty()) {
            line += u" → " + item.dataPath;
        } else if (item.attributeId >= 0) {
            line += u" → #" + u16Number(static_cast<std::uint32_t>(item.attributeId));
            if (item.columnId >= 0) {
                line += u"." + u16Number(static_cast<std::uint32_t>(item.columnId));
            }
        }
        if (item.groupKind >= 0) {
            line += u" · вид группы " + u16Number(static_cast<std::uint64_t>(item.groupKind));
        }
        // Источник команд группы кнопок и представление закладок — замер
        // ADR-0190 и ADR-0189: по ним видно, какие команды выводит панель.
        if (!item.commandSource.empty()) {
            line += u" · источник команд " + item.commandSource;
        }
        if (item.pagesRepresentation >= 0) {
            line += u" · закладки ";
            line += item.pagesRepresentation == 1 ? u"TabsOnTop"
                    : item.pagesRepresentation == 2 ? u"TabsOnBottom"
                                                    : u"None";
        }
        if (item.buttonGroupRepresentation >= 0) {
            line += u" · кнопки ";
            line += item.buttonGroupRepresentation == 2 ? u"Compact" : u"Auto";
        }
        if (item.hasBehavior) {
            if (item.behavior == v8::form::GroupBehavior::PopUp) {
                line += u" · всплывающая";
            } else if (item.behavior == v8::form::GroupBehavior::Collapsible) {
                line += u" · раскрываемая";
            }
        }
        if (!item.visible) {
            line += u" · скрыт";
        }
        if (item.widthUnits > 0 || item.heightUnits > 0) {
            line += u" · " + (item.widthUnits > 0
                                  ? u16Number(static_cast<std::uint32_t>(item.widthUnits))
                                  : std::u16string(u"?"));
            line += u"×" + (item.heightUnits > 0
                                ? u16Number(static_cast<std::uint32_t>(item.heightUnits))
                                : std::u16string(u"?"));
        }
        if (!item.backColor.empty()) {
            line += u" · фон " + item.backColor;
        }
        if (!item.textColor.empty()) {
            line += u" · цвет " + item.textColor;
        }
        // Картинка элемента: стандартная пиктограмма платформы или общая
        // картинка конфигурации; представление уточняет, рисуется ли кнопка
        // пиктограммой, подписью или тем и другим (ADR-0135).
        if (!item.picture.empty()) {
            line += u" · картинка " + item.picture;
            if (!item.buttonRepresentation.empty()) {
                line += u" (" + item.buttonRepresentation + u")";
            }
        }
        if (item.font.defined) {
            line += u" · шрифт ";
            if (!item.font.styleRef.empty()) {
                line += item.font.styleRef;
            } else if (!item.font.faceName.empty()) {
                line += item.font.faceName;
            } else {
                line += u"по умолчанию";
            }
            if (item.font.heightTenths > 0) {
                line += u" " + u16Number(static_cast<std::uint64_t>(item.font.heightTenths)) +
                        u"/10 pt";
            }
            if (item.font.bold) {
                line += u" полужирный";
            }
            if (item.font.italic) {
                line += u" курсив";
            }
            if (item.font.underline) {
                line += u" подчёркнутый";
            }
        }
        if (item.groupHorizontalAlign >= 0) {
            line += u" · выравнивание " +
                    u16Number(static_cast<std::uint32_t>(item.groupHorizontalAlign));
        }
        // Выравнивание значения поля (`HorizontalAlign`): суммы в 1С прижаты
        // вправо, подписи и красное «Отклонено» — влево (ADR-0138).
        if (item.type == v8::form::ItemType::Field && item.horizontalAlign >= 0) {
            line += item.horizontalAlign == 0   ? u" · значение влево"
                    : item.horizontalAlign == 1 ? u" · значение по центру"
                                                : u" · значение вправо";
        }
        // Обработчики событий элемента (`<Events>`, замер ADR-0191): по ним
        // видно, какие процедуры модуля формы вызывать.
        if (!item.events.empty()) {
            line += u" · события ";
            std::u16string list;
            for (const v8::form::EventBinding& event : item.events) {
                if (!list.empty()) {
                    list += u", ";
                }
                list += event.name + u"=" + event.handler;
            }
            line += list;
        }
        printLine(line);
        printFormItems(item.children, depth + 1);
    }
}

/// Ищет узел двоичной сериализации элемента формы по его имени.  Узел
/// элемента — список, начинающийся с целого кода класса и содержащий имя
/// отдельным скаляром; так же устроены и вложенные колонки таблицы.
const v8::metadata::cf::TextNode* findRawItemNode(const v8::metadata::cf::TextNode& node,
                                                  std::u16string_view name) {
    if (node.isList() && !node.children.empty()) {
        const v8::metadata::cf::TextNode* code = node.child(0);
        if (code != nullptr && code->isInteger()) {
            for (const v8::metadata::cf::TextNode& child : node.children) {
                if (!child.isList() && child.value == name) {
                    return &node;
                }
            }
        }
        for (const v8::metadata::cf::TextNode& child : node.children) {
            if (const v8::metadata::cf::TextNode* found = findRawItemNode(child, name);
                found != nullptr) {
                return found;
            }
        }
    }
    return nullptr;
}

/// Любой узел, где имя встречается скаляром: реквизиты формы и колонки
/// таблиц значений записаны не как элементы (без кода класса в первом поле).
const v8::metadata::cf::TextNode* findRawNodeByName(const v8::metadata::cf::TextNode& node,
                                                    std::u16string_view name) {
    if (!node.isList()) {
        return nullptr;
    }
    for (const v8::metadata::cf::TextNode& child : node.children) {
        if (!child.isList() && child.value == name) {
            return &node;
        }
    }
    for (const v8::metadata::cf::TextNode& child : node.children) {
        if (const v8::metadata::cf::TextNode* found = findRawNodeByName(child, name);
            found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// Печатает узел с индексами полей: `{20}.27` — двадцать первое поле узла
/// макета.  Понадобится, пока не все свойства двоичной формы прочитаны
/// (поведение группы, ширина и подпись колонки таблицы).
void printRawNodes(const v8::metadata::cf::TextNode& node, const std::u16string& prefix,
                   int depth) {
    if (depth > 40) {
        return;
    }
    if (!node.isList()) {
        std::u16string line = prefix + u" = ";
        line += node.isString() ? u"\"" + node.value + u"\"" : node.value;
        printLine(line);
        return;
    }
    printLine(prefix + u" {" + u16Number(static_cast<std::uint32_t>(node.children.size())) +
              u"}");
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        printRawNodes(node.children[i], prefix + u"." + u16Number(static_cast<std::uint32_t>(i)),
                      depth + 1);
    }
}

int runCfForm(const std::filesystem::path& path, const std::string& objectQuery,
              const std::string& formQuery, const std::string& rawQuery,
              const std::string& attrQuery) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::cf::Configuration& configuration = reader->configuration();
    v8::metadata::cf::Object* object = findCfObject(configuration, objectQuery);
    if (object == nullptr) {
        printError(u"Объект не найден: " + v8::base::fromUtf8(objectQuery));
        return 1;
    }
    if (!reader->loadSections(*object)) {
        printError(u"Не удалось прочитать состав объекта.");
        return 1;
    }
    const v8::metadata::cf::Section* forms =
        object->section(v8::metadata::cf::SectionKind::Forms);
    if (forms == nullptr || forms->isEmpty()) {
        printError(u"У объекта нет форм: " + object->displayName());
        return 1;
    }

    if (formQuery.empty()) {
        printLine(u"Объект: " + object->displayName());
        printLine(u"Формы (" + u16Number(static_cast<std::uint64_t>(forms->entries.size())) +
                  u"):");
        for (const v8::metadata::cf::Entry& entry : forms->entries) {
            std::u16string line = u"  " + entry.displayName();
            if (!entry.guid.empty()) {
                line += u" [" + entry.guid + u"]";
            }
            printLine(line);
        }
        return 0;
    }

    const std::u16string query = v8::base::fromUtf8(formQuery);
    const v8::metadata::cf::Entry* entry =
        findCompositionEntry(*object, v8::metadata::cf::SectionKind::Forms, query);
    if (entry == nullptr) {
        printError(u"Форма не найдена: " + query);
        return 1;
    }
    if (entry->guid.empty()) {
        printError(u"У формы нет GUID: " + entry->displayName());
        return 1;
    }

    const std::u16string elementName = v8::metadata::cf::referencePayloadName(entry->guid);
    std::vector<std::uint8_t> payload;
    if (!reader->readElementPayload(elementName, &payload, &error)) {
        printError(u"Не удалось прочитать " + elementName + u": " + error);
        return 1;
    }
    if (!rawQuery.empty() || !attrQuery.empty()) {
        const std::u16string wanted =
            v8::base::fromUtf8(attrQuery.empty() ? rawQuery : attrQuery);
        const std::optional<std::u16string> text = v8::metadata::cf::decodeText(payload);
        v8::metadata::cf::TextNode root;
        if (!text.has_value() || !v8::metadata::cf::parseText(*text, root)) {
            printError(u"Сериализация формы не разобрана");
            return 1;
        }
        if (wanted == u"ALL") {
            // Вся сериализация формы: для разбора недокументированных записей
            // (командная панель, стандартные команды) полезно видеть узлы
            // рядом, а не только один элемент.
            printRawNodes(root, u"", 0);
            return 0;
        }
        const v8::metadata::cf::TextNode* node = nullptr;
        if (!attrQuery.empty()) {
            // Реквизиты формы — третий узел корня; у реквизита-таблицы
            // значений здесь же лежат колонки.
            const v8::metadata::cf::TextNode* attributes = root.child(3);
            if (attributes != nullptr) {
                node = findRawNodeByName(*attributes, wanted);
            }
        } else {
            node = findRawItemNode(root, wanted);
            if (node == nullptr) {
                node = findRawNodeByName(root, wanted);
            }
        }
        if (node == nullptr) {
            printError(u"Элемент не найден: " + wanted);
            return 1;
        }
        printLine(u"Элемент «" + wanted + u"», узел сериализации:");
        printRawNodes(*node, u"", 0);
        return 0;
    }
    v8::form::Form form;
    if (!v8::form::parseForm(payload, &form, &error)) {
        printError(u"Форма «" + entry->displayName() + u"» не разобрана: " + error);
        return 1;
    }
    // Ссылки на элементы стиля записаны GUID-ом: имя знает конфигурация,
    // и без него в дереве видны только `style-guid:…`.
    v8::form::applyStyleNames(v8::form::styleNamesFromConfiguration(
                                  reader->configuration()),
                              &form);
    // Картинки подменю и кнопок тоже записаны GUID-ом: имя («Отчеты»,
    // «ЗаполнитьФорму») нужно, чтобы в дереве была видна пиктограмма, а не
    // GUID (ADR-0135).
    v8::form::applyPictureNames(v8::form::pictureNamesFromConfiguration(
                                    reader->configuration()),
                                &form);
    // Определяемый тип реквизита формы (`{"#",guid}`) тоже раскрывается по
    // конфигурации: по имени типа видно, почему поле-итог числовое.
    v8::form::applyAttributeTypeNames(
        [&reader](const std::u16string& guid) { return reader->typeNameForGuid(guid); },
        &form);

    printLine(u"Объект:     " + object->displayName());
    printLine(u"Форма:      " + entry->displayName());
    if (!entry->guid.empty()) {
        printLine(u"GUID:       " + entry->guid);
    }
    printLine(u"Элемент:    " + elementName + u", байт: " +
              u16Number(static_cast<std::uint64_t>(payload.size())));
    printLine(u"Версия:     " + u16Number(static_cast<std::uint64_t>(form.formatVersion)));
    if (!form.title.empty()) {
        printLine(u"Заголовок:  " + form.title);
    }
    // Свойства заголовка, которые пишет панель (замер ADR-0197): показываются,
    // когда отличаются от умолчаний платформы.
    if (!form.autoTitle) {
        printLine(u"Автозаголовок: нет");
    }
    if (form.commandBarLocation != 1) {
        printLine(u"Командная панель: " +
                  v8::form::commandBarLocationTitle(form.commandBarLocation));
    }
    if (form.verticalScroll != v8::form::ScrollPolicy::Auto) {
        printLine(u"Прокрутка:  " + v8::form::scrollPolicyTitle(form.verticalScroll));
    }
    printLine(u"Элементов:  " +
              u16Number(countFormItems(form.items)));
    printLine(u"Реквизитов: " + u16Number(static_cast<std::uint64_t>(form.attributes.size())) +
              u", команд: " + u16Number(static_cast<std::uint64_t>(form.commands.size())) +
              u", модуль: " + u16Number(static_cast<std::uint64_t>(form.moduleText.size())) +
              u" симв.");
    // Обработчики событий самой формы (`<Events>` рядом с командной панелью,
    // замер ADR-0191): какие процедуры модуля вызывает платформа.
    if (!form.events.empty()) {
        std::u16string list;
        for (const v8::form::EventBinding& event : form.events) {
            if (!list.empty()) {
                list += u", ";
            }
            list += event.name + u"=" + event.handler;
        }
        printLine(u"События:    " + list);
    }
    printLine(u"");
    printLine(u"Элементы:");
    printFormItems(form.items, 1);
    if (!form.attributes.empty()) {
        printLine(u"");
        printLine(u"Реквизиты формы:");
        for (const v8::form::Attribute& attribute : form.attributes) {
            std::u16string line = u"  " + attribute.name;
            if (!attribute.synonym.empty()) {
                line += u" \"" + attribute.synonym + u"\"";
            }
            if (!attribute.typeHint.empty()) {
                line += u" — " + attribute.typeHint;
            }
            printLine(line);
        }
    }
    if (!form.commands.empty()) {
        printLine(u"");
        printLine(u"Команды формы:");
        for (const v8::form::Command& command : form.commands) {
            std::u16string line = u"  " + command.name;
            if (!command.synonym.empty()) {
                line += u" \"" + command.synonym + u"\"";
            }
            printLine(line);
        }
    }
    return 0;
}

int runCfMxl(const std::filesystem::path& path, const std::string& objectQuery,
             const std::string& templateQuery) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::cf::Configuration& configuration = reader->configuration();
    v8::metadata::cf::Object* object = findCfObject(configuration, objectQuery);
    if (object == nullptr) {
        printError(u"Объект не найден: " + v8::base::fromUtf8(objectQuery));
        return 1;
    }
    if (!reader->loadSections(*object)) {
        printError(u"Не удалось прочитать состав объекта.");
        return 1;
    }
    const v8::metadata::cf::Section* templates =
        object->section(v8::metadata::cf::SectionKind::Templates);
    if (templates == nullptr || templates->isEmpty()) {
        printError(u"У объекта нет макетов: " + object->displayName());
        return 1;
    }

    const auto readPayload = [&](const v8::metadata::cf::Entry& entry,
                                 std::vector<std::uint8_t>* payload) {
        if (entry.guid.empty()) {
            return false;
        }
        return reader->readElementPayload(v8::metadata::cf::referencePayloadName(entry.guid),
                                          payload, &error);
    };

    if (templateQuery.empty()) {
        printLine(u"Объект: " + object->displayName());
        printLine(u"Макеты (" + u16Number(static_cast<std::uint64_t>(templates->entries.size())) +
                  u"):");
        for (const v8::metadata::cf::Entry& entry : templates->entries) {
            std::u16string line = u"  " + entry.displayName();
            std::vector<std::uint8_t> payload;
            if (!readPayload(entry, &payload)) {
                line += u" — не прочитан: " + error;
            } else if (payload.empty()) {
                line += u" — пусто";
            } else if (v8::mxl::looksLikeMxl(payload)) {
                v8::mxl::Document document;
                std::u16string mxlError;
                if (v8::mxl::parseBytes(payload, &document, &mxlError)) {
                    line += u" — MXL " +
                            u16Number(static_cast<std::uint64_t>(document.rowCount())) +
                            u"×" + u16Number(static_cast<std::uint64_t>(document.maxColumn() + 1));
                } else {
                    line += u" — MXL с ошибкой: " + mxlError;
                }
            } else {
                line += u" — двоичные данные, " +
                        u16Number(static_cast<std::uint64_t>(payload.size())) + u" байт";
            }
            printLine(line);
        }
        return 0;
    }

    const std::u16string query = v8::base::fromUtf8(templateQuery);
    const v8::metadata::cf::Entry* entry =
        findCompositionEntry(*object, v8::metadata::cf::SectionKind::Templates, query);
    if (entry == nullptr) {
        printError(u"Макет не найден: " + query);
        return 1;
    }
    std::vector<std::uint8_t> payload;
    if (!readPayload(*entry, &payload)) {
        printError(u"Не удалось прочитать макет: " + error);
        return 1;
    }

    printLine(u"Объект:   " + object->displayName());
    printLine(u"Макет:    " + entry->displayName());
    if (!entry->guid.empty()) {
        printLine(u"Элемент:  " + v8::metadata::cf::referencePayloadName(entry->guid) +
                  u", байт: " + u16Number(static_cast<std::uint64_t>(payload.size())));
    }
    if (payload.empty()) {
        printLine(u"Данные макета в файле отсутствуют.");
        return 0;
    }
    if (!v8::mxl::looksLikeMxl(payload)) {
        printLine(u"Формат:   двоичные данные (табличный документ MXL не обнаружен)");
        return 0;
    }
    v8::mxl::Document document;
    if (!v8::mxl::parseBytes(payload, &document, &error)) {
        printError(u"Табличный документ не разобран: " + error);
        return 1;
    }
    ConsoleMxlOutput output;
    v8::cli::printMxlSummary(document, &output);
    return 0;
}

int runCf(const std::vector<std::string>& args, const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 3) {
        printError(u"Укажите подкоманду: info, list, extract, config, tree, object или modules");
        return 2;
    }
    const std::string& subcommand = args[2];
    if (subcommand == "info") {
        if (args.size() < 4) {
            printError(u"Не указан файл контейнера.");
            return 2;
        }
        return runCfInfo(paths[3]);
    }
    if (subcommand == "list") {
        if (args.size() < 4) {
            printError(u"Не указан файл контейнера.");
            return 2;
        }
        std::uint64_t limit = 100;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfList(paths[3], limit);
    }
    if (subcommand == "extract") {
        if (args.size() < 5) {
            printError(u"Не указаны файл контейнера и каталог.");
            return 2;
        }
        std::string name;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--name" && i + 1 < args.size()) {
                name = args[++i];
            } else if (arg.rfind("--name=", 0) == 0) {
                name = arg.substr(7);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfExtract(paths[3], paths[4], name);
    }
    if (subcommand == "config") {
        if (args.size() < 4) {
            printError(u"Не указан файл конфигурации.");
            return 2;
        }
        return runCfConfig(paths[3]);
    }
    if (subcommand == "modules") {
        if (args.size() < 4) {
            printError(u"Не указан файл конфигурации.");
            return 2;
        }
        std::string object;
        std::string category;
        std::uint64_t limit = 100;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--object" && i + 1 < args.size()) {
                object = args[++i];
            } else if (arg.rfind("--object=", 0) == 0) {
                object = arg.substr(9);
            } else if (arg == "--category" && i + 1 < args.size()) {
                category = args[++i];
            } else if (arg.rfind("--category=", 0) == 0) {
                category = arg.substr(11);
            } else if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg == "--all") {
                limit = 0;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfModules(paths[3], object, category, limit);
    }
    if (subcommand == "tree") {
        if (args.size() < 4) {
            printError(u"Не указан файл конфигурации.");
            return 2;
        }
        std::uint64_t depth = 2;
        std::uint64_t limit = 100;
        std::string category;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--depth" && i + 1 < args.size()) {
                if (!parseCount(args[++i], depth)) {
                    printError(u"Неверное значение параметра --depth");
                    return 2;
                }
            } else if (arg.rfind("--depth=", 0) == 0) {
                if (!parseCount(arg.substr(8), depth)) {
                    printError(u"Неверное значение параметра --depth");
                    return 2;
                }
            } else if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg == "--all") {
                limit = 0;
            } else if (arg == "--category" && i + 1 < args.size()) {
                category = args[++i];
            } else if (arg.rfind("--category=", 0) == 0) {
                category = arg.substr(11);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfTree(paths[3], depth, limit, category);
    }
    if (subcommand == "object") {
        if (args.size() < 5) {
            printError(u"Укажите файл конфигурации и объект.");
            return 2;
        }
        return runCfObject(paths[3], args[4]);
    }
    if (subcommand == "form") {
        if (args.size() < 5) {
            printError(u"Укажите файл конфигурации и объект.");
            return 2;
        }
        std::string form;
        std::string rawNode;
        std::string rawAttribute;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--form" && i + 1 < args.size()) {
                form = args[++i];
            } else if (arg.rfind("--form=", 0) == 0) {
                form = arg.substr(7);
            } else if (arg == "--node" && i + 1 < args.size()) {
                rawNode = args[++i];
            } else if (arg.rfind("--node=", 0) == 0) {
                rawNode = arg.substr(7);
            } else if (arg == "--attribute" && i + 1 < args.size()) {
                rawAttribute = args[++i];
            } else if (arg.rfind("--attribute=", 0) == 0) {
                rawAttribute = arg.substr(12);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfForm(paths[3], args[4], form, rawNode, rawAttribute);
    }
    if (subcommand == "mxl") {
        if (args.size() < 5) {
            printError(u"Укажите файл конфигурации и объект.");
            return 2;
        }
        std::string templateName;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--template" && i + 1 < args.size()) {
                templateName = args[++i];
            } else if (arg.rfind("--template=", 0) == 0) {
                templateName = arg.substr(11);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfMxl(paths[3], args[4], templateName);
    }
    printError(u"Неизвестная подкоманда cf: " + v8::base::fromUtf8(subcommand));
    return 2;
}

int runOneCdConfig(const std::filesystem::path& path, const std::filesystem::path& outDir,
                   std::uint64_t limit, bool showDeleted) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    if (config == nullptr) {
        printError(u"В базе нет таблицы CONFIG.");
        return 1;
    }

    int filenameIndex = -1;
    int dataIndex = -1;
    for (std::size_t i = 0; i < config->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"FILENAME")) {
            filenameIndex = static_cast<int>(i);
        }
        if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"BINARYDATA")) {
            dataIndex = static_cast<int>(i);
        }
    }
    if (filenameIndex < 0 || dataIndex < 0) {
        printError(u"В таблице CONFIG нет полей FILENAME и BINARYDATA.");
        return 1;
    }

    if (!outDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(outDir, ec);
        if (ec && !std::filesystem::is_directory(outDir)) {
            printError(u"Не удалось создать каталог: " + outDir.u16string());
            return 1;
        }
    }

    printLine(padRight(u"Имя", 45) + padRight(u"Blob", 10) + padRight(u"Данные", 10) + u"Тип");
    std::uint64_t live = 0;
    std::uint64_t shown = 0;
    std::uint64_t failed = 0;
    std::uint64_t extracted = 0;
    for (std::uint32_t index = 0; index < config->recordCount(); ++index) {
        v8::storage::Record record;
        if (!config->readRecord(index, record, &error)) {
            printError(error);
            return 1;
        }
        if (record.deleted && !showDeleted) {
            continue;
        }
        ++live;
        if (shown >= limit) {
            continue;
        }

        const v8::storage::Value& nameValue =
            record.values[static_cast<std::size_t>(filenameIndex)];
        const v8::storage::Value& dataValue = record.values[static_cast<std::size_t>(dataIndex)];
        std::vector<std::uint8_t> blob;
        if (dataValue.kind == v8::storage::ValueKind::Image ||
            dataValue.kind == v8::storage::ValueKind::Text ||
            dataValue.kind == v8::storage::ValueKind::Memo) {
            if (!config->readBlob(dataValue.blob, blob, &error)) {
                printError(nameValue.text + u": " + error);
                ++failed;
                continue;
            }
        }

        std::vector<std::uint8_t> payload;
        if (!blob.empty()) {
            const std::optional<std::vector<std::uint8_t>> inflated =
                v8::storage::inflateRaw(blob, v8::storage::kDefaultInflateLimit, nullptr);
            if (!inflated.has_value()) {
                printError(nameValue.text + u": не удалось распаковать BINARYDATA");
                ++failed;
                continue;
            }
            payload = *inflated;
        }

        ++shown;
        printLine(padRight(nameValue.text, 45) +
                  padRight(u16Number(static_cast<std::uint64_t>(blob.size())), 10) +
                  padRight(u16Number(static_cast<std::uint64_t>(payload.size())), 10) +
                  payloadKind(payload));

        if (!outDir.empty()) {
            const std::filesystem::path target = uniqueTargetPath(outDir, nameValue.text);
            if (!writeBytes(target, payload, &error)) {
                printError(error);
                ++failed;
            } else {
                ++extracted;
            }
        }
    }

    printLine(u"Живых строк: " + u16Number(live) + u", показано: " + u16Number(shown) +
              u", ошибок: " + u16Number(failed));
    if (!outDir.empty()) {
        printLine(u"Извлечено файлов: " + u16Number(extracted) + u" в " + outDir.u16string());
    }
    if (const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE")) {
        for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
            v8::storage::Record row;
            if (staged->readRecord(record, row, nullptr) && !row.deleted) {
                printLine(u"Внимание: есть неприменённая конфигурация (CONFIGSAVE); "
                          u"показана применённая (CONFIG).");
                break;
            }
        }
    }
    return failed == 0 ? 0 : 1;
}

/// Выгружает BLOB-поля всех живых строк таблицы в файлы `<запись>.<поле>`.
/// Нужно для разбора таблиц, где содержимое лежит не в `BINARYDATA` с
/// `FILENAME` (например, `PARAMS` или `DBSCHEMA`), — и для сравнения двух
/// баз между собой.
int runOneCdBlobs(const std::filesystem::path& path, const std::string& tableNameUtf8,
                  const std::filesystem::path& outDir) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table = database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec && !std::filesystem::is_directory(outDir)) {
        printError(u"Не удалось создать каталог: " + outDir.u16string());
        return 1;
    }

    using v8::storage::ValueKind;
    const std::vector<v8::storage::Field>& fields = table->fields();
    std::uint64_t extracted = 0;
    std::uint64_t failed = 0;
    for (std::uint32_t index = 0; index < table->recordCount(); ++index) {
        v8::storage::Record record;
        if (!table->readRecord(index, record, &error)) {
            printError(u"Запись " + u16Number(index) + u": " + error);
            return 1;
        }
        if (record.deleted) {
            continue;
        }
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const v8::storage::Value& value = record.values[i];
            if (value.kind != ValueKind::Image && value.kind != ValueKind::Text &&
                value.kind != ValueKind::Memo) {
                continue;
            }
            std::vector<std::uint8_t> bytes;
            if (!table->readBlob(value.blob, bytes, &error)) {
                printError(u"Запись " + u16Number(index) + u", поле " + fields[i].name + u": " +
                           error);
                ++failed;
                continue;
            }
            const std::filesystem::path target = uniqueTargetPath(
                outDir, u16Number(index) + u"." + sanitizeFileName(fields[i].name));
            if (!writeBytes(target, bytes, &error)) {
                printError(error);
                ++failed;
                continue;
            }
            printLine(target.u16string() + u" (" +
                      u16Number(static_cast<std::uint64_t>(bytes.size())) + u" Б)");
            ++extracted;
        }
    }
    printLine(u"Извлечено: " + u16Number(extracted) + u", ошибок: " + u16Number(failed));
    return failed == 0 ? 0 : 1;
}

bool parseWriteFlags(const std::vector<std::string>& args, std::size_t start,
                     v8::storage::WriteOptions& options, std::u16string& error) {
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--dry-run") {
            options.dryRun = true;
        } else if (arg == "--no-backup") {
            options.backup = false;
        } else {
            error = u"Неизвестный параметр: " + v8::base::fromUtf8(arg);
            return false;
        }
    }
    return true;
}

bool readBinaryFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out,
                    std::u16string& error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        error = u"Не удалось открыть файл: " + path.u16string();
        return false;
    }
    const std::string bytes((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());
    out.assign(bytes.begin(), bytes.end());
    return true;
}

int finishEditorWrite(v8::storage::DatabaseEditor& editor,
                      const v8::storage::WriteOptions& options, std::u16string_view message) {
    std::u16string error;
    if (!editor.save(&error)) {
        printError(error);
        return 1;
    }
    if (options.dryRun) {
        printLine(u"Изменение проверено, файл не изменён (--dry-run).");
        return 0;
    }
    printLine(message);
    return 0;
}

struct IndexOptions {
    std::uint32_t indexNumber = 0;
    bool single = false;
    bool entries = false;
    bool raw = false;
    bool tree = false;
    bool check = false;
    std::uint64_t limit = 0;
};

int runOneCdIndex(const std::filesystem::path& path, const std::string& tableNameUtf8,
                  const IndexOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table =
        database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    if (table->indexes().empty()) {
        printLine(u"Таблица: " + table->name() + u", индексов в дескрипторе нет");
        return 0;
    }
    if (table->files().index == 0) {
        printError(u"Таблица " + table->name() +
                   u": индексы объявлены, но файла индексов в дескрипторе нет");
        return 1;
    }
    if (options.single && options.indexNumber >= table->indexes().size()) {
        printError(u"Индекс с номером " + u16Number(options.indexNumber) +
                   u" не объявлен, всего индексов " +
                   u16Number(static_cast<std::uint32_t>(table->indexes().size())));
        return 1;
    }

    std::vector<std::vector<v8::storage::IndexEntry>> entries;
    std::vector<v8::storage::IndexStats> stats;
    if (!v8::storage::readTableIndexes(*database, *table, entries, &stats, &error)) {
        printError(error);
        return 1;
    }

    std::uint64_t live = 0;
    for (std::uint32_t record = 0; record < table->recordCount(); ++record) {
        v8::storage::Record row;
        if (!table->readRecord(record, row, &error)) {
            printError(error);
            return 1;
        }
        if (!row.deleted) {
            ++live;
        }
    }

    printLine(u"Таблица: " + table->name() + u", записей " +
              u16Number(table->recordCount()) + u", живых " +
              u16Number(static_cast<std::uint32_t>(live)) + u", индексов " +
              u16Number(static_cast<std::uint32_t>(table->indexes().size())));
    printLine(padRight(u"#", 4) + padRight(u"Имя", 24) + padRight(u"Уник.", 7) +
              padRight(u"Ключ", 7) + padRight(u"Записей", 9) + padRight(u"Листов", 8) +
              padRight(u"Ветвей", 8) + padRight(u"Глубина", 9) + u"Поля");
    for (std::size_t i = 0; i < table->indexes().size(); ++i) {
        const v8::storage::IndexInfo& info = table->indexes()[i];
        std::u16string fields;
        for (const std::u16string& field : info.fields) {
            if (!fields.empty()) {
                fields += u", ";
            }
            fields += field;
        }
        printLine(padRight(u16Number(static_cast<std::uint32_t>(i)), 4) + padRight(info.name, 24) +
                  padRight(info.unique ? u"да" : u"нет", 7) + padRight(u16Number(stats[i].keyLength), 7) +
                  padRight(u16Number(stats[i].entries), 9) + padRight(u16Number(stats[i].leafPages), 8) +
                  padRight(u16Number(stats[i].branchPages), 8) + padRight(u16Number(stats[i].depth), 9) +
                  fields);
        printLine(u"    описание @" + u16Number(static_cast<std::uint32_t>(stats[i].descriptorOffset)) +
                  u", корень @" + u16Number(static_cast<std::uint32_t>(stats[i].rootOffset)) +
                  u", флаги " + u16Number(static_cast<std::uint32_t>(stats[i].rootFlags)) +
                  u", свободная @" + u16Number(stats[i].firstFreePage) + u", заголовок " +
                  v8::storage::toHexLower(stats[i].rootHeader));
        if (stats[i].entries != live) {
            printError(u"Индекс " + info.name + u": ключей " + u16Number(stats[i].entries) +
                       u", а живых записей " + u16Number(static_cast<std::uint32_t>(live)));
        }
    }

    if (options.check) {
        std::size_t failures = 0;
        std::uint64_t checked = 0;
        for (std::size_t i = 0; i < table->indexes().size(); ++i) {
            if (options.single && options.indexNumber != i) {
                continue;
            }
            const v8::storage::IndexInfo& info = table->indexes()[i];
            const std::uint32_t keyLength = stats[i].keyLength;
            std::vector<std::uint8_t> previous;
            for (const v8::storage::IndexEntry& entry : entries[i]) {
                std::vector<std::uint8_t> rawRecord;
                if (!table->readRecordRaw(entry.record, rawRecord, &error)) {
                    printError(error);
                    return 1;
                }
                std::vector<std::uint8_t> computed;
                if (!v8::storage::computeIndexKey(*table, info.fields, rawRecord, keyLength,
                                                  computed, &error)) {
                    printError(error);
                    return 1;
                }
                ++checked;
                if (computed != entry.key) {
                    ++failures;
                    if (failures <= 10) {
                        printError(u"Индекс " + info.name + u", запись " +
                                   u16Number(entry.record) + u": ключ не совпадает");
                        printLine(u"  в файле: " + v8::storage::indexKeyToHex(entry));
                        printLine(u"  расчёт:  " +
                                  v8::storage::toHexLower(computed));
                    }
                }
                if (!previous.empty() && entry.key < previous) {
                    ++failures;
                    if (failures <= 10) {
                        printError(u"Индекс " + info.name + u": ключи идут не по порядку");
                    }
                }
                previous = entry.key;
            }
        }
        printLine(u"Проверено ключей: " + u16Number(static_cast<std::uint32_t>(checked)) +
                  u", расхождений: " + u16Number(static_cast<std::uint32_t>(failures)));
        return failures == 0 ? 0 : 1;
    }

    if (options.tree) {
        for (std::size_t i = 0; i < table->indexes().size(); ++i) {
            if (options.single && options.indexNumber != i) {
                continue;
            }
            printLine(u"Ветви индекса " + u16Number(static_cast<std::uint32_t>(i)) + u" (" +
                      table->indexes()[i].name + u"):");
            for (const v8::storage::IndexBranchEntry& branch : stats[i].branches) {
                std::u16string key = v8::storage::toHexLower(branch.key);
                if (key.size() > 60) {
                    key = key.substr(0, 60) + u"…";
                }
                printLine(u"  @" + u16Number(static_cast<std::uint32_t>(branch.childOffset)) +
                          u" запись " + u16Number(branch.record) + u" ключ " + key);
            }
        }
    }

    if (!options.entries) {
        return 0;
    }

    if (options.raw) {
        printLine(u"# индекс\tзапись\tключ\tполя_hex");
    }
    for (std::size_t i = 0; i < table->indexes().size(); ++i) {
        if (options.single && options.indexNumber != i) {
            continue;
        }
        const v8::storage::IndexInfo& info = table->indexes()[i];
        if (options.raw) {
            std::u16string metaFields;
            for (std::size_t f = 0; f < info.fields.size(); ++f) {
                if (f != 0) {
                    metaFields += u",";
                }
                metaFields += info.fields[f];
            }
            printLine(u"#meta\t" + u16Number(static_cast<std::uint32_t>(i)) + u"\t" + info.name +
                      u"\t" + (info.unique ? u"1" : u"0") + u"\t" +
                      u16Number(stats[i].keyLength) + u"\t" +
                      u16Number(stats[i].entries) + u"\t" + metaFields);
        }
        if (!options.raw) {
            printLine(u"");
            printLine(u"Записи индекса " + u16Number(static_cast<std::uint32_t>(i)) + u" (" +
                      info.name + u"):");
            if (info.fields.size() == 1) {
                printLine(padRight(u"#", 8) + padRight(u"Запись", 8) + padRight(u"Ключ (hex)", 40) +
                          info.fields[0]);
            } else {
                printLine(padRight(u"#", 8) + padRight(u"Запись", 8) + u"Ключ (hex)");
            }
        }
        std::uint64_t shown = 0;
        for (const v8::storage::IndexEntry& entry : entries[i]) {
            if (options.limit != 0 && shown >= options.limit) {
                break;
            }
            if (options.raw) {
                std::u16string fields;
                std::vector<std::uint8_t> rawRecord;
                if (!table->readRecordRaw(entry.record, rawRecord, &error)) {
                    printError(error);
                    return 1;
                }
                for (const std::u16string& name : info.fields) {
                    const v8::storage::Field* field = table->findField(name);
                    if (!fields.empty()) {
                        fields += u",";
                    }
                    if (field == nullptr ||
                        static_cast<std::size_t>(field->offset) + field->size > rawRecord.size()) {
                        fields += u"?";
                        continue;
                    }
                    fields += v8::storage::toHexLower(std::span<const std::uint8_t>(
                        rawRecord.data() + field->offset, field->size));
                }
                printLine(u16Number(static_cast<std::uint32_t>(i)) + u"\t" +
                          u16Number(entry.record) + u"\t" +
                          v8::storage::indexKeyToHex(entry) + u"\t" + fields);
                ++shown;
                continue;
            }
            std::u16string line = padRight(u16Number(static_cast<std::uint32_t>(shown + 1)), 8) +
                                  padRight(u16Number(entry.record), 8);
            std::u16string key = v8::storage::indexKeyToHex(entry);
            if (!info.fields.empty()) {
                if (key.size() > 36) {
                    key = key.substr(0, 36) + u"…";
                }
                line += padRight(key, 40);
                v8::storage::Record row;
                if (!table->readRecord(entry.record, row, &error)) {
                    printError(error);
                    return 1;
                }
                for (std::size_t f = 0; f < info.fields.size(); ++f) {
                    const v8::storage::Field* field = table->findField(info.fields[f]);
                    if (field == nullptr) {
                        continue;
                    }
                    if (f != 0) {
                        line += u" | ";
                    }
                    const std::size_t index = static_cast<std::size_t>(field - table->fields().data());
                    if (index < row.values.size()) {
                        line += row.values[index].presentation();
                    }
                }
            } else {
                line += key;
            }
            printLine(line);
            ++shown;
        }
    }
    return 0;
}

int runOneCdVerify(const std::filesystem::path& path, bool checkIndexes) {
    std::vector<std::u16string> problems;
    std::u16string error;
    if (!v8::storage::verifyDatabase(path, checkIndexes, problems, &error)) {
        printError(error);
        return 1;
    }
    if (problems.empty()) {
        printLine(u"Проверка пройдена, замечаний нет.");
        return 0;
    }
    for (const std::u16string& problem : problems) {
        printLine(u" - " + problem);
    }
    printLine(u"Замечаний: " + u16Number(static_cast<std::uint32_t>(problems.size())));
    return 1;
}

int runOneCdSet(const std::filesystem::path& path, const std::string& tableName,
                const std::string& recordText, const std::string& fieldName,
                const std::string& value, const v8::storage::WriteOptions& options) {
    std::uint64_t record = 0;
    if (!parseCount(recordText, record) || record > 0xFFFFFFFFull) {
        printError(u"Неверный номер записи: " + v8::base::fromUtf8(recordText));
        return 2;
    }
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    if (!editor->setField(v8::base::fromUtf8(tableName), static_cast<std::uint32_t>(record),
                          v8::base::fromUtf8(fieldName), v8::base::fromUtf8(value), &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    return finishEditorWrite(*editor, options,
                             u"Таблица " + v8::base::fromUtf8(tableName) + u", запись " +
                                 u16Number(static_cast<std::uint32_t>(record)) + u", поле " +
                                 v8::base::fromUtf8(fieldName) + u": значение записано.");
}

int runOneCdPutBlob(const std::filesystem::path& path, const std::string& tableName,
                    const std::string& recordText, const std::string& fieldName,
                    const std::filesystem::path& file, const v8::storage::WriteOptions& options) {
    std::uint64_t record = 0;
    if (!parseCount(recordText, record) || record > 0xFFFFFFFFull) {
        printError(u"Неверный номер записи: " + v8::base::fromUtf8(recordText));
        return 2;
    }
    std::vector<std::uint8_t> bytes;
    std::u16string error;
    if (!readBinaryFile(file, bytes, error)) {
        printError(error);
        return 1;
    }
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    if (!editor->setBlob(v8::base::fromUtf8(tableName), static_cast<std::uint32_t>(record),
                         v8::base::fromUtf8(fieldName), bytes, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    return finishEditorWrite(
        *editor, options,
        u"Таблица " + v8::base::fromUtf8(tableName) + u", запись " +
            u16Number(static_cast<std::uint32_t>(record)) + u", поле " +
            v8::base::fromUtf8(fieldName) + u": записано байт " +
            u16Number(static_cast<std::uint32_t>(bytes.size())) + u".");
}

int runOneCdAddRow(const std::filesystem::path& path, const std::string& tableName,
                   const v8::storage::FieldValues& values,
                   const v8::storage::WriteOptions& options) {
    if (values.empty()) {
        printError(u"Укажите хотя бы одно значение: --value \"поле=значение\".");
        return 2;
    }
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    std::uint32_t newRecord = 0;
    if (!editor->appendRecord(v8::base::fromUtf8(tableName), values, &newRecord, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    return finishEditorWrite(*editor, options,
                             u"Таблица " + v8::base::fromUtf8(tableName) + u": добавлена запись " +
                                 u16Number(newRecord) + u".");
}

int runOneCdRecord(const std::filesystem::path& path, const std::string& tableNameUtf8,
                   std::uint32_t record, const std::vector<std::uint8_t>* payload) {
    if (payload != nullptr) {
        v8::storage::WriteOptions options;
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(path, options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!editor->writeRecordRaw(v8::base::fromUtf8(tableNameUtf8), record, *payload,
                                    &error)) {
            printError(error);
            editor->discard();
            return 1;
        }
        return finishEditorWrite(*editor, options,
                                 u"Запись " + u16Number(record) +
                                     u" перезаписана; индексы не пересчитаны.");
    }
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table =
        database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    std::vector<std::uint8_t> raw;
    if (!table->readRecordRaw(record, raw, &error)) {
        printError(error);
        return 1;
    }
    printLine(u"Таблица: " + table->name() + u", запись " +
              u16Number(record) + u", длина " + u16Number(table->recordLength()));
    printLine(u"  байты: " + v8::storage::toHexLower(raw));
    for (const v8::storage::Field& field : table->fields()) {
        if (static_cast<std::size_t>(field.offset) + field.size > raw.size()) {
            continue;
        }
        printLine(u"  " + padRight(field.name, 20) + padRight(v8::storage::fieldTypeCode(field.type), 5) +
                  u"@" + padRight(u16Number(field.offset), 6) + u" " +
                  v8::storage::toHexLower(std::span<const std::uint8_t>(
                      raw.data() + field.offset, field.size)));
    }
    return 0;
}
int runOneCdUpdate(const std::filesystem::path& path, const std::string& objectUtf8,
                   const v8::metadata::CatalogUpdate& update,
                   const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::CatalogUpdate local = update;
    local.object = v8::base::fromUtf8(objectUtf8);
    v8::metadata::CatalogUpdateResult result;
    if (!v8::metadata::updateCatalog(*editor, local, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }

    std::u16string line = u"Справочник «" + result.oldName + u"»: файл " + result.uuid;
    if (result.name != result.oldName) {
        line += u", новое имя «" + result.name + u"»";
    }
    if (local.synonym.has_value()) {
        line += result.synonym.empty() ? u", синоним очищен"
                                       : u", синоним «" + result.synonym + u"»";
    }
    if (local.comment.has_value()) {
        line += result.comment.empty() ? u", комментарий очищен"
                                       : u", комментарий «" + result.comment + u"»";
    }
    printLine(line + u".");
    const std::pair<const char16_t*, const std::u16string*> presentationLines[] = {
        {u"Представление объекта", &result.objectPresentation},
        {u"Расширенное представление объекта", &result.extendedObjectPresentation},
        {u"Представление списка", &result.listPresentation},
        {u"Расширенное представление списка", &result.extendedListPresentation},
        {u"Пояснение", &result.explanation},
    };
    for (const auto& [title, value] : presentationLines) {
        if (value->empty()) {
            continue;
        }
        printLine(std::u16string(title) + u": «" + *value + u"»");
    }
    return finishEditorWrite(*editor, options, u"Записано в " + path.u16string());
}

/// «object» и «manager» — как в контрактах ядра; русские слова принимаются,
/// потому что ими модули называют в конфигураторе.
bool moduleKindFromName(const std::string& name, v8::metadata::CatalogModuleKind* kind) {
    if (name == "object" || name == "объекта") {
        *kind = v8::metadata::CatalogModuleKind::Object;
        return true;
    }
    if (name == "manager" || name == "менеджера") {
        *kind = v8::metadata::CatalogModuleKind::Manager;
        return true;
    }
    return false;
}

int runOneCdModule(const std::filesystem::path& path, const std::string& objectUtf8,
                   const std::string& kindName, const std::string& outPath) {
    v8::metadata::CatalogModuleKind kind = v8::metadata::CatalogModuleKind::Object;
    if (!moduleKindFromName(kindName, &kind)) {
        printError(u"Вид модуля: object или manager");
        return 2;
    }
    std::u16string error;
    std::u16string text;
    bool present = false;
    if (!v8::metadata::readCatalogModule(path, v8::base::fromUtf8(objectUtf8), kind, &text, &present,
                                         &error)) {
        printError(error);
        return 1;
    }
    if (!present) {
        printLine(u"Модуль не создан: в CONFIG нет элемента для этого модуля.");
        return 0;
    }
    if (outPath.empty()) {
        printLine(text);
        return 0;
    }
    std::ofstream stream(std::filesystem::path(v8::base::fromUtf8(outPath)),
                         std::ios::binary | std::ios::trunc);
    if (!stream) {
        printError(u"Не удалось открыть файл для записи: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    const std::string bytes = v8::base::toUtf8(text);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        printError(u"Не удалось записать файл: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    printLine(u"Модуль выгружен в " + v8::base::fromUtf8(outPath));
    return 0;
}

int runOneCdSetModule(const std::filesystem::path& path, const std::string& objectUtf8,
                      const std::string& kindName, const std::string& filePath,
                      const v8::storage::WriteOptions& options) {
    v8::metadata::CatalogModuleKind kind = v8::metadata::CatalogModuleKind::Object;
    if (!moduleKindFromName(kindName, &kind)) {
        printError(u"Вид модуля: object или manager");
        return 2;
    }
    std::u16string error;
    const std::u16string text = readSource(v8::base::fromUtf8(filePath), &error);
    if (!error.empty()) {
        printError(error);
        return 1;
    }
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ModuleUpdateResult result;
    if (!v8::metadata::updateCatalogModule(*editor, v8::base::fromUtf8(objectUtf8), kind, text,
                                           &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    std::u16string line = std::u16string(v8::metadata::catalogModuleTitle(kind)) +
                          u" справочника «" +
                          v8::base::fromUtf8(objectUtf8) + u"»: элемент " + result.elementName;
    line += result.created ? u", создан" : u", обновлён";
    line += u", символов: " + u16Number(static_cast<std::uint32_t>(result.text.size()));
    // Итог печатается только после записи: иначе при занятом файле строка
    // «обновлён» врёт рядом с ошибкой.
    const int code = finishEditorWrite(*editor, options, u"Записано в " + path.u16string());
    if (code == 0 && !options.dryRun) {
        printLine(line + u".");
    }
    return code;
}

/// Тип реквизита из строки: `string[:20]`, `number[:10.2]`, `date`, `bool`.
bool parseAttributeType(const std::string& text, v8::metadata::CatalogAttributeDraft* draft,
                        std::u16string* error) {
    const std::size_t colon = text.find(':');
    const std::string name = text.substr(0, colon);
    const std::string qualifiers = colon == std::string::npos ? std::string() : text.substr(colon + 1);
    if (name == "string") {
        draft->kind = v8::metadata::AttributeKind::String;
        if (!qualifiers.empty()) {
            draft->length = static_cast<std::uint32_t>(std::strtoul(qualifiers.c_str(), nullptr, 10));
        }
        if (draft->length == 0 || draft->length > 1024) {
            *error = u"Длина строки должна быть от 1 до 1024";
            return false;
        }
        return true;
    }
    if (name == "number") {
        draft->kind = v8::metadata::AttributeKind::Number;
        if (!qualifiers.empty()) {
            const std::size_t dot = qualifiers.find('.');
            draft->digits = static_cast<std::uint32_t>(
                std::strtoul(qualifiers.substr(0, dot).c_str(), nullptr, 10));
            if (dot != std::string::npos) {
                draft->fraction = static_cast<std::uint32_t>(
                    std::strtoul(qualifiers.substr(dot + 1).c_str(), nullptr, 10));
            }
        }
        if (draft->digits == 0 || draft->digits > 38 || draft->fraction >= draft->digits) {
            *error = u"Число: всего цифр 1..38, дробная часть меньше общего числа цифр";
            return false;
        }
        return true;
    }
    if (name == "ref") {
        if (qualifiers.empty()) {
            *error = u"Ссылка: укажите справочник, например ref:Номенклатура";
            return false;
        }
        draft->kind = v8::metadata::AttributeKind::Reference;
        draft->referenceName = v8::base::fromUtf8(qualifiers);
        // Составная ссылка: ref:Справочник1,Справочник2.
        std::size_t start = 0;
        while (start <= qualifiers.size()) {
            const std::size_t comma = qualifiers.find(',', start);
            const std::string part = qualifiers.substr(
                start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!part.empty()) {
                draft->referenceNames.push_back(v8::base::fromUtf8(part));
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        return true;
    }
    if (name == "date") {
        draft->kind = v8::metadata::AttributeKind::Date;
        return true;
    }
    if (name == "bool" || name == "boolean") {
        draft->kind = v8::metadata::AttributeKind::Boolean;
        return true;
    }
    *error = u"Неизвестный тип реквизита: «" + v8::base::fromUtf8(text) +
             u"» (string[:N], number[:D.F], date, bool, ref:<Справочник[,Справочник]>)";
    return false;
}

/// Разбирает тип реквизита документа: тот же синтаксис, что у справочника,
/// но заготовка другая — цель ссылки может быть и документом.
bool fillDocumentAttributeType(const std::string& text,
                               v8::metadata::DocumentAttributeDraft* draft,
                               std::u16string* error) {
    v8::metadata::CatalogAttributeDraft parsed;
    if (!parseAttributeType(text, &parsed, error)) {
        return false;
    }
    draft->kind = parsed.kind;
    draft->length = parsed.length;
    draft->digits = parsed.digits;
    draft->fraction = parsed.fraction;
    draft->referenceName = parsed.referenceName;
    draft->referenceNames = parsed.referenceNames;
    return true;
}

/// Пути целей графы журнала: `Document.<имя>.Attribute.<имя>`, элементы
/// разделяются `;` или `,`.
std::vector<std::u16string> splitReferencePaths(const std::string& text) {
    std::vector<std::u16string> paths;
    const std::u16string value = v8::base::fromUtf8(text);
    std::size_t start = 0;
    while (start <= value.size()) {
        std::size_t next = value.find_first_of(u";,", start);
        if (next == std::u16string::npos) {
            next = value.size();
        }
        const std::u16string part = v8::base::trim(value.substr(start, next - start));
        if (!part.empty()) {
            paths.push_back(part);
        }
        start = next + 1;
    }
    return paths;
}

/// «1cd getblob <база> <таблица> <имя> [файл]»: BLOB-значение по FILENAME,
/// распакованное.  Нужен для служебных таблиц (DBNames, DBSCHEMA), у которых
/// нет отдельной команды вроде `1cd config`.  Нужен для служебных таблиц (DBNames, DBSCHEMA), у которых
/// нет отдельной команды вроде `1cd config`.
int runOneCdGetBlob(const std::filesystem::path& path, const std::string& tableName,
                    const std::string& fileName, const std::string& outPath) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const std::u16string table16 = v8::base::fromUtf8(tableName);
    const v8::storage::Table* table = database->findTable(table16);
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + table16);
        return 1;
    }
    std::size_t nameIndex = table->fields().size();
    std::size_t dataIndex = table->fields().size();
    for (std::size_t i = 0; i < table->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table->fields()[i].name, u"FILENAME")) {
            nameIndex = i;
        }
        if (v8::base::equalsIgnoreCase(table->fields()[i].name, u"BINARYDATA")) {
            dataIndex = i;
        }
    }
    if (nameIndex == table->fields().size() || dataIndex == table->fields().size()) {
        printError(u"В таблице " + table16 + u" нет FILENAME и BINARYDATA");
        return 1;
    }
    const std::u16string wanted = v8::base::fromUtf8(fileName);
    for (std::uint32_t record = 0; record < table->recordCount(); ++record) {
        v8::storage::Record row;
        if (!table->readRecord(record, row, &error)) {
            printError(error);
            return 1;
        }
        if (row.deleted || row.values[nameIndex].text != wanted) {
            continue;
        }
        const v8::storage::Value& value = row.values[dataIndex];
        std::vector<std::uint8_t> stored;
        if (value.kind == v8::storage::ValueKind::Image ||
            value.kind == v8::storage::ValueKind::Text ||
            value.kind == v8::storage::ValueKind::Memo) {
            if (!table->readBlob(value.blob, stored, &error)) {
                printError(error);
                return 1;
            }
        } else if (value.kind == v8::storage::ValueKind::Binary) {
            stored = value.bytes;
        }
        const std::optional<std::vector<std::uint8_t>> inflated =
            v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, &error);
        const std::vector<std::uint8_t>& payload = inflated.has_value() ? *inflated : stored;
        if (outPath.empty()) {
            printLine(v8::base::fromUtf8(std::string(payload.begin(), payload.end())));
            return 0;
        }
        std::ofstream stream(std::filesystem::path(v8::base::fromUtf8(outPath)),
                             std::ios::binary | std::ios::trunc);
        if (!stream) {
            printError(u"Не удалось открыть файл: " + v8::base::fromUtf8(outPath));
            return 1;
        }
        stream.write(reinterpret_cast<const char*>(payload.data()),
                     static_cast<std::streamsize>(payload.size()));
        printLine(u"Записано байт: " + u16Number(static_cast<std::uint32_t>(payload.size())));
        return 0;
    }
    printError(u"Файл не найден: " + wanted);
    return 1;
}

/// «1cd blobfield <база> <таблица> <запись> <поле> [файл]»: BLOB-значение
/// конкретного поля конкретной записи, распакованное.  Служебные таблицы вроде
/// `DBSCHEMA` не имеют FILENAME, поэтому `1cd getblob` им не подходит.
/// GUID в виде, которым платформа пишет поля в `DBNames`: без скобок.
std::u16string randomFieldGuid() {
    static std::mt19937 generator(std::random_device{}());
    static std::uniform_int_distribution<int> digit(0, 15);
    static const char* hex = "0123456789abcdef";
    std::u16string text;
    for (int i = 0; i < 32; ++i) {
        if (i == 8 || i == 12 || i == 16 || i == 20) {
            text += u'-';
        }
        text += static_cast<char16_t>(hex[digit(generator)]);
    }
    return text;
}

/// Номер таблицы из её имени: `_Reference53` → 53.
std::optional<std::uint32_t> tableNumberFromName(const std::string& name) {
    std::size_t pos = name.size();
    while (pos > 0 && name[pos - 1] >= '0' && name[pos - 1] <= '9') {
        --pos;
    }
    if (pos == name.size() || pos == 0) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(std::strtoul(name.c_str() + pos, nullptr, 10));
}

std::optional<std::size_t> fieldIndexByName(const v8::storage::Table& table,
                                            std::u16string_view name) {
    for (std::size_t i = 0; i < table.fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, name)) {
            return i;
        }
    }
    return std::nullopt;
}

/// «1cd addfield <база> <таблица> <имя> <тип> [--dry-run]»: добавляет поле в
/// физическую таблицу и приводит описания `DBSCHEMA`/`DBNames` к тому виду,
/// который оставляет платформа.  Пока — служебный шаг перестроения (ADR-0043).
/// «1cd putraw <база> <таблица> <запись> <поле> <файл>»: пишет BLOB ровно теми
/// байтами, что в файле (без сжатия). Для диагностики формата.
int runOneCdPutRaw(const std::filesystem::path& path, const std::string& tableName,
                   std::uint32_t record, const std::string& fieldName, const std::string& file) {
    std::u16string error;
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (!editor) {
        printError(error);
        return 1;
    }
    std::ifstream stream(std::filesystem::path(file), std::ios::binary);
    if (!stream) {
        printError(u"Не удалось открыть файл: " + v8::base::fromUtf8(file));
        return 1;
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                          std::istreambuf_iterator<char>());
    if (!editor->setBlob(v8::base::fromUtf8(tableName), record, v8::base::fromUtf8(fieldName),
                         bytes, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Записано байт: " + u16Number(static_cast<std::uint32_t>(bytes.size())));
    return 0;
}

/// «1cd clearcaches <база> [--dry-run]»: удаляет кэши `.si` из PARAMS —
/// диагностический шаг, чтобы понять, переживает ли база их отсутствие.
int runOneCdClearCaches(const std::filesystem::path& path, bool dryRun, bool all) {
    std::u16string error;
    v8::storage::WriteOptions options;
    options.dryRun = dryRun;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (!editor) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* params = editor->findTable(u"PARAMS");
    if (params == nullptr) {
        printError(u"В базе нет таблицы PARAMS");
        return 1;
    }
    std::size_t nameIndex = params->fields().size();
    for (std::size_t i = 0; i < params->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(params->fields()[i].name, u"FILENAME")) {
            nameIndex = i;
        }
    }
    if (nameIndex == params->fields().size()) {
        printError(u"У PARAMS нет поля FILENAME");
        return 1;
    }
    std::vector<std::uint32_t> doomed;
    for (std::uint32_t record = 0; record < params->recordCount(); ++record) {
        v8::storage::Record row;
        if (!params->readRecord(record, row, &error)) {
            printError(error);
            return 1;
        }
        if (row.deleted) {
            continue;
        }
        const std::u16string& name = row.values[nameIndex].text;
        const bool si = name.size() > 3 && name.compare(name.size() - 3, 3, u".si") == 0;
        const bool ui = name.size() > 3 && name.compare(name.size() - 3, 3, u".ui") == 0;
        const bool versions = name == u"siVersions" || name == u"MobileVersions.dat";
        if (si || (all && (ui || versions))) {
            doomed.push_back(record);
        }
    }
    for (const std::uint32_t record : doomed) {
        if (!editor->deleteRecord(u"PARAMS", record, &error)) {
            printError(error);
            return 1;
        }
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Удалено кэшей .si: " + u16Number(static_cast<std::uint32_t>(doomed.size())) +
              (dryRun ? u" (пробный прогон)" : u""));
    return 0;
}

/// «1cd removeattribute <база> <справочник> <имя> [--dry-run]»: удаляет
/// реквизит из неприменённой конфигурации.
int runOneCdRemoveAttribute(const std::filesystem::path& path, const std::string& catalog,
                            const std::string& name, bool dryRun) {
    std::u16string error;
    v8::storage::WriteOptions options;
    options.dryRun = dryRun;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (!editor) {
        printError(error);
        return 1;
    }
    if (!v8::metadata::removeCatalogAttribute(*editor, v8::base::fromUtf8(catalog),
                                              v8::base::fromUtf8(name), &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Реквизит «" + v8::base::fromUtf8(name) + u"» удалён из " +
              v8::base::fromUtf8(catalog) +
              (dryRun ? u" (пробный прогон)" : u" (неприменённая конфигурация)"));
    return 0;
}

/// «1cd syncschema <база> [--dry-run]»: дописывает физические поля реквизитам,
/// которые записаны в применённую конфигурацию, но ещё не перестроены.
int runOneCdSyncSchema(const std::filesystem::path& path, bool dryRun) {
    std::u16string error;
    v8::storage::WriteOptions options;
    options.dryRun = dryRun;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (!editor) {
        printError(error);
        return 1;
    }
    v8::metadata::ApplyResult result;
    if (!v8::metadata::syncConfigurationSchema(*editor, &result, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Дописано полей: " + u16Number(static_cast<std::uint32_t>(result.attributesAdded)) +
              (dryRun ? u" (пробный прогон)" : u""));
    return 0;
}

/// «1cd apply <база> [--dry-run]»: применяет неприменённую конфигурацию сами,
/// без платформы (ADR-0043).
int runOneCdApply(const std::filesystem::path& path, bool dryRun) {
    std::u16string error;
    v8::storage::WriteOptions options;
    options.dryRun = dryRun;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (!editor) {
        printError(error);
        return 1;
    }
    v8::metadata::ApplyResult result;
    if (!v8::metadata::applyStagedConfiguration(*editor, &result, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Применено файлов: " + u16Number(static_cast<std::uint32_t>(result.filesApplied)) +
              u", реквизитов добавлено: " +
              u16Number(static_cast<std::uint32_t>(result.attributesAdded)) + u", удалено: " +
              u16Number(static_cast<std::uint32_t>(result.attributesRemoved)) +
              u", справочников: " + u16Number(static_cast<std::uint32_t>(result.catalogsAdded)) +
              u", табличных частей: " +
              u16Number(static_cast<std::uint32_t>(result.tabularSectionsAdded)) +
              u" (реквизитов +" +
              u16Number(static_cast<std::uint32_t>(result.tabularAttributesAdded)) + u"/-" +
              u16Number(static_cast<std::uint32_t>(result.tabularAttributesRemoved)) + u")" +
              (dryRun ? u" (пробный прогон)" : u""));
    return 0;
}

int runOneCdAddField(const std::filesystem::path& path, const std::string& tableName,
                     [[maybe_unused]] const std::string& fieldName, const std::string& typeSpec,
                     bool dryRun) {
    std::u16string error;
    std::unique_ptr<v8::storage::Database> view = v8::storage::Database::open(path, &error);
    if (view == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* params = view->findTable(u"PARAMS");
    const v8::storage::Table* schema = view->findTable(u"DBSCHEMA");
    if (params == nullptr || schema == nullptr) {
        printError(u"База без служебных таблиц PARAMS/DBSCHEMA — не тот формат");
        return 1;
    }
    const std::optional<std::size_t> fileNameIndex = fieldIndexByName(*params, u"FILENAME");
    const std::optional<std::size_t> payloadIndex = fieldIndexByName(*params, u"BINARYDATA");
    if (!fileNameIndex || !payloadIndex) {
        printError(u"У PARAMS нет полей FILENAME/BINARYDATA");
        return 1;
    }
    std::uint32_t dbNamesRecord = 0;
    bool dbNamesFound = false;
    for (std::uint32_t record = 0; record < params->recordCount(); ++record) {
        v8::storage::Record row;
        if (!params->readRecord(record, row, &error)) {
            printError(error);
            return 1;
        }
        if (row.deleted || row.values[*fileNameIndex].text != u"DBNames") {
            continue;
        }
        dbNamesRecord = record;
        dbNamesFound = true;
        break;
    }
    if (!dbNamesFound) {
        printError(u"В PARAMS нет файла DBNames");
        return 1;
    }
    const auto readTextValue = [&](const v8::storage::Table& table, std::uint32_t record,
                                   std::u16string_view field) -> std::optional<std::u16string> {
        const std::optional<std::size_t> index = fieldIndexByName(table, field);
        if (!index) {
            return std::nullopt;
        }
        v8::storage::Record row;
        if (!table.readRecord(record, row, &error)) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> stored;
        if (!table.readBlob(row.values[*index].blob, stored, &error)) {
            return std::nullopt;
        }
        const std::optional<std::vector<std::uint8_t>> inflated =
            v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, &error);
        const std::vector<std::uint8_t>& payload = inflated ? *inflated : stored;
        std::string utf8(payload.begin(), payload.end());
        if (utf8.size() >= 3 && static_cast<unsigned char>(utf8[0]) == 0xEF) {
            utf8.erase(0, 3);
        }
        return v8::base::fromUtf8(utf8);
    };

    const std::optional<std::u16string> dbNames = readTextValue(*params, dbNamesRecord,
                                                                u"BINARYDATA");
    const std::optional<std::u16string> schemaBefore = readTextValue(*schema, 1,
                                                                     u"SERIALIZEDDATA");
    if (!dbNames || !schemaBefore) {
        printError(u"Не удалось прочитать DBNames или DBSCHEMA");
        return 1;
    }
    const std::optional<std::uint32_t> tableNumber = tableNumberFromName(tableName);
    if (!tableNumber) {
        printError(u"Из имени таблицы не понять номер: " + v8::base::fromUtf8(tableName));
        return 1;
    }
    const std::uint32_t fieldNumber = v8::metadata::maxDbNamesField(*dbNames).value_or(0) + 1;

    // Разбор типа: string[:N], number[:D.F], bool.
    v8::metadata::TableFieldDraft draft;
    draft.name = u"Fld" + u16Number(fieldNumber);
    std::u16string descriptorLine = u"{\"_FLD" + u16Number(fieldNumber) + u"\",";
    if (typeSpec == "bool") {
        draft.type = u'B';
        descriptorLine += u"\"L\",0,0,0,\"CI\"}";
    } else if (typeSpec.rfind("number", 0) == 0) {
        draft.type = u'N';
        std::uint32_t digits = 10;
        std::uint32_t fraction = 2;
        const std::size_t dot = typeSpec.find('.');
        const std::size_t colon = typeSpec.find(':');
        if (colon != std::string::npos) {
            digits = static_cast<std::uint32_t>(std::strtoul(typeSpec.c_str() + colon + 1,
                                                             nullptr, 10));
            if (dot != std::string::npos && dot > colon) {
                fraction = static_cast<std::uint32_t>(std::strtoul(typeSpec.c_str() + dot + 1,
                                                                   nullptr, 10));
            }
        }
        draft.digits = digits;
        draft.fraction = fraction;
        descriptorLine += u"\"N\",0," + u16Number(digits) + u"," + u16Number(fraction) +
                          u",\"CI\"}";
    } else {
        draft.type = u'S';
        std::uint32_t length = 20;
        const std::size_t colon = typeSpec.find(':');
        if (colon != std::string::npos) {
            length = static_cast<std::uint32_t>(std::strtoul(typeSpec.c_str() + colon + 1,
                                                             nullptr, 10));
        }
        draft.length = length;
        descriptorLine += u"\"NVC\",0," + u16Number(length) + u",0,\"CI\"}";
    }
    const std::optional<std::u16string> schemaAfter =
        v8::metadata::addSchemaField(*schemaBefore, *tableNumber, draft, &error);
    if (!schemaAfter) {
        printError(error);
        return 1;
    }
    const std::optional<std::u16string> dbNamesAfter =
        v8::metadata::addDbNamesField(*dbNames, randomFieldGuid(), fieldNumber, &error);
    if (!dbNamesAfter) {
        printError(error);
        return 1;
    }

    // Читающий view держит файл открытым: на Windows это не даёт заменить
    // базу при сохранении, поэтому закрываем его до открытия редактора.
    view.reset();
    v8::storage::WriteOptions options;
    options.dryRun = dryRun;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (!editor) {
        printError(error);
        return 1;
    }
    if (!editor->addTableFields(v8::base::fromUtf8(tableName), {std::move(descriptorLine)},
                                &error)) {
        printError(error);
        return 1;
    }
    const auto rawBytes = [](const std::u16string& text) {
        const std::string utf8 = v8::base::toUtf8(text);
        std::vector<std::uint8_t> bytes{0xEF, 0xBB, 0xBF};
        bytes.insert(bytes.end(), utf8.begin(), utf8.end());
        return bytes;
    };
    if (!editor->setBlob(u"DBSCHEMA", 1, u"SERIALIZEDDATA",
                        v8::storage::deflateStored(rawBytes(*schemaAfter)), &error) ||
        !editor->setBlob(u"PARAMS", dbNamesRecord, u"BINARYDATA",
                         v8::storage::deflateStored(rawBytes(*dbNamesAfter)), &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Поле _FLD" + u16Number(fieldNumber) + u" добавлено в " +
              v8::base::fromUtf8(tableName) + (dryRun ? u" (пробный прогон)" : u""));
    return 0;
}

int runOneCdBlobField(const std::filesystem::path& path, const std::string& tableName,
                      std::uint32_t record, const std::string& fieldName,
                      const std::string& outPath) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table = database->findTable(v8::base::fromUtf8(tableName));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableName));
        return 1;
    }
    if (record >= table->recordCount()) {
        printError(u"Нет записи " + u16Number(record));
        return 1;
    }
    v8::storage::Record row;
    if (!table->readRecord(record, row, &error)) {
        printError(error);
        return 1;
    }
    const std::u16string field = v8::base::fromUtf8(fieldName);
    std::size_t index = table->fields().size();
    for (std::size_t i = 0; i < table->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table->fields()[i].name, field)) {
            index = i;
        }
    }
    if (index == table->fields().size()) {
        printError(u"Нет поля " + field);
        return 1;
    }
    const v8::storage::Value& value = row.values[index];
    std::vector<std::uint8_t> stored;
    if (value.kind == v8::storage::ValueKind::Image ||
        value.kind == v8::storage::ValueKind::Text ||
        value.kind == v8::storage::ValueKind::Memo) {
        if (!table->readBlob(value.blob, stored, &error)) {
            printError(error);
            return 1;
        }
    } else if (value.kind == v8::storage::ValueKind::Binary) {
        stored = value.bytes;
    }
    const std::optional<std::vector<std::uint8_t>> inflated =
        v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, &error);
    const std::vector<std::uint8_t>& payload = inflated.has_value() ? *inflated : stored;
    if (outPath.empty()) {
        printLine(v8::base::fromUtf8(std::string(payload.begin(), payload.end())));
        return 0;
    }
    std::ofstream stream(std::filesystem::path(v8::base::fromUtf8(outPath)),
                         std::ios::binary | std::ios::trunc);
    if (!stream) {
        printError(u"Не удалось открыть файл: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    stream.write(reinterpret_cast<const char*>(payload.data()),
                 static_cast<std::streamsize>(payload.size()));
    printLine(u"Записано байт: " + u16Number(static_cast<std::uint32_t>(payload.size())));
    return 0;
}

int runOneCdAttributes(const std::filesystem::path& path, const std::string& objectUtf8) {
    std::u16string error;
    std::vector<v8::metadata::AttributeResult> attributes;
    if (!v8::metadata::readCatalogAttributes(path, v8::base::fromUtf8(objectUtf8), &attributes,
                                             &error)) {
        printError(error);
        return 1;
    }
    printLine(u"Реквизиты справочника «" + v8::base::fromUtf8(objectUtf8) + u"»: " +
              u16Number(static_cast<std::uint32_t>(attributes.size())));
    for (const v8::metadata::AttributeResult& attribute : attributes) {
        std::u16string line = u"  " + attribute.name;
        while (line.size() < 28) {
            line += u' ';
        }
        line += attribute.typeText;
        if (!attribute.synonym.empty() && attribute.synonym != attribute.name) {
            line += u", синоним «" + attribute.synonym + u"»";
        }
        if (!attribute.comment.empty()) {
            line += u", комментарий «" + attribute.comment + u"»";
        }
        printLine(line);
    }
    return 0;
}

int runOneCdTabularAttribute(const std::filesystem::path& path, const std::string& catalog,
                             const std::string& section, const std::string& attribute,
                             const std::string& mode, const std::string& newName,
                             const std::string& type, const std::string& synonym,
                             const std::string& comment, const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    const std::u16string section16 = v8::base::fromUtf8(section);
    const std::u16string attribute16 = v8::base::fromUtf8(attribute);
    if (mode == "remove") {
        if (!v8::metadata::removeTabularSectionAttribute(*editor,
                                                         v8::base::fromUtf8(catalog), section16,
                                                         attribute16, &error)) {
            printError(error);
            return 1;
        }
        if (!editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит «" + attribute16 + u"» удалён из табличной части «" + section16 +
                  u"»");
        return 0;
    }
    if (mode == "add") {
        v8::metadata::CatalogAttributeDraft draft;
        std::u16string typeError;
        if (!parseAttributeType(type, &draft, &typeError)) {
            printError(typeError);
            return 2;
        }
        draft.name = attribute16;
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        v8::metadata::AttributeResult result;
        if (!v8::metadata::addTabularSectionAttribute(
                *editor, v8::base::fromUtf8(catalog), section16, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        if (!editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит «" + result.name + u"» (" + result.typeText +
                  u") добавлен в табличную часть «" + section16 + u"»");
        return 0;
    }
    v8::metadata::CatalogAttributeUpdate update;
    update.name = attribute16;
    if (!newName.empty()) {
        update.newName = v8::base::fromUtf8(newName);
    }
    if (!type.empty()) {
        v8::metadata::CatalogAttributeDraft draft;
        std::u16string typeError;
        if (!parseAttributeType(type, &draft, &typeError)) {
            printError(typeError);
            return 2;
        }
        update.kind = draft.kind;
        update.length = draft.length;
        update.digits = draft.digits;
        update.fraction = draft.fraction;
    }
    if (!synonym.empty()) {
        update.synonym = v8::base::fromUtf8(synonym);
    }
    if (!comment.empty()) {
        update.comment = v8::base::fromUtf8(comment);
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::updateTabularSectionAttribute(
            *editor, v8::base::fromUtf8(catalog), section16, update, &result, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Реквизит «" + result.name + u"» (" + result.typeText +
              u") обновлён в табличной части «" + section16 + u"»");
    return 0;
}

int runOneCdAddTabularSection(const std::filesystem::path& path,
                              const v8::metadata::TabularSectionDraft& draft,
                              const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::TabularSectionResult result;
    if (!v8::metadata::addTabularSection(*editor, draft, &result, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    std::u16string line = u"Табличная часть «" + result.name + u"» добавлена";
    if (!result.attributes.empty()) {
        line += u", реквизитов: " +
                u16Number(static_cast<std::uint32_t>(result.attributes.size()));
    }
    printLine(line);
    printLine(u"Примените конфигурацию: v8tool 1cd apply <база>");
    return 0;
}

int runOneCdTabulars(const std::filesystem::path& path, const std::string& objectUtf8) {
    std::u16string error;
    std::vector<v8::metadata::TabularSectionResult> sections;
    if (!v8::metadata::readCatalogTabularSections(path, v8::base::fromUtf8(objectUtf8), &sections,
                                                  &error)) {
        printError(error);
        return 1;
    }
    printLine(u"Табличные части справочника «" + v8::base::fromUtf8(objectUtf8) + u"»: " +
              u16Number(static_cast<std::uint32_t>(sections.size())));
    for (const v8::metadata::TabularSectionResult& section : sections) {
        std::u16string header = u"  " + section.name;
        if (section.tableNumber != 0) {
            header += u" [VT" + u16Number(section.tableNumber) + u", " + section.tableName + u"]";
        }
        header += u", реквизитов: " +
                  u16Number(static_cast<std::uint32_t>(section.attributes.size()));
        printLine(header);
        for (const v8::metadata::AttributeResult& attribute : section.attributes) {
            std::u16string line = u"    " + attribute.name;
            while (line.size() < 30) {
                line += u' ';
            }
            line += attribute.typeText;
            if (!attribute.synonym.empty() && attribute.synonym != attribute.name) {
                line += u", синоним «" + attribute.synonym + u"»";
            }
            printLine(line);
        }
    }
    return 0;
}

int runOneCdDocumentTabulars(const std::filesystem::path& path,
                             const std::string& documentUtf8) {
    std::u16string error;
    std::vector<v8::metadata::DocumentTabularSectionInfo> sections;
    if (!v8::metadata::listDocumentTabularSections(path, v8::base::fromUtf8(documentUtf8),
                                                   &sections, &error)) {
        printError(error);
        return 1;
    }
    printLine(u"Табличные части документа «" + v8::base::fromUtf8(documentUtf8) + u"»: " +
              u16Number(static_cast<std::uint32_t>(sections.size())));
    for (const v8::metadata::DocumentTabularSectionInfo& section : sections) {
        std::u16string header = u"  " + section.name;
        if (section.tableNumber != 0) {
            header += u" [VT" + u16Number(section.tableNumber) + u", " + section.tableName + u"]";
        }
        header +=
            u", реквизитов: " + u16Number(static_cast<std::uint32_t>(section.attributes.size()));
        printLine(header);
        for (const v8::metadata::AttributeResult& attribute : section.attributes) {
            std::u16string line = u"    " + attribute.name;
            while (line.size() < 30) {
                line += u' ';
            }
            line += attribute.typeText;
            if (!attribute.synonym.empty() && attribute.synonym != attribute.name) {
                line += u", синоним «" + attribute.synonym + u"»";
            }
            printLine(line);
        }
    }
    return 0;
}

int runOneCdAddDocumentTabularSection(const std::filesystem::path& path,
                                      const v8::metadata::DocumentTabularSectionDraft& draft,
                                      const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::DocumentTabularSectionInfo result;
    if (!v8::metadata::addDocumentTabularSection(*editor, draft, &result, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    std::u16string line = u"Табличная часть «" + result.name + u"» документа «" +
                          draft.document + u"» создана";
    if (!result.tableName.empty()) {
        line += u", таблица " + result.tableName;
    }
    if (!result.attributes.empty()) {
        line += u", реквизитов: " +
                u16Number(static_cast<std::uint32_t>(result.attributes.size()));
    }
    printLine(line + u" (применено без платформы)");
    return 0;
}

int runOneCdDocumentTabularAttribute(const std::filesystem::path& path,
                                     const std::string& document, const std::string& section,
                                     const std::string& attribute, const std::string& mode,
                                     const std::string& newName, const std::string& type,
                                     const std::string& synonym, const std::string& comment,
                                     const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    const std::u16string document16 = v8::base::fromUtf8(document);
    const std::u16string section16 = v8::base::fromUtf8(section);
    const std::u16string attribute16 = v8::base::fromUtf8(attribute);
    if (mode == "remove") {
        if (!v8::metadata::removeDocumentTabularAttribute(*editor, document16, section16,
                                                          attribute16, &error)) {
            printError(error);
            return 1;
        }
        if (!editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит «" + attribute16 + u"» удалён из табличной части «" + section16 +
                  u"» (применено без платформы)");
        return 0;
    }
    if (mode == "add") {
        v8::metadata::DocumentAttributeDraft draft;
        std::u16string typeError;
        if (!fillDocumentAttributeType(type, &draft, &typeError)) {
            printError(typeError);
            return 2;
        }
        draft.document = document16;
        draft.name = attribute16;
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        v8::metadata::AttributeResult result;
        if (!v8::metadata::addDocumentTabularAttribute(*editor, document16, section16, draft,
                                                       &result, &error)) {
            printError(error);
            return 1;
        }
        if (!editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит «" + result.name + u"» (" + result.typeText +
                  u") добавлен в табличную часть «" + section16 + u"» (применено без платформы)");
        return 0;
    }
    v8::metadata::DocumentAttributeUpdate update;
    update.document = document16;
    update.name = attribute16;
    if (!newName.empty()) {
        update.newName = v8::base::fromUtf8(newName);
    }
    if (!type.empty()) {
        v8::metadata::DocumentAttributeDraft draft;
        std::u16string typeError;
        if (!fillDocumentAttributeType(type, &draft, &typeError)) {
            printError(typeError);
            return 2;
        }
        update.kind = draft.kind;
        update.length = draft.length;
        update.digits = draft.digits;
        update.fraction = draft.fraction;
        if (!draft.referenceName.empty()) {
            update.referenceName = draft.referenceName;
        }
    }
    if (!synonym.empty()) {
        update.synonym = v8::base::fromUtf8(synonym);
    }
    if (!comment.empty()) {
        update.comment = v8::base::fromUtf8(comment);
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::updateDocumentTabularAttribute(*editor, document16, section16, update,
                                                      &result, &error)) {
        printError(error);
        return 1;
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Реквизит «" + result.name + u"» (" + result.typeText +
              u") обновлён в табличной части «" + section16 + u"» (применено без платформы)");
    return 0;
}

int runOneCdAddAttribute(const std::filesystem::path& path, const std::string& objectUtf8,
                         const v8::metadata::CatalogAttributeDraft& draft,
                         const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::CatalogAttributeDraft local = draft;
    local.catalog = v8::base::fromUtf8(objectUtf8);
    v8::metadata::AttributeResult result;
    if (!v8::metadata::addCatalogAttribute(*editor, local, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    const int code = finishEditorWrite(*editor, options,
                                       u"Реквизит «" + result.name + u"» (" + result.typeText +
                                           u") записан в неприменённую конфигурацию.");
    if (code == 0 && !options.dryRun) {
        printLine(u"Примените конфигурацию в 1С: DESIGNER /UpdateDBCfg — платформа "
                  u"перестроит таблицу справочника.");
    }
    return code;
}

int runOneCdSetAttribute(const std::filesystem::path& path, const std::string& objectUtf8,
                         const v8::metadata::CatalogAttributeUpdate& update,
                         const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::CatalogAttributeUpdate local = update;
    local.catalog = v8::base::fromUtf8(objectUtf8);
    v8::metadata::AttributeResult result;
    if (!v8::metadata::updateCatalogAttribute(*editor, local, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    return finishEditorWrite(*editor, options,
                             u"Реквизит «" + result.name + u"» (" + result.typeText +
                                 u") записан в неприменённую конфигурацию.");
}

int runOneCdDeleteRow(const std::filesystem::path& path, const std::string& tableName,
                      std::uint32_t record, const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    if (!editor->deleteRecord(v8::base::fromUtf8(tableName), record, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    return finishEditorWrite(*editor, options,
                             u"Таблица " + v8::base::fromUtf8(tableName) + u": запись " +
                                 u16Number(record) + u" удалена.");
}

int runOneCdRepack(const std::filesystem::path& source,
                   const std::filesystem::path& target) {
    std::u16string error;
    if (!v8::storage::repackDatabase(source, target, false, &error)) {
        printError(error);
        return 1;
    }
    printLine(u"Файл пересобран: " + target.u16string());
    return 0;
}

int runOneCdInitConfig(const std::filesystem::path& path, const std::string& nameUtf8,
                       const std::string& uuidUtf8, const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ConfigurationDraft draft;
    draft.name = v8::base::fromUtf8(nameUtf8);
    draft.uuid = v8::base::fromUtf8(uuidUtf8);
    v8::metadata::ConfigurationWriteResult result;
    if (!v8::metadata::createInitialConfiguration(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    printLine(u"Создана конфигурация «" + result.name + u"»: файл " + result.uuid + u", язык " +
              result.languageUuid + u".");
    if (result.cachesReset != 0) {
        printLine(u"Кэши метаданных PARAMS сброшены (" + u16Number(result.cachesReset) +
                  u"): платформа пересоберёт их при следующем изменении структуры базы.");
    }
    return finishEditorWrite(*editor, options, u"Записано в " + path.u16string());
}

int runOneCdAddCatalog(const std::filesystem::path& path, const std::string& nameUtf8,
                       const std::string& uuidUtf8, bool stage,
                       const v8::storage::WriteOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::CatalogDraft draft;
    draft.name = v8::base::fromUtf8(nameUtf8);
    draft.uuid = v8::base::fromUtf8(uuidUtf8);
    v8::metadata::CatalogWriteResult result;
    if (!stage) {
        if (!v8::metadata::applyEmptyCatalog(*editor, draft, &result, &error)) {
            printError(error);
            editor->discard();
            return 1;
        }
        if (result.configurationCreated) {
            printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
        }
        printLine(u"Справочник «" + draft.name + u"»: файл " + result.uuid + u", таблица " +
                  result.tableName + u" (" + u16Number(result.tableNumber) + u" в DBNames).");
        if (result.cachesReset != 0) {
            printLine(u"Кэши метаданных PARAMS сброшены (" + u16Number(result.cachesReset) +
                      u"): платформа пересоберёт их при следующем изменении структуры базы.");
        }
        return finishEditorWrite(*editor, options, u"Записано в " + path.u16string());
    }
    if (!v8::metadata::addEmptyCatalog(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (result.configurationCreated) {
        printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
    }
    printLine(u"Справочник «" + draft.name + u"»: файл " + result.uuid +
              u" записан в неприменённую конфигурацию (CONFIGSAVE).");
    printLine(u"Примените её: 1cv8 DESIGNER /F <база> /UpdateDBCfg — платформа создаст "
              u"таблицы справочника.");
    return finishEditorWrite(*editor, options, u"Записано в " + path.u16string());
}

namespace {

bool parseScheduleInt(std::string_view text, int* value) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    if (text.empty() || text.size() > 9) {
        return false;
    }
    int result = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        result = result * 10 + (ch - '0');
    }
    *value = result;
    return true;
}

bool parseScheduleIntList(std::string_view text, std::vector<int>* values) {
    values->clear();
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t comma = text.find(',', start);
        const std::string_view part =
            text.substr(start, comma == std::string_view::npos ? std::string_view::npos
                                                               : comma - start);
        int value = 0;
        if (!parseScheduleInt(part, &value)) {
            return false;
        }
        values->push_back(value);
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return !values->empty();
}

/// Разбирает `--schedule <спецификация>` и короткие режимы `--daily`,
/// `--every`, `--weekly`, `--monthly`.  Спецификация: `every:<сек>`,
/// `daily[:ЧЧ:ММ]`, `weekly:<дни>[@ЧЧ:ММ]`, `monthly:<день>[@ЧЧ:ММ]`.
bool applyScheduledJobScheduleMode(std::string_view key, std::string_view value,
                                   v8::metadata::ScheduledJobSchedule* schedule,
                                   std::u16string* error) {
    std::string spec(value);
    if (key == "--daily") {
        spec = "daily:" + spec;
    } else if (key == "--every") {
        spec = "every:" + spec;
    } else if (key == "--weekly") {
        spec = "weekly:" + spec;
    } else if (key == "--monthly") {
        spec = "monthly:" + spec;
    }
    const auto fail = [&](const char* message) {
        *error = v8::base::fromUtf8(message);
        return false;
    };
    *schedule = v8::metadata::defaultScheduledJobSchedule();
    if (spec.rfind("every:", 0) == 0) {
        int seconds = 0;
        if (!parseScheduleInt(std::string_view(spec).substr(6), &seconds)) {
            return fail("После --every ожидается число секунд");
        }
        schedule->repeatPeriodInDay = seconds;
        return true;
    }
    if (spec == "daily" || spec.rfind("daily:", 0) == 0) {
        schedule->repeatPeriodInDay = 0;
        if (spec.size() > 6) {
            const std::u16string time = v8::base::fromUtf8(spec.substr(6));
            schedule->beginTime = time;
            schedule->endTime = time;
        }
        return true;
    }
    const auto splitAt = [](const std::string& text, char separator) {
        const std::size_t pos = text.find(separator);
        if (pos == std::string::npos) {
            return std::pair<std::string, std::string>{text, {}};
        }
        return std::pair<std::string, std::string>{text.substr(0, pos),
                                                   text.substr(pos + 1)};
    };
    if (spec.rfind("weekly:", 0) == 0) {
        const auto [days, time] = splitAt(spec.substr(7), '@');
        if (!parseScheduleIntList(days, &schedule->weekDays)) {
            return fail("После --weekly ожидается список дней недели через запятую");
        }
        schedule->repeatPeriodInDay = 0;
        if (!time.empty()) {
            schedule->beginTime = v8::base::fromUtf8(time);
            schedule->endTime = schedule->beginTime;
        }
        return true;
    }
    if (spec.rfind("monthly:", 0) == 0) {
        const auto [day, time] = splitAt(spec.substr(8), '@');
        int number = 0;
        if (!parseScheduleInt(day, &number) || number < 1 || number > 31) {
            return fail("После --monthly ожидается число месяца от 1 до 31");
        }
        schedule->dayInMonth = number;
        schedule->repeatPeriodInDay = 0;
        if (!time.empty()) {
            schedule->beginTime = v8::base::fromUtf8(time);
            schedule->endTime = schedule->beginTime;
        }
        return true;
    }
    return fail("Расписание: ожидается every:<сек>, daily[:ЧЧ:ММ], "
                "weekly:<дни>[@ЧЧ:ММ] или monthly:<день>[@ЧЧ:ММ]");
}

/// Разбирает отдельное поле расписания.  Возвращает false, если ключ не про
/// расписание (ошибка при этом пустая), и выставляет error на плохом значении.
bool applyScheduledJobScheduleField(const std::string& key, const std::string& raw,
                                    v8::metadata::ScheduledJobSchedule* schedule,
                                    std::u16string* error, bool* badValue) {
    *badValue = false;
    const std::u16string value = v8::base::fromUtf8(raw);
    if (key == "--begin-date") {
        schedule->beginDate = value;
    } else if (key == "--end-date") {
        schedule->endDate = value;
    } else if (key == "--begin-time") {
        schedule->beginTime = value;
    } else if (key == "--end-time") {
        schedule->endTime = value;
    } else if (key == "--completion-time") {
        schedule->completionTime = value;
    } else if (key == "--weekdays") {
        if (!parseScheduleIntList(raw, &schedule->weekDays)) {
            *error = u"Список дней недели должен состоять из чисел 1..7 через запятую";
            *badValue = true;
        }
    } else if (key == "--months") {
        if (!parseScheduleIntList(raw, &schedule->months)) {
            *error = u"Список месяцев должен состоять из чисел 1..12 через запятую";
            *badValue = true;
        }
    } else {
        int* target = nullptr;
        if (key == "--completion-interval") {
            target = &schedule->completionInterval;
        } else if (key == "--repeat") {
            target = &schedule->repeatPeriodInDay;
        } else if (key == "--repeat-pause") {
            target = &schedule->repeatPause;
        } else if (key == "--day-in-month") {
            target = &schedule->dayInMonth;
        } else if (key == "--weekday-in-month") {
            target = &schedule->weekDayInMonth;
        } else if (key == "--weeks-period") {
            target = &schedule->weeksPeriod;
        } else if (key == "--days-repeat-period") {
            target = &schedule->daysRepeatPeriod;
        }
        if (target == nullptr) {
            return false;
        }
        int number = 0;
        if (!parseScheduleInt(raw, &number)) {
            *error = u"Для «" + v8::base::fromUtf8(key) + u"» ожидается целое число";
            *badValue = true;
            return true;
        }
        *target = number;
    }
    return true;
}

bool isScheduledJobScheduleMode(const std::string& key) {
    return key == "--schedule" || key == "--daily" || key == "--every" ||
           key == "--weekly" || key == "--monthly";
}

} // namespace

/// Общие команды видов объектов: список, карточка, создание, правка и удаление
/// через движок видов (ADR-0103).  Вид задаётся EDT-именем (`CommandGroup`) или
/// русским заголовком («Группы команд»).
int runObjectKindCommand(const std::string& subcommand,
                         const std::vector<std::string>& args,
                         const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 4) {
        printError(u"Не указан файл базы.");
        return 2;
    }
    const std::filesystem::path& basePath = paths[3];
    std::u16string error;
    if (subcommand == "objects") {
        std::u16string kind;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--kind" && i + 1 < args.size()) {
                kind = v8::base::fromUtf8(args[++i]);
            } else if (args[i].rfind("--kind=", 0) == 0) {
                kind = v8::base::fromUtf8(args[i].substr(7));
            } else if (args[i].rfind("--", 0) != 0 && kind.empty()) {
                kind = v8::base::fromUtf8(args[i]);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        std::vector<v8::metadata::ObjectInfo> objects;
        if (kind.empty()) {
            for (const v8::metadata::ObjectKindInfo& info : v8::metadata::objectKinds()) {
                std::vector<v8::metadata::ObjectInfo> list;
                if (!v8::metadata::listObjects(basePath, info.id, &list, &error)) {
                    printError(error);
                    return 1;
                }
                objects.insert(objects.end(), std::make_move_iterator(list.begin()),
                               std::make_move_iterator(list.end()));
            }
        } else if (!v8::metadata::listObjects(basePath, kind, &objects, &error)) {
            printError(error);
            return 1;
        }
        if (objects.empty()) {
            printLine(u"Объектов нет");
            return 0;
        }
        printLine(padRight(u"Вид", 28) + padRight(u"Имя", 32) + padRight(u"Синоним", 28) +
                  u"UUID");
        for (const v8::metadata::ObjectInfo& object : objects) {
            printLine(padRight(object.kind, 28) + padRight(object.name, 32) +
                      padRight(object.synonym, 28) + object.uuid);
        }
        return 0;
    }
    if (args.size() < 6) {
        printError(u"Использование: v8tool 1cd " + v8::base::fromUtf8(subcommand) +
                   u" <база> <вид> <имя>");
        return 2;
    }
    const std::u16string kind = v8::base::fromUtf8(args[4]);
    const std::u16string name = v8::base::fromUtf8(args[5]);
    if (subcommand == "object") {
        v8::metadata::ObjectInfo info;
        std::u16string rawText;
        if (!v8::metadata::readObject(basePath, kind, name, &info, &error, &rawText)) {
            printError(error);
            return 1;
        }
        printLine(u"Вид:        " + info.kind);
        printLine(u"Имя:        " + info.name);
        printLine(u"Синоним:    " + info.synonym);
        printLine(u"Комментарий:" + std::u16string(info.comment.empty() ? u"" : u" ") +
                  info.comment);
        printLine(u"UUID:       " + info.uuid);
        if (!info.properties.empty()) {
            const std::vector<v8::metadata::ObjectPropertyInfo> properties =
                v8::metadata::objectKindProperties(info.kind);
            printLine(u"Свойства:");
            for (const auto& [key, value] : info.properties) {
                std::u16string caption = key;
                std::u16string shown = value;
                for (const v8::metadata::ObjectPropertyInfo& property : properties) {
                    if (!v8::base::equalsIgnoreCase(property.key, key)) {
                        continue;
                    }
                    caption = property.title;
                    for (const v8::metadata::ObjectPropertyValue& candidate : property.values) {
                        if (candidate.number == value) {
                            shown = candidate.name + u" (" + value + u")";
                            break;
                        }
                    }
                    break;
                }
                printLine(u"  " + caption + u": " + shown);
            }
        }
        // Значения перечисления лежат в описателе, но показываются отдельным
        // списком — по нему видно и порядок, и синонимы (ADR-0112).
        if (v8::metadata::objectKindHasValues(info.kind)) {
            std::vector<v8::metadata::ObjectValueInfo> values;
            if (!v8::metadata::listObjectValues(basePath, info.kind, info.name, &values, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Значения:");
            if (values.empty()) {
                printLine(u"  (нет)");
            }
            for (const v8::metadata::ObjectValueInfo& value : values) {
                std::u16string line = u"  " + value.name;
                if (!value.synonym.empty()) {
                    line += u" — " + value.synonym;
                }
                if (!value.comment.empty()) {
                    line += u" (" + value.comment + u")";
                }
                printLine(line);
            }
        }
        const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
            v8::metadata::objectKindPayloads(info.kind);
        if (!payloads.empty()) {
            printLine(u"Payload:");
            for (const v8::metadata::ObjectPayloadInfo& payload : payloads) {
                std::u16string payloadError;
                std::u16string status = u"нет";
                const bool binary = payload.kind == v8::metadata::ObjectPayloadKind::Binary ||
                                    payload.kind == v8::metadata::ObjectPayloadKind::Picture ||
                                    payload.kind == v8::metadata::ObjectPayloadKind::Raw;
                if (binary) {
                    std::vector<std::uint8_t> bytes;
                    if (v8::metadata::readObjectPayloadBytes(basePath, info.kind, info.name,
                                                             payload.suffix, &bytes, &payloadError) &&
                        !bytes.empty()) {
                        status = u"есть, " +
                                 u16Number(static_cast<std::uint64_t>(bytes.size())) + u" байт";
                    }
                } else {
                    std::u16string text;
                    if (v8::metadata::readObjectPayload(basePath, info.kind, info.name,
                                                        payload.suffix, &text, &payloadError) &&
                        !text.empty()) {
                        status = u"есть";
                    }
                }
                printLine(u"  " + payload.suffix + u" (" + payload.title + u"): " + status);
            }
        }
        printLine(u"Описатель:  " + rawText);
        return 0;
    }

    v8::storage::WriteOptions options;
    v8::metadata::ObjectDraft draft;
    v8::metadata::ObjectUpdate update;
    if (subcommand == "addobject" || subcommand == "setobject") {
        draft.kind = kind;
        draft.name = name;
        update.kind = kind;
        update.name = name;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const std::string& arg = args[i];
            const bool takesValue = arg == "--synonym" || arg == "--comment" ||
                                    arg == "--new-name" || arg == "--uuid" ||
                                    arg == "--property" || arg == "--value";
            if (takesValue) {
                if (i + 1 >= args.size()) {
                    printError(u"Не указано значение параметра " + v8::base::fromUtf8(arg));
                    return 2;
                }
                const std::u16string value = v8::base::fromUtf8(args[++i]);
                if (arg == "--synonym") {
                    if (subcommand == "addobject") {
                        draft.synonym = value;
                    } else {
                        update.synonym = value;
                    }
                } else if (arg == "--comment") {
                    if (subcommand == "addobject") {
                        draft.comment = value;
                    } else {
                        update.comment = value;
                    }
                } else if (arg == "--new-name") {
                    update.newName = value;
                } else if (arg == "--uuid") {
                    draft.uuid = value;
                } else if (arg == "--value") {
                    // Значения перечисления пишутся вместе с описателем (ADR-0112).
                    if (subcommand != "addobject") {
                        printError(u"Параметр --value принимается только при создании: "
                                   u"значение правит addvalue");
                        return 2;
                    }
                    v8::metadata::ObjectValueInfo item;
                    item.name = value;
                    draft.values.push_back(std::move(item));
                } else {
                    const std::size_t equal = value.find(u'=');
                    if (equal == std::u16string::npos || equal == 0) {
                        printError(u"Свойство задаётся как ключ=значение, например "
                                   u"category=8");
                        return 2;
                    }
                    if (subcommand == "addobject") {
                        draft.properties.emplace_back(value.substr(0, equal),
                                                      value.substr(equal + 1));
                    } else {
                        update.properties.emplace_back(value.substr(0, equal),
                                                       value.substr(equal + 1));
                    }
                }
                continue;
            }
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        if (subcommand == "setobject" && !update.newName.has_value() &&
            !update.synonym.has_value() && !update.comment.has_value() &&
            update.properties.empty()) {
            printError(u"Не указано, что менять: --new-name, --synonym, --comment "
                       u"или --property");
            return 2;
        }
    }

    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    if (subcommand == "addobject") {
        v8::metadata::ObjectResult result;
        if (!v8::metadata::addObject(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (options.dryRun) {
            printLine(u"Проверка пройдена, файл не изменён: «" + result.name + u"»");
        } else {
            printLine(u"«" + result.name + u"» создан: " + result.uuid);
        }
        return 0;
    }
    if (subcommand == "setobject") {
        v8::metadata::ObjectResult result;
        if (!v8::metadata::updateObject(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (options.dryRun) {
            printLine(u"Проверка пройдена, файл не изменён: «" + result.name + u"»");
        } else {
            printLine(u"«" + result.name + u"» сохранён");
        }
        return 0;
    }
    if (!v8::metadata::removeObject(*editor, kind, name, &error) ||
        !editor->save(&error)) {
        printError(error);
        return 1;
    }
    if (options.dryRun) {
        printLine(u"Проверка пройдена, файл не изменён: «" + name + u"»");
    } else {
        printLine(u"«" + name + u"» удалён");
    }
    return 0;
}

namespace {

/// Записывает значения объекта и печатает итог; `--dry-run` файл не меняет.
int saveObjectValues(const std::filesystem::path& basePath, std::u16string_view kind,
                     std::u16string_view object,
                     const std::vector<v8::metadata::ObjectValueInfo>& values,
                     const v8::storage::WriteOptions& options, std::u16string_view done) {
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::writeObjectValues(*editor, kind, object, values, &result, &error) ||
        !editor->save(&error)) {
        printError(error);
        return 1;
    }
    if (options.dryRun) {
        printLine(u"Проверка пройдена, файл не изменён: «" + std::u16string(object) + u"»");
    } else {
        printLine(u"«" + std::u16string(object) + u"»: " + std::u16string(done));
    }
    return 0;
}

/// Регистры сведений (ADR-0118): список, поля и создание с измерениями и
/// ресурсами.  Периодичность задаётся именем платформы (`Nonperiodical`,
/// `Day`, …) или числом 0..7.
int runInformationRegisterFields(const std::filesystem::path& basePath,
                                 const std::string& nameUtf8) {
    v8::metadata::ObjectInfo info;
    std::u16string error;
    if (!v8::metadata::readObject(basePath, u"InformationRegister",
                                  v8::base::fromUtf8(nameUtf8), &info, &error)) {
        printError(error);
        return 1;
    }
    if (info.fields.empty()) {
        printLine(u"Полей нет");
        return 0;
    }
    printLine(padRight(u"Вид", 14) + padRight(u"Имя", 24) + padRight(u"Тип", 20) +
              padRight(u"Синоним", 24) + u"UUID");
    for (const v8::metadata::InformationRegisterFieldInfo& field : info.fields) {
        const std::u16string kind = field.kind == v8::metadata::InformationRegisterFieldKind::Dimension
                                        ? u"Измерение"
                                        : u"Ресурс";
        printLine(padRight(kind, 14) + padRight(field.name, 24) + padRight(field.typeText, 20) +
                  padRight(field.synonym, 24) + field.uuid);
    }
    return 0;
}

int runAddInformationRegister(const std::filesystem::path& basePath, const std::string& nameUtf8,
                              const std::vector<std::string>& args,
                              v8::storage::WriteOptions options) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"InformationRegister";
    draft.name = v8::base::fromUtf8(nameUtf8);
    std::u16string periodicity = u"0";
    std::u16string error;
    const auto addField = [&](const std::string& spec, bool resource) {
        const std::size_t colon = spec.find(':');
        if (colon == std::string::npos) {
            error = u"Поле задаётся как <имя:тип>, например Валюта:ref:Catalog.Валюты";
            return false;
        }
        v8::metadata::InformationRegisterFieldDraft field;
        field.kind = resource ? v8::metadata::InformationRegisterFieldKind::Resource
                              : v8::metadata::InformationRegisterFieldKind::Dimension;
        field.name = v8::base::fromUtf8(spec.substr(0, colon));
        v8::metadata::CatalogAttributeDraft parsed;
        if (!parseAttributeType(spec.substr(colon + 1), &parsed, &error)) {
            return false;
        }
        field.attributeKind = parsed.kind;
        field.length = parsed.length;
        field.digits = parsed.digits;
        field.fraction = parsed.fraction;
        field.referenceName = parsed.referenceName;
        draft.fields.push_back(std::move(field));
        return true;
    };
    const auto periodicityNumber = [](const std::u16string& value) -> std::optional<std::uint32_t> {
        if (value.size() == 1 && value[0] >= u'0' && value[0] <= u'7') {
            return static_cast<std::uint32_t>(value[0] - u'0');
        }
        const std::pair<const char16_t*, std::uint32_t> known[] = {
            {u"Nonperiodical", 0}, {u"Second", 1}, {u"Minute", 2}, {u"Hour", 3},
            {u"Day", 4},           {u"Month", 5},  {u"Quarter", 6}, {u"Year", 7},
        };
        for (const auto& [name, number] : known) {
            if (v8::base::equalsIgnoreCase(name, value)) {
                return number;
            }
        }
        return std::nullopt;
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto takeValue = [&](const char* flag, std::string& value) {
            const std::string key(flag);
            if (args[i] == key && i + 1 < args.size()) {
                value = args[++i];
                return true;
            }
            if (args[i].rfind(key + "=", 0) == 0) {
                value = args[i].substr(key.size() + 1);
                return true;
            }
            return false;
        };
        std::string value;
        if (takeValue("--dimension", value)) {
            if (!addField(value, false)) {
                printError(error);
                return 2;
            }
        } else if (takeValue("--resource", value)) {
            if (!addField(value, true)) {
                printError(error);
                return 2;
            }
        } else if (takeValue("--synonym", value)) {
            draft.synonym = v8::base::fromUtf8(value);
        } else if (takeValue("--comment", value)) {
            draft.comment = v8::base::fromUtf8(value);
        } else if (takeValue("--periodicity", value)) {
            const std::optional<std::uint32_t> number =
                periodicityNumber(v8::base::fromUtf8(value));
            if (!number.has_value()) {
                printError(u"Неизвестная периодичность: " + v8::base::fromUtf8(value));
                return 2;
            }
            periodicity = v8::base::fromUtf8(std::to_string(*number));
        } else if (args[i] == "--dry-run") {
            options.dryRun = true;
        } else if (args[i] == "--no-backup") {
            options.backup = false;
        } else {
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
    }
    if (draft.fields.empty()) {
        printError(u"Регистр без полей платформа не принимает: укажите --dimension <имя:тип> "
                   u"или --resource <имя:тип>");
        return 2;
    }
    if (std::none_of(draft.fields.begin(), draft.fields.end(),
                     [](const v8::metadata::InformationRegisterFieldDraft& field) {
                         return field.kind ==
                                v8::metadata::InformationRegisterFieldKind::Dimension;
                     })) {
        printError(u"Регистр сведений без измерений платформа не принимает: укажите "
                   u"--dimension <имя:тип>");
        return 2;
    }
    const bool periodic = periodicity != u"0";
    draft.properties.emplace_back(u"PERIODICITY", periodicity);
    draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
    draft.properties.emplace_back(u"MAINFILTER", periodic ? u"1" : u"0");
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::addObject(*editor, draft, &result, &error) || !editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Регистр сведений «" + result.name + u"» создан" +
              (options.dryRun ? u" (проверка, файл не изменён)" : u""));
    return 0;
}

/// Регистры накопления (ADR-0119): список, поля и создание с измерениями,
/// ресурсами и документом-регистратором.  Вид задаётся именем платформы
/// (`Balance`, `Turnovers`) или числом 0/1.
int runAccumulationRegisterFields(const std::filesystem::path& basePath,
                                  const std::string& nameUtf8) {
    v8::metadata::ObjectInfo info;
    std::u16string error;
    if (!v8::metadata::readObject(basePath, u"AccumulationRegister",
                                  v8::base::fromUtf8(nameUtf8), &info, &error)) {
        printError(error);
        return 1;
    }
    if (info.fields.empty()) {
        printLine(u"Полей нет");
        return 0;
    }
    printLine(padRight(u"Вид", 14) + padRight(u"Имя", 24) + padRight(u"Тип", 20) +
              padRight(u"Синоним", 24) + u"UUID");
    for (const v8::metadata::AccumulationRegisterFieldInfo& field : info.fields) {
        const std::u16string kind =
            field.kind == v8::metadata::InformationRegisterFieldKind::Dimension ? u"Измерение"
                                                                               : u"Ресурс";
        printLine(padRight(kind, 14) + padRight(field.name, 24) + padRight(field.typeText, 20) +
                  padRight(field.synonym, 24) + field.uuid);
    }
    return 0;
}

int runAddAccumulationRegister(const std::filesystem::path& basePath,
                               const std::string& nameUtf8,
                               const std::vector<std::string>& args,
                               v8::storage::WriteOptions options) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"AccumulationRegister";
    draft.name = v8::base::fromUtf8(nameUtf8);
    std::u16string registerKind = u"0";
    std::u16string error;
    const auto addField = [&](const std::string& spec, bool resource) {
        const std::size_t colon = spec.find(':');
        if (colon == std::string::npos) {
            error = u"Поле задаётся как <имя:тип>, например Номенклатура:ref:Catalog.Товары";
            return false;
        }
        v8::metadata::AccumulationRegisterFieldDraft field;
        field.kind = resource ? v8::metadata::InformationRegisterFieldKind::Resource
                              : v8::metadata::InformationRegisterFieldKind::Dimension;
        field.name = v8::base::fromUtf8(spec.substr(0, colon));
        v8::metadata::CatalogAttributeDraft parsed;
        if (!parseAttributeType(spec.substr(colon + 1), &parsed, &error)) {
            return false;
        }
        field.attributeKind = parsed.kind;
        field.length = parsed.length;
        field.digits = parsed.digits;
        field.fraction = parsed.fraction;
        field.referenceName = parsed.referenceName;
        draft.fields.push_back(std::move(field));
        return true;
    };
    const auto kindNumber = [](const std::u16string& value) -> std::optional<std::uint32_t> {
        const std::u16string trimmed = v8::base::trim(value);
        if (trimmed.size() == 1 && trimmed[0] >= u'0' && trimmed[0] <= u'1') {
            return static_cast<std::uint32_t>(trimmed[0] - u'0');
        }
        if (v8::base::equalsIgnoreCase(trimmed, u"Balance")) {
            return 0;
        }
        if (v8::base::equalsIgnoreCase(trimmed, u"Turnovers") ||
            v8::base::equalsIgnoreCase(trimmed, u"Обороты")) {
            return 1;
        }
        return std::nullopt;
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto takeValue = [&](const char* flag, std::string& value) {
            const std::string key(flag);
            if (args[i] == key && i + 1 < args.size()) {
                value = args[++i];
                return true;
            }
            if (args[i].rfind(key + "=", 0) == 0) {
                value = args[i].substr(key.size() + 1);
                return true;
            }
            return false;
        };
        std::string value;
        if (takeValue("--dimension", value)) {
            if (!addField(value, false)) {
                printError(error);
                return 2;
            }
        } else if (takeValue("--resource", value)) {
            if (!addField(value, true)) {
                printError(error);
                return 2;
            }
        } else if (takeValue("--recorder", value)) {
            draft.recorder = v8::base::fromUtf8(value);
        } else if (takeValue("--kind", value)) {
            const std::optional<std::uint32_t> number = kindNumber(v8::base::fromUtf8(value));
            if (!number.has_value()) {
                printError(u"Неизвестный вид регистра: " + v8::base::fromUtf8(value));
                return 2;
            }
            registerKind = *number == 1 ? u"1" : u"0";
        } else if (takeValue("--synonym", value)) {
            draft.synonym = v8::base::fromUtf8(value);
        } else if (takeValue("--comment", value)) {
            draft.comment = v8::base::fromUtf8(value);
        } else if (args[i] == "--dry-run") {
            options.dryRun = true;
        } else if (args[i] == "--no-backup") {
            options.backup = false;
        } else {
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
    }
    if (std::none_of(draft.fields.begin(), draft.fields.end(),
                     [](const v8::metadata::AccumulationRegisterFieldDraft& field) {
                         return field.kind ==
                                v8::metadata::InformationRegisterFieldKind::Resource;
                     })) {
        printError(u"Регистр накопления без ресурсов платформа не принимает: укажите "
                   u"--resource <имя:тип>");
        return 2;
    }
    if (draft.recorder.empty()) {
        printError(u"Укажите документ-регистратор: --recorder <Документ>");
        return 2;
    }
    draft.properties.emplace_back(u"REGISTERTYPE", registerKind);
    draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
    draft.properties.emplace_back(u"HELP", u"1");
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::addObject(*editor, draft, &result, &error) || !editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Регистр накопления «" + result.name + u"» создан" +
              (options.dryRun ? u" (проверка, файл не изменён)" : u""));
    return 0;
}

/// Регистры бухгалтерии (ADR-0121): список, поля и создание с планом счетов,
/// документом-регистратором, измерениями, ресурсами и настройками.
int runAccountingRegisterFields(const std::filesystem::path& basePath,
                                const std::string& nameUtf8) {
    v8::metadata::ObjectInfo info;
    std::u16string error;
    if (!v8::metadata::readObject(basePath, u"AccountingRegister",
                                  v8::base::fromUtf8(nameUtf8), &info, &error)) {
        printError(error);
        return 1;
    }
    if (info.properties.empty()) {
        printLine(u"Настроек нет");
    } else {
        printLine(u"Настройки:");
        for (const auto& [key, value] : info.properties) {
            printLine(u"  " + key + u": " + value);
        }
    }
    if (info.fields.empty()) {
        printLine(u"Полей нет");
        return 0;
    }
    printLine(padRight(u"Вид", 14) + padRight(u"Имя", 24) + padRight(u"Тип", 20) +
              padRight(u"Синоним", 24) + u"UUID");
    for (const v8::metadata::AccountingRegisterFieldInfo& field : info.fields) {
        const std::u16string kind =
            field.kind == v8::metadata::InformationRegisterFieldKind::Dimension ? u"Измерение"
                                                                               : u"Ресурс";
        printLine(padRight(kind, 14) + padRight(field.name, 24) + padRight(field.typeText, 20) +
                  padRight(field.synonym, 24) + field.uuid);
    }
    return 0;
}

int runAddChartOfCharacteristicTypes(const std::filesystem::path& basePath,
                                     const std::string& nameUtf8,
                                     const std::vector<std::string>& args,
                                     v8::storage::WriteOptions options) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"ChartOfCharacteristicTypes";
    draft.name = v8::base::fromUtf8(nameUtf8);
    std::u16string error;
    std::u16string codeLength = u"9";
    std::u16string descriptionLength = u"25";
    bool hierarchical = false;
    std::u16string typeValue;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto takeValue = [&](const char* flag, std::string& value) {
            const std::string key(flag);
            if (args[i] == key && i + 1 < args.size()) {
                value = args[++i];
                return true;
            }
            if (args[i].rfind(key + "=", 0) == 0) {
                value = args[i].substr(key.size() + 1);
                return true;
            }
            return false;
        };
        std::string value;
        if (takeValue("--code-length", value)) {
            codeLength = v8::base::fromUtf8(value);
        } else if (takeValue("--description-length", value)) {
            descriptionLength = v8::base::fromUtf8(value);
        } else if (takeValue("--type", value)) {
            typeValue = v8::base::fromUtf8(value);
        } else if (takeValue("--synonym", value)) {
            draft.synonym = v8::base::fromUtf8(value);
        } else if (takeValue("--comment", value)) {
            draft.comment = v8::base::fromUtf8(value);
        } else if (args[i] == "--hierarchical") {
            hierarchical = true;
        } else if (args[i] == "--dry-run") {
            options.dryRun = true;
        } else if (args[i] == "--no-backup") {
            options.backup = false;
        } else {
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
    }
    draft.properties.emplace_back(u"CODELENGTH", codeLength);
    draft.properties.emplace_back(u"DESCRIPTIONLENGTH", descriptionLength);
    draft.properties.emplace_back(u"HIERARCHICAL", hierarchical ? u"1" : u"0");
    if (!typeValue.empty()) {
        draft.properties.emplace_back(u"TYPE", typeValue);
    }
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::addObject(*editor, draft, &result, &error) || !editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"План видов характеристик «" + result.name + u"» создан" +
              (options.dryRun ? u" (проверка, файл не изменён)" : u""));
    return 0;
}

int runAddAccountingRegister(const std::filesystem::path& basePath,
                             const std::string& nameUtf8,
                             const std::vector<std::string>& args,
                             v8::storage::WriteOptions options) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"AccountingRegister";
    draft.name = v8::base::fromUtf8(nameUtf8);
    std::u16string error;
    std::u16string chart;
    bool correspondence = false;
    bool totalsSplitting = false;
    std::u16string periodAdjustment = u"1";
    std::u16string dataLock = u"Automatic";
    std::u16string fullTextSearch = u"Use";
    const auto addField = [&](const std::string& spec, bool resource) {
        const std::size_t colon = spec.find(':');
        if (colon == std::string::npos) {
            error = u"Поле задаётся как <имя:тип>, например Сумма:number:15:2";
            return false;
        }
        v8::metadata::AccountingRegisterFieldDraft field;
        field.kind = resource ? v8::metadata::InformationRegisterFieldKind::Resource
                              : v8::metadata::InformationRegisterFieldKind::Dimension;
        field.name = v8::base::fromUtf8(spec.substr(0, colon));
        v8::metadata::CatalogAttributeDraft parsed;
        if (!parseAttributeType(spec.substr(colon + 1), &parsed, &error)) {
            return false;
        }
        field.attributeKind = parsed.kind;
        field.length = parsed.length;
        field.digits = parsed.digits;
        field.fraction = parsed.fraction;
        field.referenceName = parsed.referenceName;
        draft.fields.push_back(std::move(field));
        return true;
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto takeValue = [&](const char* flag, std::string& value) {
            const std::string key(flag);
            if (args[i] == key && i + 1 < args.size()) {
                value = args[++i];
                return true;
            }
            if (args[i].rfind(key + "=", 0) == 0) {
                value = args[i].substr(key.size() + 1);
                return true;
            }
            return false;
        };
        std::string value;
        if (takeValue("--dimension", value)) {
            if (!addField(value, false)) {
                printError(error);
                return 2;
            }
        } else if (takeValue("--resource", value)) {
            if (!addField(value, true)) {
                printError(error);
                return 2;
            }
        } else if (takeValue("--chart", value)) {
            chart = v8::base::fromUtf8(value);
        } else if (takeValue("--recorder", value)) {
            draft.recorder = v8::base::fromUtf8(value);
        } else if (takeValue("--period-adjustment", value)) {
            periodAdjustment = v8::base::fromUtf8(value);
        } else if (takeValue("--lock", value)) {
            dataLock = v8::base::fromUtf8(value);
        } else if (takeValue("--full-text-search", value)) {
            fullTextSearch = v8::base::fromUtf8(value);
        } else if (args[i] == "--correspondence") {
            correspondence = true;
        } else if (args[i] == "--totals-splitting") {
            totalsSplitting = true;
        } else if (takeValue("--synonym", value)) {
            draft.synonym = v8::base::fromUtf8(value);
        } else if (takeValue("--comment", value)) {
            draft.comment = v8::base::fromUtf8(value);
        } else if (args[i] == "--dry-run") {
            options.dryRun = true;
        } else if (args[i] == "--no-backup") {
            options.backup = false;
        } else {
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
    }
    if (chart.empty()) {
        printError(u"Укажите план счетов: --chart <План счетов>");
        return 2;
    }
    if (draft.recorder.empty()) {
        printError(u"Укажите документ-регистратор: --recorder <Документ>");
        return 2;
    }
    if (std::none_of(draft.fields.begin(), draft.fields.end(),
                     [](const v8::metadata::AccountingRegisterFieldDraft& field) {
                         return field.kind ==
                                v8::metadata::InformationRegisterFieldKind::Resource;
                     })) {
        printError(u"Регистр бухгалтерии без ресурсов платформа не принимает: укажите "
                   u"--resource <имя:тип>");
        return 2;
    }
    std::u16string chartPath = chart;
    if (chartPath.find(u'.') == std::u16string::npos) {
        chartPath = u"ChartOfAccounts." + chartPath;
    }
    draft.properties.emplace_back(u"CHARTOFACCOUNTS", chartPath);
    draft.properties.emplace_back(u"CORRESPONDENCE", correspondence ? u"1" : u"0");
    draft.properties.emplace_back(u"TOTALSSPLITTING", totalsSplitting ? u"1" : u"0");
    draft.properties.emplace_back(u"DATALOCK", dataLock);
    draft.properties.emplace_back(u"FULLTEXTSEARCH", fullTextSearch);
    draft.properties.emplace_back(u"PERIODADJUSTMENT", periodAdjustment);
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::addObject(*editor, draft, &result, &error) || !editor->save(&error)) {
        printError(error);
        return 1;
    }
    printLine(u"Регистр бухгалтерии «" + result.name + u"» создан" +
              (options.dryRun ? u" (проверка, файл не изменён)" : u""));
    return 0;
}

} // namespace

/// Значения вида, у которого коллекция значений лежит в описателе
/// (перечисление, ADR-0112): список, добавление, правка, удаление и перенос.
int runObjectValueCommand(const std::string& subcommand, const std::vector<std::string>& args,
                          const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 4) {
        printError(u"Не указан файл базы.");
        return 2;
    }
    const std::filesystem::path& basePath = paths[3];
    if (args.size() < 6) {
        printError(u"Использование: v8tool 1cd " + v8::base::fromUtf8(subcommand) +
                   u" <база> <вид> <имя> [значение]");
        return 2;
    }
    const std::u16string kind = v8::base::fromUtf8(args[4]);
    const std::u16string object = v8::base::fromUtf8(args[5]);
    std::u16string error;
    std::vector<v8::metadata::ObjectValueInfo> values;
    if (!v8::metadata::listObjectValues(basePath, kind, object, &values, &error)) {
        printError(error);
        return 1;
    }
    if (subcommand != "values" && !v8::metadata::objectKindHasValues(kind)) {
        printError(u"У вида «" + kind + u"» нет значений: значения правятся только у вида, "
                   u"в описателе которого есть их коллекция (перечисление)");
        return 1;
    }
    if (subcommand == "values") {
        if (args.size() > 6) {
            printError(u"Лишний параметр: " + v8::base::fromUtf8(args[6]));
            return 2;
        }
        if (values.empty()) {
            printLine(u"Значений нет");
            return 0;
        }
        printLine(padRight(u"Имя", 30) + padRight(u"Синоним", 30) +
                  padRight(u"Комментарий", 30) + u"UUID");
        for (const v8::metadata::ObjectValueInfo& value : values) {
            printLine(padRight(value.name, 30) + padRight(value.synonym, 30) +
                      padRight(value.comment, 30) + value.uuid);
        }
        return 0;
    }
    if (subcommand == "addvalue") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd addvalue <база> <вид> <имя> <значение>"
                       u" [--synonym <текст>] [--comment <текст>] [--uuid <uuid>]"
                       u" (--dry-run, --no-backup)");
            return 2;
        }
        v8::metadata::ObjectValueInfo value;
        value.name = v8::base::fromUtf8(args[6]);
        v8::storage::WriteOptions options;
        for (std::size_t i = 7; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            if (arg != "--synonym" && arg != "--comment" && arg != "--uuid") {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
            if (i + 1 >= args.size()) {
                printError(u"Не указано значение параметра " + v8::base::fromUtf8(arg));
                return 2;
            }
            const std::u16string text = v8::base::fromUtf8(args[++i]);
            if (arg == "--synonym") {
                value.synonym = text;
            } else if (arg == "--comment") {
                value.comment = text;
            } else {
                value.uuid = text;
            }
        }
        values.push_back(std::move(value));
        return saveObjectValues(basePath, kind, object, values, options, u"значение добавлено");
    }
    if (args.size() < 7) {
        printError(u"Не указано значение.");
        return 2;
    }
    const std::u16string wanted = v8::base::fromUtf8(args[6]);
    v8::metadata::ObjectValueInfo* found = nullptr;
    for (v8::metadata::ObjectValueInfo& value : values) {
        if (v8::base::equalsIgnoreCase(value.name, wanted)) {
            found = &value;
            break;
        }
    }
    if (found == nullptr) {
        printError(u"Значение «" + wanted + u"» не найдено у объекта «" + object + u"»");
        return 1;
    }
    if (subcommand == "removevalue") {
        v8::storage::WriteOptions options;
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        values.erase(values.begin() + std::ptrdiff_t(found - values.data()));
        return saveObjectValues(basePath, kind, object, values, options, u"значение удалено");
    }
    if (subcommand == "movevalue") {
        if (args.size() < 8) {
            printError(u"Использование: v8tool 1cd movevalue <база> <вид> <имя> <значение> "
                       u"<позиция>");
            return 2;
        }
        std::size_t position = 0;
        for (const char ch : args[7]) {
            if (ch < '0' || ch > '9') {
                position = 0;
                break;
            }
            position = position * 10 + static_cast<std::size_t>(ch - '0');
        }
        if (position == 0 || position > values.size()) {
            printError(u"Позиция значения — от 1 до " +
                       u16Number(static_cast<std::uint64_t>(values.size())));
            return 2;
        }
        v8::storage::WriteOptions options;
        for (std::size_t i = 8; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        const auto from = std::ptrdiff_t(found - values.data());
        const v8::metadata::ObjectValueInfo moved = *found;
        values.erase(values.begin() + from);
        values.insert(values.begin() + std::ptrdiff_t(position - 1), moved);
        return saveObjectValues(basePath, kind, object, values, options, u"значение перенесено");
    }
    if (subcommand == "setvalue") {
        v8::metadata::ObjectValueInfo updated = *found;
        v8::storage::WriteOptions options;
        bool changed = false;
        for (std::size_t i = 7; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            if (arg != "--new-name" && arg != "--synonym" && arg != "--comment") {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
            if (i + 1 >= args.size()) {
                printError(u"Не указано значение параметра " + v8::base::fromUtf8(arg));
                return 2;
            }
            const std::u16string text = v8::base::fromUtf8(args[++i]);
            if (arg == "--new-name") {
                updated.name = text;
            } else if (arg == "--synonym") {
                updated.synonym = text;
            } else {
                updated.comment = text;
            }
            changed = true;
        }
        if (!changed) {
            printError(u"Не указано, что менять: --new-name, --synonym или --comment");
            return 2;
        }
        *found = std::move(updated);
        return saveObjectValues(basePath, kind, object, values, options, u"значение сохранено");
    }
    printError(u"Неизвестная подкоманда значений: " + v8::base::fromUtf8(subcommand));
    return 2;
}

int runObjectPayloadCommand(const std::string& subcommand,
                            const std::vector<std::string>& args,
                            const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7) {
        printError(u"Использование: v8tool 1cd " + v8::base::fromUtf8(subcommand) +
                   u" <база> <вид> <имя> <суффикс>");
        return 2;
    }
    const std::filesystem::path& basePath = paths[3];
    const std::u16string kind = v8::base::fromUtf8(args[4]);
    const std::u16string name = v8::base::fromUtf8(args[5]);
    const std::u16string suffix = v8::base::fromUtf8(args[6]);
    std::u16string error;
    // Раскладку payload выбирает вид: у картинки и макета тело лежит байтами
    // (ADR-0109), у формы и модуля — текстом.
    bool binary = false;
    {
        std::u16string target = v8::base::trim(suffix);
        if (!target.empty() && target.front() == u'.') {
            target.erase(target.begin());
        }
        for (const v8::metadata::ObjectPayloadInfo& payload :
             v8::metadata::objectKindPayloads(kind)) {
            if (payload.suffix == target) {
                binary = payload.kind == v8::metadata::ObjectPayloadKind::Binary ||
                         payload.kind == v8::metadata::ObjectPayloadKind::Picture ||
                         payload.kind == v8::metadata::ObjectPayloadKind::Raw;
                break;
            }
        }
    }
    if (subcommand == "payload") {
        if (binary) {
            std::vector<std::uint8_t> bytes;
            if (!v8::metadata::readObjectPayloadBytes(basePath, kind, name, suffix, &bytes,
                                                      &error)) {
                printError(error);
                return 1;
            }
            if (args.size() >= 9 && args[7] == "--out") {
                if (!writeBytes(std::filesystem::path(args[8]), bytes, &error)) {
                    printError(error);
                    return 1;
                }
                printLine(u"Payload «" + suffix + u"» выгружен в " + v8::base::fromUtf8(args[8]) +
                          u" (" + u16Number(static_cast<std::uint64_t>(bytes.size())) + u" Б)");
                return 0;
            }
            if (bytes.empty()) {
                printLine(u"(payload отсутствует или пуст)");
            } else {
                printLine(u"Payload «" + suffix + u"»: " +
                          u16Number(static_cast<std::uint64_t>(bytes.size())) +
                          u" байт — выгрузите файл параметром --out");
            }
            return 0;
        }
        std::u16string text;
        if (!v8::metadata::readObjectPayload(basePath, kind, name, suffix, &text, &error)) {
            printError(error);
            return 1;
        }
        if (args.size() >= 9 && args[7] == "--out") {
            std::ofstream stream(std::filesystem::path(args[8]),
                                 std::ios::binary | std::ios::trunc);
            if (!stream) {
                printError(u"Не удалось открыть файл для записи: " + v8::base::fromUtf8(args[8]));
                return 1;
            }
            const std::string bytes = v8::base::toUtf8(text);
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (!stream) {
                printError(u"Не удалось записать файл: " + v8::base::fromUtf8(args[8]));
                return 1;
            }
            printLine(u"Payload «" + suffix + u"» выгружен в " + v8::base::fromUtf8(args[8]));
            return 0;
        }
        if (text.empty()) {
            printLine(u"(payload отсутствует или пуст)");
        } else {
            printLine(text);
        }
        return 0;
    }

    v8::storage::WriteOptions options;
    std::u16string text;
    std::vector<std::uint8_t> bytes;
    bool haveText = false;
    bool haveBytes = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--text" && i + 1 < args.size()) {
            if (binary) {
                printError(u"Payload «" + suffix + u"» хранится байтами — используйте --file");
                return 2;
            }
            text = v8::base::fromUtf8(args[++i]);
            haveText = true;
        } else if (args[i] == "--file" && i + 1 < args.size()) {
            std::u16string readError;
            if (binary) {
                if (!readBytesFile(std::filesystem::path(args[++i]), &bytes, &readError)) {
                    printError(readError);
                    return 1;
                }
                haveBytes = true;
            } else {
                text = readSource(std::filesystem::path(args[++i]), &readError);
                if (!readError.empty()) {
                    printError(readError);
                    return 1;
                }
                haveText = true;
            }
        } else if (args[i] == "--dry-run") {
            options.dryRun = true;
        } else if (args[i] == "--no-backup") {
            options.backup = false;
        } else {
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
    }
    if (!haveText && !haveBytes) {
        printError(u"Не указано содержимое: --text <текст> или --file <файл>");
        return 2;
    }
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(basePath, options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::ObjectResult result;
    const bool written =
        haveBytes ? v8::metadata::writeObjectPayloadBytes(*editor, kind, name, suffix, bytes,
                                                          &result, &error)
                  : v8::metadata::writeObjectPayload(*editor, kind, name, suffix, text, &result,
                                                     &error);
    if (!written || !editor->save(&error)) {
        printError(error);
        return 1;
    }
    if (options.dryRun) {
        printLine(u"Проверка пройдена, файл не изменён: payload «" + suffix + u"»");
    } else {
        printLine(u"«" + result.name + u"»: payload «" + suffix + u"» сохранён");
    }
    return 0;
}

int runObjectTemplateCommand(const std::string& subcommand,
                             const std::vector<std::string>& args,
                             const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6) {
        printError(u"Использование: v8tool 1cd " + v8::base::fromUtf8(subcommand) +
                   u" <база> <вид> <объект> [<имя>]");
        return 2;
    }
    const std::filesystem::path& basePath = paths[3];
    const std::u16string kind = v8::base::fromUtf8(args[4]);
    const std::u16string owner = v8::base::fromUtf8(args[5]);
    std::u16string error;
    if (subcommand == "templates") {
        std::vector<v8::metadata::ObjectTemplateInfo> templates;
        if (!v8::metadata::listObjectTemplates(basePath, kind, owner, &templates, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Макеты объекта: " + u16Number(static_cast<std::uint64_t>(templates.size())));
        for (const v8::metadata::ObjectTemplateInfo& item : templates) {
            std::u16string line = u"  " + item.name + u" — " + item.type;
            if (!item.synonym.empty()) {
                line += u" («" + item.synonym + u"»)";
            }
            line += u", " + item.uuid;
            printLine(line);
        }
        return 0;
    }
    if (subcommand == "templatepayload") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd templatepayload <база> <вид> <объект> <имя> "
                       u"[--out <файл>]");
            return 2;
        }
        const std::u16string name = v8::base::fromUtf8(args[6]);
        std::vector<std::uint8_t> bytes;
        if (!v8::metadata::readObjectTemplatePayload(basePath, kind, owner, name, &bytes,
                                                     &error)) {
            printError(error);
            return 1;
        }
        if (args.size() >= 9 && args[7] == "--out") {
            if (!writeBytes(std::filesystem::path(args[8]), bytes, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Тело макета «" + name + u"» выгружено в " + v8::base::fromUtf8(args[8]) +
                      u" (" + u16Number(static_cast<std::uint64_t>(bytes.size())) + u" Б)");
            return 0;
        }
        if (bytes.empty()) {
            printLine(u"(тело макета отсутствует или пусто)");
        } else {
            printLine(u"Тело макета «" + name + u"»: " +
                      u16Number(static_cast<std::uint64_t>(bytes.size())) +
                      u" байт — выгрузите файл параметром --out");
        }
        return 0;
    }
    if (subcommand == "addtemplate") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd addtemplate <база> <вид> <объект> <имя> "
                       u"[--type <тип>] [--synonym <текст>] [--comment <текст>] [--uuid <uuid>] "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        v8::metadata::ObjectTemplateDraft draft;
        draft.owner.kind = kind;
        draft.owner.name = owner;
        draft.name = v8::base::fromUtf8(args[6]);
        std::size_t i = 7;
        const auto value = [&](std::size_t index) { return v8::base::fromUtf8(args[index]); };
        for (; i < args.size(); ++i) {
            if (args[i] == "--type" && i + 1 < args.size()) {
                draft.type = value(++i);
            } else if (args[i] == "--synonym" && i + 1 < args.size()) {
                draft.synonym = value(++i);
            } else if (args[i] == "--comment" && i + 1 < args.size()) {
                draft.comment = value(++i);
            } else if (args[i] == "--uuid" && i + 1 < args.size()) {
                draft.uuid = value(++i);
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(basePath, options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ObjectResult result;
        if (!v8::metadata::addObjectTemplate(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (options.dryRun) {
            printLine(u"Проверка пройдена, файл не изменён: макет «" + draft.name + u"»");
        } else {
            printLine(u"Макет «" + result.name + u"» создан: " + result.uuid);
        }
        return 0;
    }
    if (subcommand == "removetemplate") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd removetemplate <база> <вид> <объект> <имя> "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        const std::u16string name = v8::base::fromUtf8(args[6]);
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(basePath, options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ObjectResult result;
        if (!v8::metadata::removeObjectTemplate(*editor, kind, owner, name, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (options.dryRun) {
            printLine(u"Проверка пройдена, файл не изменён: макет «" + name + u"»");
        } else {
            printLine(u"Макет «" + result.name + u"» удалён у объекта «" + owner + u"»");
        }
        return 0;
    }
    if (subcommand == "settemplatepayload") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd settemplatepayload <база> <вид> <объект> "
                       u"<имя> (--file <файл>|--text <текст>) [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        const std::u16string name = v8::base::fromUtf8(args[6]);
        std::vector<std::uint8_t> bytes;
        bool haveBytes = false;
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--file" && i + 1 < args.size()) {
                if (!readBytesFile(std::filesystem::path(args[++i]), &bytes, &error)) {
                    printError(error);
                    return 1;
                }
                haveBytes = true;
            } else if (args[i] == "--text" && i + 1 < args.size()) {
                const std::u16string text = v8::base::fromUtf8(args[++i]);
                const std::string utf8 = v8::base::toUtf8(text);
                bytes.assign(utf8.begin(), utf8.end());
                haveBytes = true;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        if (!haveBytes) {
            printError(u"Не указано содержимое: --file <файл> или --text <текст>");
            return 2;
        }
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(basePath, options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ObjectResult result;
        if (!v8::metadata::writeObjectTemplatePayload(*editor, kind, owner, name, bytes, &result,
                                                      &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (options.dryRun) {
            printLine(u"Проверка пройдена, файл не изменён: тело макета «" + name + u"»");
        } else {
            printLine(u"Тело макета «" + name + u"» сохранено (" +
                      u16Number(static_cast<std::uint64_t>(bytes.size())) + u" Б)");
        }
        return 0;
    }
    printError(u"Неизвестная подкоманда макетов: " + v8::base::fromUtf8(subcommand));
    return 2;
}

int runOneCd(const std::vector<std::string>& args,
             const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 3) {
        printError(u"Укажите подкоманду: info, tables, fields, index, record, dump, "
                   u"config, blobs, desc, verify, set, putblob, addrow, delrow, repack, addcatalog, "
                   u"objects, object, addobject, setobject, removeobject, values, addvalue, "
                   u"setvalue, removevalue, movevalue, payload, setpayload, templates, "
                   u"addtemplate, removetemplate, templatepayload, settemplatepayload, documentattrs, "
                   u"documenttabulars, journalcolumns, addjournalcolumn, setjournalcolumn, "
                   u"removejournalcolumn или initconfig");
        return 2;
    }
    const std::string& subcommand = args[2];
    if (subcommand == "objects" || subcommand == "object" || subcommand == "addobject" ||
        subcommand == "setobject" || subcommand == "removeobject") {
        return runObjectKindCommand(subcommand, args, paths);
    }
    if (subcommand == "inforegisters") {
        std::vector<std::string> adjusted(args);
        adjusted.emplace_back("--kind");
        adjusted.emplace_back("InformationRegister");
        return runObjectKindCommand("objects", adjusted, paths);
    }
    if (subcommand == "inforegisterfields") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd inforegisterfields <база> <имя>");
            return 2;
        }
        return runInformationRegisterFields(paths[3], args[4]);
    }
    if (subcommand == "addinforegister") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addinforegister <база> <имя> "
                       u"--dimension <имя:тип> [--resource <имя:тип>]… "
                       u"[--periodicity Nonperiodical|Second|Minute|Hour|Day|Month|Quarter|Year] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::vector<std::string> rest(args.begin() + 5, args.end());
        return runAddInformationRegister(paths[3], args[4], rest, options);
    }
    if (subcommand == "accumregisters") {
        std::vector<std::string> adjusted(args);
        adjusted.emplace_back("--kind");
        adjusted.emplace_back("AccumulationRegister");
        return runObjectKindCommand("objects", adjusted, paths);
    }
    if (subcommand == "chartsaccounts") {
        std::vector<std::string> adjusted(args);
        adjusted.emplace_back("--kind");
        adjusted.emplace_back("ChartOfAccounts");
        return runObjectKindCommand("objects", adjusted, paths);
    }
    if (subcommand == "addchartofaccounts") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addchartofaccounts <база> <имя> "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        std::vector<std::string> adjusted(args);
        adjusted.insert(adjusted.begin() + 4, "ChartOfAccounts");
        return runObjectKindCommand("addobject", adjusted, paths);
    }
    if (subcommand == "chartsofcharacteristictypes") {
        std::vector<std::string> adjusted(args);
        adjusted.emplace_back("--kind");
        adjusted.emplace_back("ChartOfCharacteristicTypes");
        return runObjectKindCommand("objects", adjusted, paths);
    }
    if (subcommand == "addchartofcharacteristictypes") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addchartofcharacteristictypes <база> <имя> "
                       u"[--code-length N] [--description-length N] [--hierarchical] "
                       u"[--type Catalog.<имя>;…] [--synonym <текст>] [--comment <текст>] "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::vector<std::string> rest(args.begin() + 5, args.end());
        return runAddChartOfCharacteristicTypes(paths[3], args[4], rest, options);
    }
    if (subcommand == "accountingregisters") {
        std::vector<std::string> adjusted(args);
        adjusted.emplace_back("--kind");
        adjusted.emplace_back("AccountingRegister");
        return runObjectKindCommand("objects", adjusted, paths);
    }
    if (subcommand == "accountingregisterfields") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd accountingregisterfields <база> <имя>");
            return 2;
        }
        return runAccountingRegisterFields(paths[3], args[4]);
    }
    if (subcommand == "addaccountingregister") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addaccountingregister <база> <имя> "
                       u"--chart <План> --recorder <Документ> --resource <имя:тип> "
                       u"[--dimension <имя:тип>]… [--correspondence] [--totals-splitting] "
                       u"[--period-adjustment N] [--lock Automatic|Managed] "
                       u"[--full-text-search Use|DontUse] [--synonym <текст>] "
                       u"[--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::vector<std::string> rest(args.begin() + 5, args.end());
        return runAddAccountingRegister(paths[3], args[4], rest, options);
    }
    if (subcommand == "accumregisterfields") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd accumregisterfields <база> <имя>");
            return 2;
        }
        return runAccumulationRegisterFields(paths[3], args[4]);
    }
    if (subcommand == "addaccumregister") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addaccumregister <база> <имя> "
                       u"--recorder <Документ> --resource <имя:тип> "
                       u"[--dimension <имя:тип>]… [--kind Balance|Turnovers] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::vector<std::string> rest(args.begin() + 5, args.end());
        return runAddAccumulationRegister(paths[3], args[4], rest, options);
    }
    if (subcommand == "values" || subcommand == "addvalue" || subcommand == "setvalue" ||
        subcommand == "removevalue" || subcommand == "movevalue") {
        return runObjectValueCommand(subcommand, args, paths);
    }
    if (subcommand == "payload" || subcommand == "setpayload") {
        return runObjectPayloadCommand(subcommand, args, paths);
    }
    if (subcommand == "templates" || subcommand == "addtemplate" ||
        subcommand == "removetemplate" || subcommand == "templatepayload" ||
        subcommand == "settemplatepayload") {
        return runObjectTemplateCommand(subcommand, args, paths);
    }
    if (subcommand == "info") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        return runOneCdInfo(paths[3]);
    }
    if (subcommand == "tables") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        return runOneCdTables(paths[3]);
    }
    if (subcommand == "dump") {
        if (args.size() < 5) {
            printError(u"Не указаны файл базы и таблица.");
            return 2;
        }
        DumpOptions options;
        std::u16string error;
        if (!parseDumpOptions(args, 5, options, error)) {
            printError(error);
            return 2;
        }
        return runOneCdDump(paths[3], args[4], options);
    }
    if (subcommand == "fields") {
        if (args.size() < 5) {
            printError(u"Не указаны файл базы и таблица.");
            return 2;
        }
        return runOneCdFields(paths[3], args[4]);
    }
    if (subcommand == "desc") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        return runOneCdDesc(paths[3], args.size() >= 5 ? args[4] : std::string());
    }
    if (subcommand == "index") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd index <база> <таблица> "
                       u"[--index N] [--entries] [--raw] [--limit N]");
            return 2;
        }
        IndexOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--entries") {
                options.entries = true;
                continue;
            }
            if (arg == "--tree") {
                options.tree = true;
                continue;
            }
            if (arg == "--check") {
                options.check = true;
                continue;
            }
            if (arg == "--raw") {
                options.entries = true;
                options.raw = true;
                continue;
            }
            if (arg == "--index") {
                std::uint64_t number = 0;
                if (i + 1 >= args.size() ||
                    !parseCount(args[i + 1], number) || number > 0xFFFFFFFFu) {
                    printError(u"Неверное значение параметра --index");
                    return 2;
                }
                options.indexNumber = static_cast<std::uint32_t>(number);
                options.single = true;
                ++i;
                continue;
            }
            if (arg.rfind("--index=", 0) == 0) {
                std::uint64_t number = 0;
                if (!parseCount(arg.substr(8), number) || number > 0xFFFFFFFFu) {
                    printError(u"Неверное значение параметра --index");
                    return 2;
                }
                options.indexNumber = static_cast<std::uint32_t>(number);
                options.single = true;
                continue;
            }
            if (arg == "--limit") {
                std::uint64_t count = 0;
                if (i + 1 >= args.size() || !parseCount(args[i + 1], count)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
                options.limit = count;
                ++i;
                continue;
            }
            if (arg.rfind("--limit=", 0) == 0) {
                std::uint64_t count = 0;
                if (!parseCount(arg.substr(8), count)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
                options.limit = count;
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        return runOneCdIndex(paths[3], args[4], options);
    }
    if (subcommand == "config") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        std::filesystem::path outDir;
        std::uint64_t limit = ~std::uint64_t{0};
        bool showDeleted = false;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--all") {
                showDeleted = true;
            } else if (arg == "--extract" && i + 1 < args.size()) {
                outDir = paths[++i];
            } else if (arg.rfind("--extract=", 0) == 0) {
                outDir = pathFromU16(v8::base::fromUtf8(arg.substr(10)));
            } else if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runOneCdConfig(paths[3], outDir, limit, showDeleted);
    }
    if (subcommand == "blobs") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd blobs <база> <таблица> <каталог>");
            return 2;
        }
        return runOneCdBlobs(paths[3], args[4], paths[5]);
    }
    if (subcommand == "verify") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        bool checkIndexes = false;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--indexes") {
                checkIndexes = true;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        return runOneCdVerify(paths[3], checkIndexes);
    }
    if (subcommand == "set") {
        if (args.size() < 8) {
            printError(u"Использование: v8tool 1cd set <база> <таблица> <запись> <поле> <значение>");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::u16string error;
        if (!parseWriteFlags(args, 8, options, error)) {
            printError(error);
            return 2;
        }
        return runOneCdSet(paths[3], args[4], args[5], args[6], args[7], options);
    }
    if (subcommand == "putblob") {
        if (args.size() < 8) {
            printError(
                u"Использование: v8tool 1cd putblob <база> <таблица> <запись> <поле> <файл>");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::u16string error;
        if (!parseWriteFlags(args, 8, options, error)) {
            printError(error);
            return 2;
        }
        return runOneCdPutBlob(paths[3], args[4], args[5], args[6], paths[7], options);
    }
    if (subcommand == "addrow") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addrow <база> <таблица> --value \"поле=значение\"");
            return 2;
        }
        v8::storage::FieldValues values;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            std::string pair;
            if (arg == "--value" && i + 1 < args.size()) {
                pair = args[++i];
            } else if (arg.rfind("--value=", 0) == 0) {
                pair = arg.substr(8);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
            const std::size_t separator = pair.find('=');
            if (separator == std::string::npos) {
                printError(u"Ожидалось поле=значение: " + v8::base::fromUtf8(pair));
                return 2;
            }
            values.emplace_back(v8::base::fromUtf8(pair.substr(0, separator)),
                                v8::base::fromUtf8(pair.substr(separator + 1)));
        }
        return runOneCdAddRow(paths[3], args[4], values, options);
    }
    if (subcommand == "record") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd record <база> <таблица> <запись> "
                       u"[--write <hex>]");
            return 2;
        }
        std::uint64_t record = 0;
        if (!parseCount(args[5], record) || record > 0xFFFFFFFFu) {
            printError(u"Неверный номер записи: " + v8::base::fromUtf8(args[5]));
            return 2;
        }
        std::vector<std::uint8_t> payload;
        bool write = false;
        for (std::size_t i = 6; i < args.size(); ++i) {
            std::string hex;
            if (args[i] == "--write" && i + 1 < args.size()) {
                hex = args[++i];
            } else if (args[i].rfind("--write=", 0) == 0) {
                hex = args[i].substr(8);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            std::optional<std::vector<std::uint8_t>> parsed =
                v8::storage::parseHexBytes(v8::base::fromUtf8(hex));
            if (!parsed) {
                printError(u"Ожидались байты в hex: " + v8::base::fromUtf8(hex));
                return 2;
            }
            payload = std::move(*parsed);
            write = true;
        }
        return runOneCdRecord(paths[3], args[4], static_cast<std::uint32_t>(record),
                              write ? &payload : nullptr);
    }
    if (subcommand == "delrow") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd delrow <база> <таблица> <запись>");
            return 2;
        }
        std::uint64_t record = 0;
        if (!parseCount(args[5], record) || record > 0xFFFFFFFFu) {
            printError(u"Неверный номер записи: " + v8::base::fromUtf8(args[5]));
            return 2;
        }
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
            } else if (arg == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runOneCdDeleteRow(paths[3], args[4], static_cast<std::uint32_t>(record), options);
    }
    if (subcommand == "repack") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        std::filesystem::path target;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--out" && i + 1 < args.size()) {
                target = paths[++i];
            } else if (arg.rfind("--out=", 0) == 0) {
                target = pathFromU16(v8::base::fromUtf8(arg.substr(6)));
            } else if (arg == "--force") {
                // Перезапись и так выполняется только по явному --out.
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        if (target.empty()) {
            printError(u"Укажите файл результата: --out <файл.1CD>");
            return 2;
        }
        std::error_code sameFileError;
        const bool sameFile =
            std::filesystem::equivalent(target, paths[3], sameFileError) && !sameFileError;
        if (sameFile) {
            printError(u"Исходный файл и результат совпадают: укажите другой --out");
            return 2;
        }
        return runOneCdRepack(paths[3], target);
    }
    if (subcommand == "addmodule" || subcommand == "commonmodule" || subcommand == "setcommonmodule") {
        const bool add = subcommand == "addmodule";
        const bool write = subcommand == "setcommonmodule";
        if (args.size() < 5) {
            printError(add ? u"Использование: v8tool 1cd addmodule <база> <имя> "
                             u"[--synonym <текст>] [--comment <текст>] [--file <модуль.bsl>] "
                             u"[--dry-run] [--no-backup]"
                           : u"Использование: v8tool 1cd commonmodule <база> <имя> [--out <файл>]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::string synonym;
        std::string comment;
        std::string file;
        std::string out;
        std::string reuse;
        bool flagSpecified = false;
        v8::metadata::CommonModuleFlags flags;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string name(flag);
                if (arg == name && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(name + "=", 0) == 0) {
                    value = arg.substr(name.size() + 1);
                    return true;
                }
                return false;
            };
            const auto setFlag = [&](bool& target) {
                if (!flagSpecified) {
                    flags = v8::metadata::CommonModuleFlags{};
                    flags.clientOrdinary = false;
                    flagSpecified = true;
                }
                target = true;
            };
            if (arg == "--global") {
                setFlag(flags.global);
                continue;
            }
            if (arg == "--server") {
                setFlag(flags.server);
                continue;
            }
            if (arg == "--client-managed") {
                setFlag(flags.clientManaged);
                continue;
            }
            if (arg == "--client-ordinary") {
                setFlag(flags.clientOrdinary);
                continue;
            }
            if (arg == "--external") {
                setFlag(flags.externalConnection);
                continue;
            }
            if (arg == "--server-call") {
                setFlag(flags.serverCall);
                continue;
            }
            if (arg == "--privileged") {
                setFlag(flags.privileged);
                continue;
            }
            if (takeValue("--synonym", synonym)) {
                continue;
            }
            if (takeValue("--comment", comment)) {
                continue;
            }
            if (takeValue("--file", file)) {
                continue;
            }
            if (takeValue("--out", out)) {
                continue;
            }
            if (takeValue("--reuse", reuse)) {
                flagSpecified = true;
                if (reuse == "request") {
                    flags.returnValuesReuse = 1;
                } else if (reuse == "session") {
                    flags.returnValuesReuse = 2;
                } else {
                    flags.returnValuesReuse = 0;
                }
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        std::u16string error;
        if (!write && !add) {
            std::u16string text;
            if (!v8::metadata::readCommonModule(paths[3], v8::base::fromUtf8(args[4]), &text,
                                                &error)) {
                printError(error);
                return 1;
            }
            if (out.empty()) {
                printLine(text);
            } else {
                std::ofstream stream(out, std::ios::binary);
                stream << v8::base::toUtf8(text);
                if (!stream) {
                    printError(u"Не удалось записать файл модуля");
                    return 1;
                }
            }
            return 0;
        }
        std::u16string moduleText;
        if (write) {
            if (file.empty()) {
                printError(u"Укажите --file <модуль.bsl>");
                return 2;
            }
            std::ifstream stream(file, std::ios::binary);
            std::string raw((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());
            if (!stream && raw.empty()) {
                printError(u"Не удалось прочитать файл модуля");
                return 1;
            }
            moduleText = v8::base::fromUtf8(raw);
            if (!moduleText.empty() && moduleText.front() == u'\xFEFF') {
                moduleText.erase(0, 1);
            }
        } else if (!file.empty()) {
            std::ifstream stream(file, std::ios::binary);
            std::string raw((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());
            if (!stream && raw.empty()) {
                printError(u"Не удалось прочитать файл модуля");
                return 1;
            }
            moduleText = v8::base::fromUtf8(raw);
            if (!moduleText.empty() && moduleText.front() == u'\xFEFF') {
                moduleText.erase(0, 1);
            }
        }
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (write) {
            v8::metadata::ModuleUpdateResult result;
            if (!v8::metadata::updateCommonModule(*editor, v8::base::fromUtf8(args[4]), moduleText,
                                                  &result, &error) ||
                !editor->save(&error)) {
                printError(error);
                return 1;
            }
            printLine(result.created ? u"Модуль создан: " + result.elementName
                                     : u"Модуль сохранён: " + result.elementName);
            return 0;
        }
        v8::metadata::CommonModuleDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        draft.moduleText = moduleText;
        draft.flags = flags;
        v8::metadata::CommonModuleResult result;
        if (!v8::metadata::addCommonModule(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (result.configurationCreated) {
            printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
        }
        printLine(u"Общий модуль «" + result.name + u"» создан: " + result.moduleElement);
        if (result.cachesReset != 0) {
            printLine(u"Кэши метаданных PARAMS сброшены (" + u16Number(result.cachesReset) +
                      u"): платформа пересоберёт их при следующем изменении структуры базы.");
        }
        return 0;
    }
    if (subcommand == "setcommonprops") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd setcommonprops <база> <имя> "
                       u"[--new-name <имя>] [--synonym <текст>] [--comment <текст>] "
                       u"[--global] [--server] [--client-managed] [--client-ordinary] "
                       u"[--external] [--server-call] [--privileged] "
                       u"[--reuse dont|request|session] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::CommonModuleUpdate update;
        update.name = v8::base::fromUtf8(args[4]);
        std::string newName;
        std::string synonym;
        std::string comment;
        std::string reuse;
        bool flagsGiven = false;
        v8::metadata::CommonModuleFlags flags;
        flags.clientOrdinary = false;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string name(flag);
                if (arg == name && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(name + "=", 0) == 0) {
                    value = arg.substr(name.size() + 1);
                    return true;
                }
                return false;
            };
            const auto setFlag = [&](bool& target) {
                flagsGiven = true;
                target = true;
            };
            if (arg == "--global") {
                setFlag(flags.global);
                continue;
            }
            if (arg == "--server") {
                setFlag(flags.server);
                continue;
            }
            if (arg == "--client-managed") {
                setFlag(flags.clientManaged);
                continue;
            }
            if (arg == "--client-ordinary") {
                setFlag(flags.clientOrdinary);
                continue;
            }
            if (arg == "--external") {
                setFlag(flags.externalConnection);
                continue;
            }
            if (arg == "--server-call") {
                setFlag(flags.serverCall);
                continue;
            }
            if (arg == "--privileged") {
                setFlag(flags.privileged);
                continue;
            }
            if (takeValue("--new-name", newName)) {
                update.newName = v8::base::fromUtf8(newName);
                continue;
            }
            if (takeValue("--synonym", synonym)) {
                update.synonym = v8::base::fromUtf8(synonym);
                continue;
            }
            if (takeValue("--comment", comment)) {
                update.comment = v8::base::fromUtf8(comment);
                continue;
            }
            if (takeValue("--reuse", reuse)) {
                flagsGiven = true;
                flags.returnValuesReuse = reuse == "session" ? 2 : (reuse == "request" ? 1 : 0);
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        if (flagsGiven) {
            update.flags = flags;
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::CommonModuleDraft updated;
        if (!v8::metadata::updateCommonModuleProperties(*editor, update, &updated, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Свойства общего модуля «" + updated.name + u"» сохранены");
        return 0;
    }
    if (subcommand == "removecommonmodule") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd removecommonmodule <база> <имя> "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            }
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeCommonModule(*editor, v8::base::fromUtf8(args[4]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Общий модуль «" + v8::base::fromUtf8(args[4]) + u"» удалён");
        return 0;
    }
    const auto rootModuleKind = [](const std::string& value)
        -> std::optional<v8::metadata::cf::RootModuleKind> {
        if (value == "managed" || value == "УправляемоеПриложение") {
            return v8::metadata::cf::RootModuleKind::ManagedApplication;
        }
        if (value == "session" || value == "Сеанс") {
            return v8::metadata::cf::RootModuleKind::Session;
        }
        if (value == "external" || value == "ВнешнееСоединение") {
            return v8::metadata::cf::RootModuleKind::ExternalConnection;
        }
        if (value == "ordinary" || value == "ОбычноеПриложение") {
            return v8::metadata::cf::RootModuleKind::OrdinaryApplication;
        }
        return std::nullopt;
    };

    if (subcommand == "rootmodule") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd rootmodule <база> "
                       u"<managed|session|external|ordinary> [--out <файл>]");
            return 2;
        }
        const std::optional<v8::metadata::cf::RootModuleKind> kind = rootModuleKind(args[4]);
        if (!kind.has_value()) {
            printError(u"Неизвестный вид модуля: " + v8::base::fromUtf8(args[4]));
            return 2;
        }
        std::string out;
        for (std::size_t i = 5; i < args.size(); ++i) {
            if (args[i] == "--out" && i + 1 < args.size()) {
                out = args[++i];
            }
        }
        v8::metadata::RootModuleReadResult result;
        std::u16string error;
        if (!v8::metadata::readRootModule(paths[3], *kind, &result, &error)) {
            printError(error);
            return 1;
        }
        if (out.empty()) {
            if (result.elementName.empty()) {
                // Пустая файловая база: конфигурации ещё нет, поэтому и имени
                // элемента нет — его создаст первая запись (ADR-0085).
                printLine(u"Корневого модуля нет: конфигурация в базе ещё не создана");
            } else {
                printLine(u"Элемент: " + result.elementName +
                          (result.present ? u" (есть)" : u" (нет)"));
            }
            if (result.present) {
                printLine(u"--- текст ---");
                printLine(result.text);
            }
            return 0;
        }
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        if (!file) {
            printError(u"Не удалось открыть файл для записи: " + v8::base::fromUtf8(out));
            return 1;
        }
        const std::string utf8 = v8::base::toUtf8(result.text);
        file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        if (!file) {
            printError(u"Не удалось записать файл: " + v8::base::fromUtf8(out));
            return 1;
        }
        printLine(u"Модуль выгружен в " + v8::base::fromUtf8(out));
        return 0;
    }

    if (subcommand == "setrootmodule") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd setrootmodule <база> "
                       u"<managed|session|external|ordinary> --file <модуль.bsl> "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        const std::optional<v8::metadata::cf::RootModuleKind> kind = rootModuleKind(args[4]);
        if (!kind.has_value()) {
            printError(u"Неизвестный вид модуля: " + v8::base::fromUtf8(args[4]));
            return 2;
        }
        std::string file;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            if (args[i] == "--file" && i + 1 < args.size()) {
                file = args[++i];
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            }
        }
        if (file.empty()) {
            printError(u"Не указан --file <модуль.bsl>");
            return 2;
        }
        std::ifstream input(file, std::ios::binary);
        if (!input) {
            printError(u"Не удалось открыть файл: " + v8::base::fromUtf8(file));
            return 1;
        }
        std::string body((std::istreambuf_iterator<char>(input)),
                         std::istreambuf_iterator<char>());
        if (body.size() >= 3 && static_cast<unsigned char>(body[0]) == 0xEF &&
            static_cast<unsigned char>(body[1]) == 0xBB &&
            static_cast<unsigned char>(body[2]) == 0xBF) {
            body.erase(0, 3);
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::RootModuleWriteResult result;
        if (!v8::metadata::updateRootModule(*editor, *kind, v8::base::fromUtf8(body), &result,
                                            &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (result.configurationCreated) {
            printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
        }
        printLine(u"Корневой модуль " + result.elementName +
                  (result.created ? u" создан" : u" сохранён"));
        if (result.cachesReset != 0) {
            printLine(u"Кэши метаданных PARAMS сброшены (" + u16Number(result.cachesReset) +
                      u"): платформа пересоберёт их при следующем изменении структуры базы.");
        }
        return 0;
    }

    const auto parseSessionType = [](const std::string& spec,
                                    v8::metadata::SessionParameterDraft* draft) {
        const std::u16string type = v8::base::fromUtf8(spec);
        if (type.rfind(u"ref:", 0) == 0) {
            draft->kind = v8::metadata::AttributeKind::Reference;
            draft->referenceName = type.substr(4);
            return true;
        }
        if (type == u"date") {
            draft->kind = v8::metadata::AttributeKind::Date;
            return true;
        }
        if (type == u"bool") {
            draft->kind = v8::metadata::AttributeKind::Boolean;
            return true;
        }
        if (type.rfind(u"number", 0) == 0) {
            draft->kind = v8::metadata::AttributeKind::Number;
            draft->digits = 10;
            draft->fraction = 2;
            const std::size_t colon = type.find(u':');
            if (colon != std::u16string::npos) {
                const std::u16string qualifiers = type.substr(colon + 1);
                const std::size_t dot = qualifiers.find(u'.');
                draft->digits = static_cast<std::uint32_t>(
                    std::stoul(v8::base::toUtf8(qualifiers.substr(0, dot))));
                if (dot != std::u16string::npos) {
                    draft->fraction = static_cast<std::uint32_t>(
                        std::stoul(v8::base::toUtf8(qualifiers.substr(dot + 1))));
                }
            }
            return true;
        }
        if (type.rfind(u"string", 0) == 0) {
            draft->kind = v8::metadata::AttributeKind::String;
            return true;
        }
        return false;
    };

    const auto splitCommaList = [](const std::string& text) {
        std::vector<std::string> result;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t comma = text.find(',', start);
            std::string part = text.substr(start, comma == std::string::npos
                                                       ? std::string::npos
                                                       : comma - start);
            const std::size_t first = part.find_first_not_of(" \t");
            const std::size_t last = part.find_last_not_of(" \t");
            if (first != std::string::npos) {
                result.push_back(part.substr(first, last - first + 1));
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        return result;
    };

    const auto parseCommonType = [](const std::string& spec,
                                    v8::metadata::CommonAttributeDraft* draft) {
        const std::u16string type = v8::base::fromUtf8(spec);
        if (type.rfind(u"ref:", 0) == 0) {
            draft->kind = v8::metadata::AttributeKind::Reference;
            draft->referenceName = type.substr(4);
            return true;
        }
        if (type == u"date") {
            draft->kind = v8::metadata::AttributeKind::Date;
            return true;
        }
        if (type == u"bool") {
            draft->kind = v8::metadata::AttributeKind::Boolean;
            return true;
        }
        if (type.rfind(u"number", 0) == 0) {
            draft->kind = v8::metadata::AttributeKind::Number;
            draft->digits = 10;
            draft->fraction = 2;
            const std::size_t colon = type.find(u':');
            if (colon != std::u16string::npos) {
                const std::u16string qualifiers = type.substr(colon + 1);
                const std::size_t dot = qualifiers.find(u'.');
                draft->digits = static_cast<std::uint32_t>(
                    std::stoul(v8::base::toUtf8(qualifiers.substr(0, dot))));
                if (dot != std::u16string::npos) {
                    draft->fraction = static_cast<std::uint32_t>(
                        std::stoul(v8::base::toUtf8(qualifiers.substr(dot + 1))));
                }
            }
            return true;
        }
        if (type.rfind(u"string", 0) == 0) {
            draft->kind = v8::metadata::AttributeKind::String;
            const std::size_t colon = type.find(u':');
            if (colon != std::u16string::npos) {
                draft->length = static_cast<std::uint32_t>(
                    std::stoul(v8::base::toUtf8(type.substr(colon + 1))));
            }
            return true;
        }
        return false;
    };

    if (subcommand == "commonattrs") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd commonattrs <база>");
            return 2;
        }
        std::vector<v8::metadata::CommonAttributeInfo> attributes;
        std::u16string error;
        if (!v8::metadata::listCommonAttributes(paths[3], &attributes, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& attribute : attributes) {
            std::u16string content;
            for (const std::u16string& item : attribute.contentNames) {
                if (!content.empty()) {
                    content += u",";
                }
                content += item;
            }
            printLine(attribute.uuid + u"\t" + attribute.name + u"\t" +
                      attribute.typeText + u"\t" + attribute.synonym + u"\t" + content);
        }
        return 0;
    }

    if (subcommand == "addcommonattr") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addcommonattr <база> <имя> "
                       u"[--type string[:N]|number[:D.F]|date|bool|ref:<Справочник>] "
                       u"[--synonym <текст>] [--comment <текст>] [--content <Справочники>] "
                       u"[--no-auto-use] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::CommonAttributeDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        std::string synonym;
        std::string comment;
        std::string content;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string type;
            if (takeValue("--type", type)) {
                if (!parseCommonType(type, &draft)) {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(type));
                    return 2;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (takeValue("--content", content)) {
            } else if (args[i] == "--no-auto-use") {
                draft.autoUse = false;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        for (const std::string& part : splitCommaList(content)) {
            draft.content.push_back(v8::base::fromUtf8(part));
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::CommonAttributeResult result;
        if (!v8::metadata::addCommonAttribute(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (result.configurationCreated) {
            printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
        }
        printLine(u"Общий реквизит «" + result.name + u"» создан: " + result.uuid);
        if (result.cachesReset != 0) {
            printLine(u"Кэши состава PARAMS сброшены (" + u16Number(result.cachesReset) + u").");
        }
        return 0;
    }

    if (subcommand == "setcommonattr") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd setcommonattr <база> <имя|uuid> "
                       u"[--new-name <имя>] [--type ...] [--synonym <текст>] "
                       u"[--comment <текст>] [--content <Справочники>] [--dry-run] [--no-backup]");
            return 2;
        }
        const std::u16string target = v8::base::fromUtf8(args[4]);
        std::vector<v8::metadata::CommonAttributeInfo> attributes;
        std::u16string error;
        if (!v8::metadata::listCommonAttributes(paths[3], &attributes, &error)) {
            printError(error);
            return 1;
        }
        const v8::metadata::CommonAttributeInfo* found = nullptr;
        for (const auto& attribute : attributes) {
            if (v8::base::equalsIgnoreCase(attribute.uuid, target) ||
                v8::base::equalsIgnoreCase(attribute.name, target)) {
                found = &attribute;
                break;
            }
        }
        if (found == nullptr) {
            printError(u"Общий реквизит не найден: " + target);
            return 1;
        }
        v8::metadata::CommonAttributeUpdate update;
        update.uuid = found->uuid;
        update.referenceTypeUuids = found->referenceTypeUuids;
        v8::metadata::CommonAttributeDraft parsed;
        parsed.kind = found->kind;
        parsed.length = found->length;
        parsed.digits = found->digits;
        parsed.fraction = found->fraction;
        std::string synonym = v8::base::toUtf8(found->synonym);
        std::string comment = v8::base::toUtf8(found->comment);
        std::string content;
        bool contentGiven = false;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--new-name", value)) {
                update.newName = v8::base::fromUtf8(value);
            } else if (takeValue("--type", value)) {
                if (!parseCommonType(value, &parsed)) {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(value));
                    return 2;
                }
                update.kind = parsed.kind;
                update.length = parsed.length;
                update.digits = parsed.digits;
                update.fraction = parsed.fraction;
                if (parsed.kind == v8::metadata::AttributeKind::Reference) {
                    update.referenceName = parsed.referenceName;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (takeValue("--content", content)) {
                contentGiven = true;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        update.synonym = v8::base::fromUtf8(synonym);
        update.comment = v8::base::fromUtf8(comment);
        if (contentGiven) {
            update.content.emplace();
            for (const std::string& part : splitCommaList(content)) {
                update.content->push_back(v8::base::fromUtf8(part));
            }
        }
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::CommonAttributeResult result;
        if (!v8::metadata::updateCommonAttribute(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Общий реквизит «" + result.name + u"» сохранён");
        return 0;
    }

    if (subcommand == "removecommonattr") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd removecommonattr <база> <имя|uuid>");
            return 2;
        }
        const std::u16string target = v8::base::fromUtf8(args[4]);
        std::vector<v8::metadata::CommonAttributeInfo> attributes;
        std::u16string error;
        if (!v8::metadata::listCommonAttributes(paths[3], &attributes, &error)) {
            printError(error);
            return 1;
        }
        const v8::metadata::CommonAttributeInfo* found = nullptr;
        for (const auto& attribute : attributes) {
            if (v8::base::equalsIgnoreCase(attribute.uuid, target) ||
                v8::base::equalsIgnoreCase(attribute.name, target)) {
                found = &attribute;
                break;
            }
        }
        if (found == nullptr) {
            printError(u"Общий реквизит не найден: " + target);
            return 1;
        }
        const std::u16string uuid = found->uuid;
        const std::u16string name = found->name;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeCommonAttribute(*editor, uuid, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Общий реквизит «" + name + u"» удалён");
        return 0;
    }

    if (subcommand == "exchangeplans") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd exchangeplans <база>");
            return 2;
        }
        std::vector<v8::metadata::ExchangePlanInfo> plans;
        std::u16string error;
        if (!v8::metadata::listExchangePlans(paths[3], &plans, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& plan : plans) {
            std::u16string content;
            for (const auto& item : plan.content) {
                if (!content.empty()) {
                    content += u", ";
                }
                content += item.metadata;
                if (item.autoRecord) {
                    content += u": allow";
                }
            }
            printLine(plan.uuid + u"\t" + plan.name + u"\t" + plan.synonym + u"\t" +
                      u16Number(plan.codeLength) + u"/" + u16Number(plan.descriptionLength) +
                      u"\t" + (plan.distributedInfoBase ? u"РИБ" : u"") +
                      (plan.includeConfigurationExtensions ? u" расширения" : u"") +
                      u"\t" + content);
        }
        return 0;
    }

    if (subcommand == "addexchangeplan") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addexchangeplan <база> <имя> "
                       u"[--synonym <текст>] [--comment <текст>] [--content <объекты>] "
                       u"[--code-length N] [--description-length N] [--distributed] "
                       u"[--include-extensions] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::ExchangePlanDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        std::string synonym;
        std::string comment;
        std::string content;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (takeValue("--content", content)) {
            } else if (takeValue("--code-length", value)) {
                draft.codeLength = static_cast<std::uint32_t>(std::stoul(value));
            } else if (takeValue("--description-length", value)) {
                draft.descriptionLength = static_cast<std::uint32_t>(std::stoul(value));
            } else if (args[i] == "--distributed") {
                draft.distributedInfoBase = true;
            } else if (args[i] == "--include-extensions") {
                draft.includeConfigurationExtensions = true;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        for (const std::string& part : splitCommaList(content)) {
            v8::metadata::ExchangePlanContentItem item;
            item.metadata = v8::base::fromUtf8(part);
            draft.content.push_back(std::move(item));
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ExchangePlanResult result;
        if (!v8::metadata::addExchangePlan(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (result.configurationCreated) {
            printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
        }
        printLine(u"План обмена «" + result.name + u"» создан: " + result.uuid);
        if (!result.tableName.empty()) {
            printLine(u"Таблица узлов " + result.tableName + u" (" + u16Number(result.tableNumber) +
                      u" в DBNames).");
        }
        if (result.cachesReset != 0) {
            printLine(u"Кэши состава PARAMS сброшены (" + u16Number(result.cachesReset) + u").");
        }
        return 0;
    }

    if (subcommand == "setexchangeplan") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd setexchangeplan <база> <имя|uuid> "
                       u"[--new-name <имя>] [--synonym <текст>] [--comment <текст>] "
                       u"[--content <объекты>] [--code-length N] [--description-length N] "
                       u"[--distributed|--no-distributed] "
                       u"[--include-extensions|--no-include-extensions] [--dry-run] [--no-backup]");
            return 2;
        }
        const std::u16string target = v8::base::fromUtf8(args[4]);
        std::vector<v8::metadata::ExchangePlanInfo> plans;
        std::u16string error;
        if (!v8::metadata::listExchangePlans(paths[3], &plans, &error)) {
            printError(error);
            return 1;
        }
        const v8::metadata::ExchangePlanInfo* found = nullptr;
        for (const auto& plan : plans) {
            if (v8::base::equalsIgnoreCase(plan.uuid, target) ||
                v8::base::equalsIgnoreCase(plan.name, target)) {
                found = &plan;
                break;
            }
        }
        if (found == nullptr) {
            printError(u"План обмена не найден: " + target);
            return 1;
        }
        v8::metadata::ExchangePlanUpdate update;
        update.uuid = found->uuid;
        std::string synonym = v8::base::toUtf8(found->synonym);
        std::string comment = v8::base::toUtf8(found->comment);
        std::string content;
        bool contentGiven = false;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--new-name", value)) {
                update.name = v8::base::fromUtf8(value);
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (takeValue("--content", content)) {
                contentGiven = true;
            } else if (takeValue("--code-length", value)) {
                update.codeLength = static_cast<std::uint32_t>(std::stoul(value));
            } else if (takeValue("--description-length", value)) {
                update.descriptionLength = static_cast<std::uint32_t>(std::stoul(value));
            } else if (args[i] == "--distributed") {
                update.distributedInfoBase = true;
            } else if (args[i] == "--no-distributed") {
                update.distributedInfoBase = false;
            } else if (args[i] == "--include-extensions") {
                update.includeConfigurationExtensions = true;
            } else if (args[i] == "--no-include-extensions") {
                update.includeConfigurationExtensions = false;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        update.synonym = v8::base::fromUtf8(synonym);
        update.comment = v8::base::fromUtf8(comment);
        if (contentGiven) {
            update.content.emplace();
            for (const std::string& part : splitCommaList(content)) {
                v8::metadata::ExchangePlanContentItem item;
                item.metadata = v8::base::fromUtf8(part);
                update.content->push_back(std::move(item));
            }
        }
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ExchangePlanResult result;
        if (!v8::metadata::updateExchangePlan(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"План обмена «" + result.name + u"» сохранён");
        return 0;
    }

    if (subcommand == "removeexchangeplan") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd removeexchangeplan <база> <имя|uuid>");
            return 2;
        }
        const std::u16string target = v8::base::fromUtf8(args[4]);
        std::vector<v8::metadata::ExchangePlanInfo> plans;
        std::u16string error;
        if (!v8::metadata::listExchangePlans(paths[3], &plans, &error)) {
            printError(error);
            return 1;
        }
        const v8::metadata::ExchangePlanInfo* found = nullptr;
        for (const auto& plan : plans) {
            if (v8::base::equalsIgnoreCase(plan.uuid, target) ||
                v8::base::equalsIgnoreCase(plan.name, target)) {
                found = &plan;
                break;
            }
        }
        if (found == nullptr) {
            printError(u"План обмена не найден: " + target);
            return 1;
        }
        const std::u16string uuid = found->uuid;
        const std::u16string name = found->name;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeExchangePlan(*editor, uuid, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"План обмена «" + name + u"» удалён");
        return 0;
    }

    if (subcommand == "planattrs") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd planattrs <база> <план>");
            return 2;
        }
        std::vector<v8::metadata::AttributeResult> attributes;
        std::u16string error;
        if (!v8::metadata::listExchangePlanAttributes(paths[3], v8::base::fromUtf8(args[4]),
                                                      &attributes, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& attribute : attributes) {
            printLine(attribute.name + u"\t" + attribute.typeText + u"\t" +
                      attribute.synonym + u"\t" + attribute.comment);
        }
        return 0;
    }

    if (subcommand == "addplanattr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addplanattr <база> <план> <имя> "
                       u"[--type string[:N]|number[:D.F]|date|bool|ref:<Справочник>] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::ExchangePlanAttributeDraft draft;
        draft.plan = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        std::string synonym;
        std::string comment;
        const auto parseType = [](const std::string& spec,
                                  v8::metadata::ExchangePlanAttributeDraft* target) {
            const std::u16string type = v8::base::fromUtf8(spec);
            if (type.rfind(u"ref:", 0) == 0) {
                target->kind = v8::metadata::AttributeKind::Reference;
                target->referenceName = type.substr(4);
                return true;
            }
            if (type == u"date") {
                target->kind = v8::metadata::AttributeKind::Date;
                return true;
            }
            if (type == u"bool") {
                target->kind = v8::metadata::AttributeKind::Boolean;
                return true;
            }
            if (type.rfind(u"number", 0) == 0) {
                target->kind = v8::metadata::AttributeKind::Number;
                const std::size_t colon = type.find(u':');
                if (colon != std::u16string::npos) {
                    const std::u16string qualifiers = type.substr(colon + 1);
                    const std::size_t dot = qualifiers.find(u'.');
                    target->digits = static_cast<std::uint32_t>(
                        std::stoul(v8::base::toUtf8(qualifiers.substr(0, dot))));
                    if (dot != std::u16string::npos) {
                        target->fraction = static_cast<std::uint32_t>(
                            std::stoul(v8::base::toUtf8(qualifiers.substr(dot + 1))));
                    }
                }
                return true;
            }
            if (type.rfind(u"string", 0) == 0) {
                target->kind = v8::metadata::AttributeKind::String;
                const std::size_t colon = type.find(u':');
                if (colon != std::u16string::npos) {
                    target->length = static_cast<std::uint32_t>(
                        std::stoul(v8::base::toUtf8(type.substr(colon + 1))));
                }
                return true;
            }
            return false;
        };
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--type", value)) {
                if (!parseType(value, &draft)) {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(value));
                    return 2;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::AttributeResult result;
        if (!v8::metadata::addExchangePlanAttribute(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит плана «" + result.name + u"» создан и применён без платформы: " + result.uuid);
        return 0;
    }

    if (subcommand == "setplanattr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd setplanattr <база> <план> <имя> "
                       u"[--new-name <имя>] [--type …] [--synonym <текст>] "
                       u"[--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        const std::u16string plan = v8::base::fromUtf8(args[4]);
        const std::u16string name = v8::base::fromUtf8(args[5]);
        std::vector<v8::metadata::AttributeResult> attributes;
        std::u16string error;
        if (!v8::metadata::listExchangePlanAttributes(paths[3], plan, &attributes, &error)) {
            printError(error);
            return 1;
        }
        const v8::metadata::AttributeResult* found = nullptr;
        for (const auto& attribute : attributes) {
            if (v8::base::equalsIgnoreCase(attribute.name, name)) {
                found = &attribute;
                break;
            }
        }
        if (found == nullptr) {
            printError(u"Реквизит плана не найден: " + name);
            return 1;
        }
        v8::metadata::ExchangePlanAttributeUpdate update;
        update.plan = plan;
        update.name = found->name;
        std::string synonym = v8::base::toUtf8(found->synonym);
        std::string comment = v8::base::toUtf8(found->comment);
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--new-name", value)) {
                update.newName = v8::base::fromUtf8(value);
            } else if (takeValue("--type", value)) {
                const std::u16string type = v8::base::fromUtf8(value);
                if (type.rfind(u"ref:", 0) == 0) {
                    update.kind = v8::metadata::AttributeKind::Reference;
                    update.referenceName = type.substr(4);
                } else if (type == u"date") {
                    update.kind = v8::metadata::AttributeKind::Date;
                } else if (type == u"bool") {
                    update.kind = v8::metadata::AttributeKind::Boolean;
                } else if (type.rfind(u"number", 0) == 0) {
                    update.kind = v8::metadata::AttributeKind::Number;
                    const std::size_t colon = type.find(u':');
                    if (colon != std::u16string::npos) {
                        const std::u16string qualifiers = type.substr(colon + 1);
                        const std::size_t dot = qualifiers.find(u'.');
                        update.digits = static_cast<std::uint32_t>(
                            std::stoul(v8::base::toUtf8(qualifiers.substr(0, dot))));
                        if (dot != std::u16string::npos) {
                            update.fraction = static_cast<std::uint32_t>(
                                std::stoul(v8::base::toUtf8(qualifiers.substr(dot + 1))));
                        }
                    }
                } else if (type.rfind(u"string", 0) == 0) {
                    update.kind = v8::metadata::AttributeKind::String;
                    const std::size_t colon = type.find(u':');
                    if (colon != std::u16string::npos) {
                        update.length = static_cast<std::uint32_t>(
                            std::stoul(v8::base::toUtf8(type.substr(colon + 1))));
                    }
                } else {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(value));
                    return 2;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        update.synonym = v8::base::fromUtf8(synonym);
        update.comment = v8::base::fromUtf8(comment);
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::AttributeResult result;
        if (!v8::metadata::updateExchangePlanAttribute(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит плана «" + result.name + u"» сохранён и применён без платформы");
        return 0;
    }

    if (subcommand == "removeplanattr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removeplanattr <база> <план> <имя>");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeExchangePlanAttribute(*editor, v8::base::fromUtf8(args[4]),
                                                       v8::base::fromUtf8(args[5]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит плана «" + v8::base::fromUtf8(args[5]) + u"» удалён (применено без платформы)");
        return 0;
    }

    if (subcommand == "documentattrs") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd documentattrs <база> <документ>");
            return 2;
        }
        std::vector<v8::metadata::AttributeResult> attributes;
        std::u16string error;
        if (!v8::metadata::listDocumentAttributes(paths[3], v8::base::fromUtf8(args[4]),
                                                  &attributes, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& attribute : attributes) {
            printLine(attribute.name + u"\t" + attribute.typeText + u"\t" +
                      attribute.synonym + u"\t" + attribute.comment);
        }
        return 0;
    }

    if (subcommand == "adddocumentattr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd adddocumentattr <база> <документ> <имя> "
                       u"[--type string[:N]|number[:D.F]|date|bool|ref:<Catalog|Document>.<имя>] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::DocumentAttributeDraft draft;
        draft.document = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        std::string synonym;
        std::string comment;
        const auto parseType = [](const std::string& spec,
                                  v8::metadata::DocumentAttributeDraft* target) {
            const std::u16string type = v8::base::fromUtf8(spec);
            if (type.rfind(u"ref:", 0) == 0) {
                target->kind = v8::metadata::AttributeKind::Reference;
                target->referenceName = type.substr(4);
                return true;
            }
            if (type == u"date") {
                target->kind = v8::metadata::AttributeKind::Date;
                return true;
            }
            if (type == u"bool") {
                target->kind = v8::metadata::AttributeKind::Boolean;
                return true;
            }
            if (type.rfind(u"number", 0) == 0) {
                target->kind = v8::metadata::AttributeKind::Number;
                const std::size_t colon = type.find(u':');
                if (colon != std::u16string::npos) {
                    const std::u16string qualifiers = type.substr(colon + 1);
                    const std::size_t dot = qualifiers.find(u'.');
                    target->digits = static_cast<std::uint32_t>(
                        std::stoul(v8::base::toUtf8(qualifiers.substr(0, dot))));
                    if (dot != std::u16string::npos) {
                        target->fraction = static_cast<std::uint32_t>(
                            std::stoul(v8::base::toUtf8(qualifiers.substr(dot + 1))));
                    }
                }
                return true;
            }
            if (type.rfind(u"string", 0) == 0) {
                target->kind = v8::metadata::AttributeKind::String;
                const std::size_t colon = type.find(u':');
                if (colon != std::u16string::npos) {
                    target->length = static_cast<std::uint32_t>(
                        std::stoul(v8::base::toUtf8(type.substr(colon + 1))));
                }
                return true;
            }
            return false;
        };
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--type", value)) {
                if (!parseType(value, &draft)) {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(value));
                    return 2;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::AttributeResult result;
        if (!v8::metadata::addDocumentAttribute(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит документа «" + result.name +
                  u"» создан и применён без платформы: " + result.uuid);
        return 0;
    }

    if (subcommand == "setdocumentattr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd setdocumentattr <база> <документ> <имя> "
                       u"[--new-name <имя>] [--type …] [--synonym <текст>] "
                       u"[--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        const std::u16string document = v8::base::fromUtf8(args[4]);
        const std::u16string name = v8::base::fromUtf8(args[5]);
        std::vector<v8::metadata::AttributeResult> attributes;
        std::u16string error;
        if (!v8::metadata::listDocumentAttributes(paths[3], document, &attributes, &error)) {
            printError(error);
            return 1;
        }
        const v8::metadata::AttributeResult* found = nullptr;
        for (const auto& attribute : attributes) {
            if (v8::base::equalsIgnoreCase(attribute.name, name)) {
                found = &attribute;
                break;
            }
        }
        if (found == nullptr) {
            printError(u"Реквизит документа не найден: " + name);
            return 1;
        }
        v8::metadata::DocumentAttributeUpdate update;
        update.document = document;
        update.name = found->name;
        std::string synonym = v8::base::toUtf8(found->synonym);
        std::string comment = v8::base::toUtf8(found->comment);
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--new-name", value)) {
                update.newName = v8::base::fromUtf8(value);
            } else if (takeValue("--type", value)) {
                const std::u16string type = v8::base::fromUtf8(value);
                if (type.rfind(u"ref:", 0) == 0) {
                    update.kind = v8::metadata::AttributeKind::Reference;
                    update.referenceName = type.substr(4);
                } else if (type == u"date") {
                    update.kind = v8::metadata::AttributeKind::Date;
                } else if (type == u"bool") {
                    update.kind = v8::metadata::AttributeKind::Boolean;
                } else if (type.rfind(u"number", 0) == 0) {
                    update.kind = v8::metadata::AttributeKind::Number;
                    const std::size_t colon = type.find(u':');
                    if (colon != std::u16string::npos) {
                        const std::u16string qualifiers = type.substr(colon + 1);
                        const std::size_t dot = qualifiers.find(u'.');
                        update.digits = static_cast<std::uint32_t>(
                            std::stoul(v8::base::toUtf8(qualifiers.substr(0, dot))));
                        if (dot != std::u16string::npos) {
                            update.fraction = static_cast<std::uint32_t>(
                                std::stoul(v8::base::toUtf8(qualifiers.substr(dot + 1))));
                        }
                    }
                } else if (type.rfind(u"string", 0) == 0) {
                    update.kind = v8::metadata::AttributeKind::String;
                    const std::size_t colon = type.find(u':');
                    if (colon != std::u16string::npos) {
                        update.length = static_cast<std::uint32_t>(
                            std::stoul(v8::base::toUtf8(type.substr(colon + 1))));
                    }
                } else {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(value));
                    return 2;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        update.synonym = v8::base::fromUtf8(synonym);
        update.comment = v8::base::fromUtf8(comment);
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::AttributeResult result;
        if (!v8::metadata::updateDocumentAttribute(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит документа «" + result.name + u"» сохранён и применён без платформы");
        return 0;
    }

    if (subcommand == "removedocumentattr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removedocumentattr <база> <документ> <имя>");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeDocumentAttribute(*editor, v8::base::fromUtf8(args[4]),
                                                   v8::base::fromUtf8(args[5]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит документа «" + v8::base::fromUtf8(args[5]) +
                  u"» удалён (применено без платформы)");
        return 0;
    }

    if (subcommand == "documenttabulars") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd documenttabulars <база> <документ>");
            return 2;
        }
        return runOneCdDocumentTabulars(paths[3], args[4]);
    }

    if (subcommand == "adddocumenttabular") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd adddocumenttabular <база> <документ> <имя> "
                       u"[--synonym <текст>] [--comment <текст>] "
                       u"[--attribute <имя:string[:N]|number[:D.F]|date|bool|ref:<Catalog|"
                       u"Document>.<имя>>]... [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        v8::metadata::DocumentTabularSectionDraft draft;
        draft.document = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        for (std::size_t i = 6; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string name(flag);
                if (arg == name && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(name + "=", 0) == 0) {
                    value = arg.substr(name.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--synonym", value)) {
                draft.synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (takeValue("--comment", value)) {
                draft.comment = v8::base::fromUtf8(value);
                continue;
            }
            if (takeValue("--attribute", value)) {
                const std::size_t colon = value.find(':');
                if (colon == std::string::npos || colon == 0) {
                    printError(u"Реквизит ТЧ задаётся как <имя:тип>, например "
                               u"Количество:number:10.3");
                    return 2;
                }
                v8::metadata::DocumentAttributeDraft attribute;
                attribute.name = v8::base::fromUtf8(value.substr(0, colon));
                std::u16string typeError;
                if (!fillDocumentAttributeType(value.substr(colon + 1), &attribute, &typeError)) {
                    printError(typeError);
                    return 2;
                }
                draft.attributes.push_back(std::move(attribute));
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        return runOneCdAddDocumentTabularSection(paths[3], draft, options);
    }

    if (subcommand == "removedocumenttabular") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removedocumenttabular <база> <документ> <ТЧ>");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeDocumentTabularSection(*editor, v8::base::fromUtf8(args[4]),
                                                        v8::base::fromUtf8(args[5]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Табличная часть «" + v8::base::fromUtf8(args[5]) + u"» документа «" +
                  v8::base::fromUtf8(args[4]) + u"» удалена из описателя (применено)");
        return 0;
    }

    if (subcommand == "adddocumenttabularattr" || subcommand == "setdocumenttabularattr" ||
        subcommand == "removedocumenttabularattr") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd "
                       u"adddocumenttabularattr|setdocumenttabularattr|removedocumenttabularattr "
                       u"<база> <документ> <ТЧ> <имя> [--type <тип>] [--new-name <имя>] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::string type;
        std::string newName;
        std::string synonym;
        std::string comment;
        for (std::size_t i = 7; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string name(flag);
                if (arg == name && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(name + "=", 0) == 0) {
                    value = arg.substr(name.size() + 1);
                    return true;
                }
                return false;
            };
            if (takeValue("--type", type)) {
                continue;
            }
            if (takeValue("--new-name", newName)) {
                continue;
            }
            if (takeValue("--synonym", synonym)) {
                continue;
            }
            if (takeValue("--comment", comment)) {
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        const std::string mode =
            subcommand == "adddocumenttabularattr"
                ? "add"
                : (subcommand == "removedocumenttabularattr" ? "remove" : "set");
        if (mode == "add" && type.empty()) {
            printError(u"Укажите тип реквизита: --type <string[:N]|number[:D.F]|date|bool|"
                       u"ref:<Catalog|Document>.<имя>>");
            return 2;
        }
        return runOneCdDocumentTabularAttribute(paths[3], args[4], args[5], args[6], mode,
                                                newName, type, synonym, comment, options);
    }

    if (subcommand == "journalcolumns") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd journalcolumns <база> <журнал>");
            return 2;
        }
        std::vector<v8::metadata::DocumentJournalColumnInfo> columns;
        std::u16string error;
        if (!v8::metadata::listDocumentJournalColumns(paths[3], v8::base::fromUtf8(args[4]),
                                                      &columns, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& column : columns) {
            std::u16string references;
            for (const std::u16string& reference : column.references) {
                if (!references.empty()) {
                    references += u";";
                }
                references += reference;
            }
            printLine(column.name + u"\t" + column.synonym + u"\t" +
                      (column.indexed ? u"index" : u"dontindex") + u"\t" + references);
        }
        return 0;
    }

    if (subcommand == "addjournalcolumn") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addjournalcolumn <база> <журнал> <имя> "
                       u"--references <Document.<имя>.Attribute.<имя>>[;...] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::DocumentJournalColumnDraft draft;
        draft.journal = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        std::string synonym;
        std::string comment;
        std::string references;
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (takeValue("--references", references)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        if (references.empty()) {
            printError(u"Укажите реквизиты-цели: --references "
                       u"Document.<имя>.Attribute.<имя>[;...]");
            return 2;
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        draft.references = splitReferencePaths(references);
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::DocumentJournalColumnInfo result;
        if (!v8::metadata::addDocumentJournalColumn(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Графа «" + result.name +
                  u"» создана и применена без платформы: " + result.uuid);
        return 0;
    }

    if (subcommand == "setjournalcolumn" || subcommand == "removejournalcolumn") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd "
                       u"setjournalcolumn|removejournalcolumn <база> <журнал> <имя> "
                       u"[--new-name <имя>] [--references <пути>] [--synonym <текст>] "
                       u"[--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        const std::u16string journal = v8::base::fromUtf8(args[4]);
        const std::u16string name = v8::base::fromUtf8(args[5]);
        std::string newName;
        std::string synonym;
        std::string comment;
        std::string references;
        bool synonymGiven = false;
        bool commentGiven = false;
        bool referencesGiven = false;
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            if (takeValue("--new-name", newName)) {
            } else if (takeValue("--synonym", synonym)) {
                synonymGiven = true;
            } else if (takeValue("--comment", comment)) {
                commentGiven = true;
            } else if (takeValue("--references", references)) {
                referencesGiven = true;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (subcommand == "removejournalcolumn") {
            if (!v8::metadata::removeDocumentJournalColumn(*editor, journal, name, &error) ||
                !editor->save(&error)) {
                printError(error);
                return 1;
            }
            printLine(u"Графа «" + name + u"» журнала «" + journal +
                      u"» удалена из описателя (применено)");
            return 0;
        }
        v8::metadata::DocumentJournalColumnUpdate update;
        update.journal = journal;
        update.name = name;
        if (!newName.empty()) {
            update.newName = v8::base::fromUtf8(newName);
        }
        if (synonymGiven) {
            update.synonym = v8::base::fromUtf8(synonym);
        }
        if (commentGiven) {
            update.comment = v8::base::fromUtf8(comment);
        }
        if (referencesGiven) {
            update.references = splitReferencePaths(references);
        }
        v8::metadata::DocumentJournalColumnInfo result;
        if (!v8::metadata::updateDocumentJournalColumn(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Графа «" + result.name + u"» обновлена (применено)");
        return 0;
    }


    if (subcommand == "planforms") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd planforms <база> <план>");
            return 2;
        }
        std::vector<v8::metadata::ExchangePlanFormInfo> forms;
        std::u16string error;
        if (!v8::metadata::listExchangePlanForms(paths[3], v8::base::fromUtf8(args[4]), &forms,
                                                &error)) {
            printError(error);
            return 1;
        }
        for (const auto& form : forms) {
            printLine(form.uuid + u"\t" + form.name + u"\t" + form.synonym);
        }
        return 0;
    }

    if (subcommand == "addplanform") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addplanform <база> <план> <имя> "
                       u"[--synonym <текст>] [--from <форма>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::ExchangePlanFormDraft draft;
        draft.plan = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        std::string synonym;
        std::string source;
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--from", source)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.sourceForm = v8::base::fromUtf8(source);
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        std::u16string uuid;
        if (!v8::metadata::addExchangePlanForm(*editor, draft, &uuid, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Форма плана «" + draft.name + u"» создана и применена без платформы: " + uuid);
        return 0;
    }

    if (subcommand == "setplanform") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd setplanform <база> <план> <имя> "
                       u"[--new-name <имя>] [--synonym <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::ExchangePlanFormUpdate update;
        update.plan = v8::base::fromUtf8(args[4]);
        update.name = v8::base::fromUtf8(args[5]);
        std::string synonym;
        bool synonymGiven = false;
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--new-name", value)) {
                update.newName = v8::base::fromUtf8(value);
            } else if (takeValue("--synonym", synonym)) {
                synonymGiven = true;
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        if (synonymGiven) {
            update.synonym = v8::base::fromUtf8(synonym);
        } else {
            update.updateSynonym = false;
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::updateExchangePlanForm(*editor, update, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Форма плана «" + update.name + u"» сохранена и применена без платформы");
        return 0;
    }

    if (subcommand == "removeplanform") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removeplanform <база> <план> <имя>");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeExchangePlanForm(*editor, v8::base::fromUtf8(args[4]),
                                                  v8::base::fromUtf8(args[5]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Форма плана «" + v8::base::fromUtf8(args[5]) + u"» удалена (применено без платформы)");
        return 0;
    }

    if (subcommand == "sessionparams") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd sessionparams <база>");
            return 2;
        }
        std::vector<v8::metadata::SessionParameterInfo> parameters;
        std::u16string error;
        if (!v8::metadata::listSessionParameters(paths[3], &parameters, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& parameter : parameters) {
            printLine(parameter.name + u"\t" + parameter.typeText + u"\t" +
                      parameter.synonym);
        }
        return 0;
    }

    if (subcommand == "addsessionparam") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addsessionparam <база> <имя> "
                       u"[--type string|number[:D.F]|date|bool|ref:<Справочник>] "
                       u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::metadata::SessionParameterDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        std::string synonym;
        std::string comment;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string type;
            if (takeValue("--type", type)) {
                if (!parseSessionType(type, &draft)) {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(type));
                    return 2;
                }
            } else if (takeValue("--synonym", synonym)) {
            } else if (takeValue("--comment", comment)) {
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        draft.synonym = v8::base::fromUtf8(synonym);
        draft.comment = v8::base::fromUtf8(comment);
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::SessionParameterResult result;
        if (!v8::metadata::addSessionParameter(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        if (result.configurationCreated) {
            printLine(u"Создана первая конфигурация базы: «Конфигурация», язык «Русский».");
        }
        printLine(u"Параметр сеанса «" + result.name + u"» создан: " + result.uuid);
        if (result.cachesReset != 0) {
            printLine(u"Кэши метаданных PARAMS сброшены (" + u16Number(result.cachesReset) +
                      u"): платформа пересоберёт их при следующем изменении структуры базы.");
        }
        return 0;
    }

    if (subcommand == "setsessionparam") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd setsessionparam <база> <имя> "
                       u"[--new-name <имя>] [--type …] [--synonym <текст>] "
                       u"[--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        const std::u16string target = v8::base::fromUtf8(args[4]);
        std::vector<v8::metadata::SessionParameterInfo> parameters;
        std::u16string error;
        if (!v8::metadata::listSessionParameters(paths[3], &parameters, &error)) {
            printError(error);
            return 1;
        }
        const auto found = std::find_if(parameters.begin(), parameters.end(),
                                        [&](const auto& item) {
                                            return v8::base::equalsIgnoreCase(item.name, target);
                                        });
        if (found == parameters.end()) {
            printError(u"Параметр сеанса «" + target + u"» не найден");
            return 1;
        }
        v8::metadata::SessionParameterUpdate update;
        update.uuid = found->uuid;
        update.synonym = found->synonym;
        update.comment = found->comment;
        update.kind = found->kind;
        update.digits = found->digits;
        update.fraction = found->fraction;
        update.referenceName = found->referenceNames.empty() ? u""
                                                             : found->referenceNames.front();
        update.referenceTypeUuids = found->referenceTypeUuids;
        v8::storage::WriteOptions options;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string key(flag);
                if (args[i] == key && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (args[i].rfind(key + "=", 0) == 0) {
                    value = args[i].substr(key.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--new-name", value)) {
                update.newName = v8::base::fromUtf8(value);
            } else if (takeValue("--synonym", value)) {
                update.synonym = v8::base::fromUtf8(value);
            } else if (takeValue("--comment", value)) {
                update.comment = v8::base::fromUtf8(value);
            } else if (takeValue("--type", value)) {
                v8::metadata::SessionParameterDraft typeDraft;
                if (!parseSessionType(value, &typeDraft)) {
                    printError(u"Неизвестный тип: " + v8::base::fromUtf8(value));
                    return 2;
                }
                update.kind = typeDraft.kind;
                update.digits = typeDraft.digits;
                update.fraction = typeDraft.fraction;
                update.referenceName = typeDraft.referenceName;
                update.referenceTypeUuids.clear();
            } else if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::SessionParameterResult result;
        if (!v8::metadata::updateSessionParameter(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Параметр сеанса «" + result.name + u"» сохранён");
        return 0;
    }

    if (subcommand == "plancommandmodule") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd plancommandmodule <база> <план> <команда> "
                       u"[--out <файл>]");
            return 2;
        }
        std::u16string text;
        bool present = false;
        std::u16string error;
        if (!v8::metadata::readExchangePlanCommandModule(
                paths[3], v8::base::fromUtf8(args[4]), v8::base::fromUtf8(args[5]), &text,
                &present, &error)) {
            printError(error);
            return 1;
        }
        if (args.size() >= 8 && args[6] == "--out") {
            std::ofstream stream(std::filesystem::path(args[7]), std::ios::binary | std::ios::trunc);
            if (!stream) {
                printError(u"Не удалось открыть файл для записи: " + v8::base::fromUtf8(args[7]));
                return 1;
            }
            const std::string bytes = v8::base::toUtf8(text);
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (!stream) {
                printError(u"Не удалось записать файл: " + v8::base::fromUtf8(args[7]));
                return 1;
            }
            printLine(u"Модуль команды выгружен в " + v8::base::fromUtf8(args[7]));
            return 0;
        }
        if (!present) {
            printLine(u"(модуль команды отсутствует)");
        } else {
            printLine(text);
        }
        return 0;
    }

    if (subcommand == "setplancommandmodule") {
        if (args.size() < 8 || args[6] != "--file") {
            printError(u"Использование: v8tool 1cd setplancommandmodule <база> <план> "
                       u"<команда> --file <модуль.bsl>");
            return 2;
        }
        std::u16string readError;
        const std::u16string text = readSource(v8::base::fromUtf8(args[7]), &readError);
        if (!readError.empty()) {
            printError(readError);
            return 1;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ModuleUpdateResult result;
        if (!v8::metadata::updateExchangePlanCommandModule(
                *editor, v8::base::fromUtf8(args[4]), v8::base::fromUtf8(args[5]), text,
                &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(result.created ? u"Модуль команды создан: " + result.elementName
                                 : u"Модуль команды сохранён: " + result.elementName);
        return 0;
    }

    if (subcommand == "filtercriteria") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd filtercriteria <база>");
            return 2;
        }
        std::vector<v8::metadata::FilterCriterionInfo> criteria;
        std::u16string error;
        if (!v8::metadata::listFilterCriteria(paths[3], &criteria, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& criterion : criteria) {
            std::u16string line = criterion.uuid + u"\t" + criterion.name + u"\t" + criterion.synonym;
            line += u"\tтипы: ";
            for (std::size_t i = 0; i < criterion.types.size(); ++i) {
                if (i != 0) {
                    line += u",";
                }
                line += criterion.types[i];
            }
            if (!criterion.content.empty()) {
                line += u"\tсостав: ";
                for (std::size_t i = 0; i < criterion.content.size(); ++i) {
                    if (i != 0) {
                        line += u",";
                    }
                    line += criterion.content[i];
                }
            }
            printLine(line);
        }
        return 0;
    }

    if (subcommand == "addfiltercriterion") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addfiltercriterion <база> <имя> "
                       u"--type Catalog.<справочник> [--synonym <текст>] [--comment <текст>] "
                       u"[--content <пути>]");
            return 2;
        }
        v8::metadata::FilterCriterionDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        for (std::size_t i = 5; i < args.size(); ++i) {
            if ((args[i] == "--type" || args[i] == "--synonym" || args[i] == "--comment" ||
                 args[i] == "--content") &&
                i + 1 < args.size()) {
                const std::string key = args[i];
                const std::u16string value = v8::base::fromUtf8(args[++i]);
                if (key == "--type") {
                    draft.types.push_back(value);
                } else if (key == "--synonym") {
                    draft.synonym = value;
                } else if (key == "--comment") {
                    draft.comment = value;
                } else {
                    std::size_t start = 0;
                    while (start <= value.size()) {
                        const std::size_t comma = value.find(u',', start);
                        const std::u16string part = v8::base::trim(
                            std::u16string_view(value).substr(
                                start, comma == std::u16string::npos ? std::u16string::npos
                                                                    : comma - start));
                        if (!part.empty()) {
                            draft.content.push_back(part);
                        }
                        if (comma == std::u16string::npos) {
                            break;
                        }
                        start = comma + 1;
                    }
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::FilterCriterionResult result;
        if (!v8::metadata::addFilterCriterion(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Критерий отбора «" + draft.name + u"» создан: " + result.uuid);
        return 0;
    }

    if (subcommand == "setfiltercriterion") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd setfiltercriterion <база> <имя> "
                       u"[--new-name <имя>] [--type ...] [--synonym <текст>] [--comment <текст>] "
                       u"[--content <пути>]");
            return 2;
        }
        v8::metadata::FilterCriterionUpdate update;
        update.name = v8::base::fromUtf8(args[4]);
        for (std::size_t i = 5; i < args.size(); ++i) {
            if ((args[i] == "--new-name" || args[i] == "--type" || args[i] == "--synonym" ||
                 args[i] == "--comment" || args[i] == "--content") &&
                i + 1 < args.size()) {
                const std::string key = args[i];
                const std::u16string value = v8::base::fromUtf8(args[++i]);
                if (key == "--new-name") {
                    update.newName = value;
                } else if (key == "--type") {
                    update.types.push_back(value);
                    update.updateTypes = true;
                } else if (key == "--synonym") {
                    update.synonym = value;
                } else if (key == "--comment") {
                    update.comment = value;
                } else {
                    update.updateContent = true;
                    std::size_t start = 0;
                    while (start <= value.size()) {
                        const std::size_t comma = value.find(u',', start);
                        const std::u16string part = v8::base::trim(
                            std::u16string_view(value).substr(
                                start, comma == std::u16string::npos ? std::u16string::npos
                                                                    : comma - start));
                        if (!part.empty()) {
                            update.content.push_back(part);
                        }
                        if (comma == std::u16string::npos) {
                            break;
                        }
                        start = comma + 1;
                    }
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::FilterCriterionResult result;
        if (!v8::metadata::updateFilterCriterion(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Критерий отбора «" + result.name + u"» сохранён");
        return 0;
    }

    if (subcommand == "removefiltercriterion") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd removefiltercriterion <база> <имя>");
            return 2;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeFilterCriterion(*editor, v8::base::fromUtf8(args[4]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Критерий отбора «" + v8::base::fromUtf8(args[4]) + u"» удалён");
        return 0;
    }

    if (subcommand == "eventsubscriptions") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd eventsubscriptions <база>");
            return 2;
        }
        std::vector<v8::metadata::EventSubscriptionInfo> subscriptions;
        std::u16string error;
        if (!v8::metadata::listEventSubscriptions(paths[3], &subscriptions, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& subscription : subscriptions) {
            std::u16string line = subscription.uuid + u"\t" + subscription.name + u"\t" +
                                  subscription.synonym + u"\t" + subscription.event + u"\t" +
                                  subscription.handler + u"\tисточники: ";
            for (std::size_t i = 0; i < subscription.sources.size(); ++i) {
                if (i != 0) {
                    line += u",";
                }
                line += subscription.sources[i];
            }
            printLine(line);
        }
        return 0;
    }

    if (subcommand == "addeventsubscription") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addeventsubscription <база> <имя> "
                       u"--source Catalog.<имя> --event BeforeWrite "
                       u"--handler CommonModule.<модуль>.<метод> [--synonym <текст>] "
                       u"[--comment <текст>]");
            return 2;
        }
        v8::metadata::EventSubscriptionDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        for (std::size_t i = 5; i < args.size(); ++i) {
            if ((args[i] == "--source" || args[i] == "--sources" || args[i] == "--event" ||
                 args[i] == "--handler" || args[i] == "--synonym" || args[i] == "--comment") &&
                i + 1 < args.size()) {
                const std::string key = args[i];
                const std::u16string value = v8::base::fromUtf8(args[++i]);
                if (key == "--source") {
                    draft.sources.push_back(value);
                } else if (key == "--sources") {
                    std::size_t start = 0;
                    while (start <= value.size()) {
                        const std::size_t comma = value.find(u',', start);
                        const std::u16string part = v8::base::trim(
                            std::u16string_view(value).substr(
                                start, comma == std::u16string::npos ? std::u16string::npos
                                                                    : comma - start));
                        if (!part.empty()) {
                            draft.sources.push_back(part);
                        }
                        if (comma == std::u16string::npos) {
                            break;
                        }
                        start = comma + 1;
                    }
                } else if (key == "--event") {
                    draft.event = value;
                } else if (key == "--handler") {
                    draft.handler = value;
                } else if (key == "--synonym") {
                    draft.synonym = value;
                } else {
                    draft.comment = value;
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::EventSubscriptionResult result;
        if (!v8::metadata::addEventSubscription(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Подписка на событие «" + draft.name + u"» создана: " + result.uuid);
        return 0;
    }

    if (subcommand == "seteventsubscription") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd seteventsubscription <база> <имя> "
                       u"[--new-name <имя>] [--source ...] [--event <событие>] "
                       u"[--handler <модуль>.<метод>] [--synonym <текст>] [--comment <текст>]");
            return 2;
        }
        v8::metadata::EventSubscriptionUpdate update;
        update.name = v8::base::fromUtf8(args[4]);
        for (std::size_t i = 5; i < args.size(); ++i) {
            if ((args[i] == "--new-name" || args[i] == "--source" || args[i] == "--sources" ||
                 args[i] == "--event" || args[i] == "--handler" || args[i] == "--synonym" ||
                 args[i] == "--comment") &&
                i + 1 < args.size()) {
                const std::string key = args[i];
                const std::u16string value = v8::base::fromUtf8(args[++i]);
                if (key == "--new-name") {
                    update.newName = value;
                } else if (key == "--source") {
                    update.updateSources = true;
                    update.sources.push_back(value);
                } else if (key == "--sources") {
                    update.updateSources = true;
                    std::size_t start = 0;
                    while (start <= value.size()) {
                        const std::size_t comma = value.find(u',', start);
                        const std::u16string part = v8::base::trim(
                            std::u16string_view(value).substr(
                                start, comma == std::u16string::npos ? std::u16string::npos
                                                                    : comma - start));
                        if (!part.empty()) {
                            update.sources.push_back(part);
                        }
                        if (comma == std::u16string::npos) {
                            break;
                        }
                        start = comma + 1;
                    }
                } else if (key == "--event") {
                    update.updateEvent = true;
                    update.event = value;
                } else if (key == "--handler") {
                    update.updateHandler = true;
                    update.handler = value;
                } else if (key == "--synonym") {
                    update.synonym = value;
                } else {
                    update.comment = value;
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::EventSubscriptionResult result;
        if (!v8::metadata::updateEventSubscription(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Подписка на событие «" + result.name + u"» сохранена");
        return 0;
    }

    if (subcommand == "removeeventsubscription") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd removeeventsubscription <база> <имя>");
            return 2;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeEventSubscription(*editor, v8::base::fromUtf8(args[4]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Подписка на событие «" + v8::base::fromUtf8(args[4]) + u"» удалена");
        return 0;
    }

    if (subcommand == "scheduledjobs") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd scheduledjobs <база>");
            return 2;
        }
        std::vector<v8::metadata::ScheduledJobInfo> jobs;
        std::u16string error;
        if (!v8::metadata::listScheduledJobs(paths[3], &jobs, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& job : jobs) {
            std::u16string line = job.uuid + u"\t" + job.name + u"\t" + job.synonym + u"\t" +
                                  job.method + u"\t" +
                                  (job.use ? u"используется" : u"выключено") + u"\t" +
                                  (job.predefined ? u"предопределённое" : u"обычное") +
                                  u"\tповторы " +
                                  v8::base::fromUtf8(std::to_string(job.restartCountOnFailure)) +
                                  u"/" +
                                  v8::base::fromUtf8(std::to_string(job.restartIntervalOnFailure)) +
                                  u"\t" + v8::metadata::scheduledJobScheduleText(job.schedule);
            printLine(line);
        }
        return 0;
    }

    if (subcommand == "addscheduledjob") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addscheduledjob <база> <имя> "
                       u"--method CommonModule.<модуль>.<метод> [--synonym <текст>] "
                       u"[--comment <текст>] [--key <текст>] [--description <текст>] "
                       u"[--no-use] [--predefined] [--restart-count N] "
                       u"[--restart-interval N] [--schedule <расписание>]");
            return 2;
        }
        v8::metadata::ScheduledJobDraft draft;
        draft.name = v8::base::fromUtf8(args[4]);
        std::u16string error;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& key = args[i];
            if (key == "--use") {
                draft.use = true;
                continue;
            }
            if (key == "--no-use") {
                draft.use = false;
                continue;
            }
            if (key == "--predefined") {
                draft.predefined = true;
                continue;
            }
            if (key == "--no-predefined") {
                draft.predefined = false;
                continue;
            }
            if (i + 1 >= args.size()) {
                printError(u"У параметра «" + v8::base::fromUtf8(key) + u"» нет значения");
                return 2;
            }
            const std::string value = args[++i];
            if (key == "--method") {
                draft.method = v8::base::fromUtf8(value);
            } else if (key == "--synonym") {
                draft.synonym = v8::base::fromUtf8(value);
            } else if (key == "--comment") {
                draft.comment = v8::base::fromUtf8(value);
            } else if (key == "--key") {
                draft.key = v8::base::fromUtf8(value);
            } else if (key == "--description") {
                draft.description = v8::base::fromUtf8(value);
            } else if (key == "--restart-count" || key == "--restart-interval") {
                int number = 0;
                if (!parseScheduleInt(value, &number)) {
                    printError(u"Для «" + v8::base::fromUtf8(key) + u"» ожидается целое число");
                    return 2;
                }
                if (key == "--restart-count") {
                    draft.restartCountOnFailure = number;
                } else {
                    draft.restartIntervalOnFailure = number;
                }
            } else if (isScheduledJobScheduleMode(key)) {
                if (!applyScheduledJobScheduleMode(key, value, &draft.schedule, &error)) {
                    printError(error);
                    return 2;
                }
            } else {
                bool badValue = false;
                if (!applyScheduledJobScheduleField(key, value, &draft.schedule, &error,
                                                    &badValue)) {
                    printError(u"Неизвестный параметр «" + v8::base::fromUtf8(key) + u"»");
                    return 2;
                }
                if (badValue) {
                    printError(error);
                    return 2;
                }
            }
        }
        if (draft.method.empty()) {
            printError(u"Не указан метод: --method CommonModule.<модуль>.<метод>");
            return 2;
        }
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ScheduledJobResult result;
        if (!v8::metadata::addScheduledJob(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Регламентное задание «" + draft.name + u"» создано: " + result.uuid);
        return 0;
    }

    if (subcommand == "setscheduledjob") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd setscheduledjob <база> <имя> "
                       u"[--new-name <имя>] [--method <модуль>.<метод>] [--use|--no-use] "
                       u"[--predefined|--no-predefined] [--restart-count N] "
                       u"[--restart-interval N] [--schedule ...] [--begin-time ЧЧ:ММ] "
                       u"[--weekdays 1,3,5] [--months 1,6] [--repeat N] "
                       u"[--synonym <текст>] [--comment <текст>] [--key <текст>] "
                       u"[--description <текст>]");
            return 2;
        }
        std::u16string error;
        v8::metadata::ScheduledJobInfo current;
        if (!v8::metadata::readScheduledJob(paths[3], v8::base::fromUtf8(args[4]), &current,
                                            &error)) {
            printError(error);
            return 1;
        }
        v8::metadata::ScheduledJobUpdate update;
        update.name = current.name;
        update.schedule = current.schedule;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& key = args[i];
            if (key == "--use" || key == "--no-use") {
                update.updateUse = true;
                update.use = key == "--use";
                continue;
            }
            if (key == "--predefined" || key == "--no-predefined") {
                update.updatePredefined = true;
                update.predefined = key == "--predefined";
                continue;
            }
            if (i + 1 >= args.size()) {
                printError(u"У параметра «" + v8::base::fromUtf8(key) + u"» нет значения");
                return 2;
            }
            const std::string value = args[++i];
            if (key == "--new-name") {
                update.newName = v8::base::fromUtf8(value);
            } else if (key == "--method") {
                update.updateMethod = true;
                update.method = v8::base::fromUtf8(value);
            } else if (key == "--synonym") {
                update.updateSynonym = true;
                update.synonym = v8::base::fromUtf8(value);
            } else if (key == "--comment") {
                update.updateComment = true;
                update.comment = v8::base::fromUtf8(value);
            } else if (key == "--key") {
                update.updateKey = true;
                update.key = v8::base::fromUtf8(value);
            } else if (key == "--description") {
                update.updateDescription = true;
                update.description = v8::base::fromUtf8(value);
            } else if (key == "--restart-count" || key == "--restart-interval") {
                int number = 0;
                if (!parseScheduleInt(value, &number)) {
                    printError(u"Для «" + v8::base::fromUtf8(key) + u"» ожидается целое число");
                    return 2;
                }
                if (key == "--restart-count") {
                    update.restartCountOnFailure = number;
                } else {
                    update.restartIntervalOnFailure = number;
                }
                update.updateRestart = true;
            } else if (isScheduledJobScheduleMode(key)) {
                if (!applyScheduledJobScheduleMode(key, value, &update.schedule, &error)) {
                    printError(error);
                    return 2;
                }
                update.updateSchedule = true;
            } else {
                bool badValue = false;
                if (!applyScheduledJobScheduleField(key, value, &update.schedule, &error,
                                                    &badValue)) {
                    printError(u"Неизвестный параметр «" + v8::base::fromUtf8(key) + u"»");
                    return 2;
                }
                if (badValue) {
                    printError(error);
                    return 2;
                }
                update.updateSchedule = true;
            }
        }
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ScheduledJobResult result;
        if (!v8::metadata::updateScheduledJob(*editor, update, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Регламентное задание «" + result.name + u"» сохранено");
        return 0;
    }

    if (subcommand == "removescheduledjob") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd removescheduledjob <база> <имя>");
            return 2;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeScheduledJob(*editor, v8::base::fromUtf8(args[4]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Регламентное задание «" + v8::base::fromUtf8(args[4]) + u"» удалено");
        return 0;
    }

    if (subcommand == "plancommands") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd plancommands <база> <план>");
            return 2;
        }
        std::vector<v8::metadata::ExchangePlanCommandInfo> commands;
        std::u16string error;
        if (!v8::metadata::listExchangePlanCommands(paths[3], v8::base::fromUtf8(args[4]),
                                                    &commands, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& command : commands) {
            printLine(command.uuid + u"\t" + command.name + u"\t" + command.synonym);
        }
        return 0;
    }

    if (subcommand == "addplancommand") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addplancommand <база> <план> <имя> "
                       u"[--synonym <текст>] [--comment <текст>]");
            return 2;
        }
        v8::metadata::ExchangePlanCommandDraft draft;
        draft.plan = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        for (std::size_t i = 6; i < args.size(); ++i) {
            if ((args[i] == "--synonym" || args[i] == "--comment") && i + 1 < args.size()) {
                if (args[i] == "--synonym") {
                    draft.synonym = v8::base::fromUtf8(args[++i]);
                } else {
                    draft.comment = v8::base::fromUtf8(args[++i]);
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        std::u16string uuid;
        if (!v8::metadata::addExchangePlanCommand(*editor, draft, &uuid, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Команда плана «" + draft.name + u"» создана: " + uuid);
        return 0;
    }

    if (subcommand == "setplancommand") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd setplancommand <база> <план> <имя> "
                       u"[--new-name <имя>] [--synonym <текст>] [--comment <текст>]");
            return 2;
        }
        v8::metadata::ExchangePlanCommandUpdate update;
        update.plan = v8::base::fromUtf8(args[4]);
        update.name = v8::base::fromUtf8(args[5]);
        for (std::size_t i = 6; i < args.size(); ++i) {
            if ((args[i] == "--new-name" || args[i] == "--synonym" || args[i] == "--comment") &&
                i + 1 < args.size()) {
                const std::string key = args[i];
                const std::u16string value = v8::base::fromUtf8(args[++i]);
                if (key == "--new-name") {
                    update.newName = value;
                } else if (key == "--synonym") {
                    update.synonym = value;
                } else {
                    update.comment = value;
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::updateExchangePlanCommand(*editor, update, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Команда плана «" + update.name + u"» сохранена");
        return 0;
    }

    if (subcommand == "removeplancommand") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removeplancommand <база> <план> <имя>");
            return 2;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeExchangePlanCommand(*editor, v8::base::fromUtf8(args[4]),
                                                     v8::base::fromUtf8(args[5]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Команда плана «" + v8::base::fromUtf8(args[5]) + u"» удалена");
        return 0;
    }

    if (subcommand == "plantabulars") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd plantabulars <база> <план>");
            return 2;
        }
        std::vector<v8::metadata::ExchangePlanTabularSectionInfo> sections;
        std::u16string error;
        if (!v8::metadata::listExchangePlanTabularSections(paths[3], v8::base::fromUtf8(args[4]),
                                                           &sections, &error)) {
            printError(error);
            return 1;
        }
        for (const auto& section : sections) {
            printLine(section.uuid + u"\t" + section.name + u"\t" +
                      u16Number(section.tableNumber) + u"\t" + section.tableName);
        }
        return 0;
    }

    if (subcommand == "addplantabular") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addplantabular <база> <план> <имя> "
                       u"[--synonym <текст>] [--comment <текст>]");
            return 2;
        }
        v8::metadata::ExchangePlanTabularSectionDraft draft;
        draft.plan = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        for (std::size_t i = 6; i < args.size(); ++i) {
            if ((args[i] == "--synonym" || args[i] == "--comment") && i + 1 < args.size()) {
                if (args[i] == "--synonym") {
                    draft.synonym = v8::base::fromUtf8(args[++i]);
                } else {
                    draft.comment = v8::base::fromUtf8(args[++i]);
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::ExchangePlanTabularSectionInfo result;
        if (!v8::metadata::addExchangePlanTabularSection(*editor, draft, &result, &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Табличная часть плана «" + draft.name + u"» создана: " + result.uuid);
        return 0;
    }

    if (subcommand == "removeplantabular") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removeplantabular <база> <план> <ТЧ>");
            return 2;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeExchangePlanTabularSection(
                *editor, v8::base::fromUtf8(args[4]), v8::base::fromUtf8(args[5]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Табличная часть плана «" + v8::base::fromUtf8(args[5]) + u"» удалена");
        return 0;
    }

    if (subcommand == "addplantabattr") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd addplantabattr <база> <план> <ТЧ> <имя> "
                       u"[--type …] [--synonym] [--comment]");
            return 2;
        }
        v8::metadata::CatalogAttributeDraft draft;
        draft.name = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--type" && i + 1 < args.size()) {
                const std::string type = args[++i];
                if (type.rfind("string", 0) == 0) {
                    draft.kind = v8::metadata::AttributeKind::String;
                    const std::size_t colon = type.find(':');
                    draft.length = colon == std::string::npos ? 20 : static_cast<std::uint32_t>(
                                                                       std::strtoul(type.c_str() + colon + 1,
                                                                                    nullptr, 10));
                } else if (type.rfind("number", 0) == 0) {
                    draft.kind = v8::metadata::AttributeKind::Number;
                    const std::size_t colon = type.find(':');
                    if (colon != std::string::npos) {
                        const std::string q = type.substr(colon + 1);
                        const std::size_t dot = q.find('.');
                        draft.digits = static_cast<std::uint32_t>(
                            std::strtoul(q.substr(0, dot).c_str(), nullptr, 10));
                        if (dot != std::string::npos) {
                            draft.fraction = static_cast<std::uint32_t>(
                                std::strtoul(q.c_str() + dot + 1, nullptr, 10));
                        }
                    }
                } else if (type == "date") {
                    draft.kind = v8::metadata::AttributeKind::Date;
                } else if (type == "bool") {
                    draft.kind = v8::metadata::AttributeKind::Boolean;
                } else if (type.rfind("ref:", 0) == 0) {
                    draft.kind = v8::metadata::AttributeKind::Reference;
                    draft.referenceName = v8::base::fromUtf8(type.substr(4));
                }
            } else if ((args[i] == "--synonym" || args[i] == "--comment") && i + 1 < args.size()) {
                if (args[i] == "--synonym") {
                    draft.synonym = v8::base::fromUtf8(args[++i]);
                } else {
                    draft.comment = v8::base::fromUtf8(args[++i]);
                }
            }
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        v8::metadata::AttributeResult result;
        if (!v8::metadata::addExchangePlanTabularAttribute(
                *editor, v8::base::fromUtf8(args[4]), v8::base::fromUtf8(args[5]), draft, &result,
                &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит ТЧ плана «" + result.name + u"» создан: " + result.uuid);
        return 0;
    }

    if (subcommand == "removeplantabattr") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd removeplantabattr <база> <план> <ТЧ> <имя>");
            return 2;
        }
        std::u16string error;
        v8::storage::WriteOptions options;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeExchangePlanTabularAttribute(
                *editor, v8::base::fromUtf8(args[4]), v8::base::fromUtf8(args[5]),
                v8::base::fromUtf8(args[6]), &error) ||
            !editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит ТЧ плана «" + v8::base::fromUtf8(args[6]) + u"» удалён");
        return 0;
    }

    if (subcommand == "addcatalog") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd addcatalog <база> <имя> [--stage] "
                       u"[--uuid <uuid>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::string uuid;
        bool stage = false;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            if (arg == "--stage") {
                stage = true;
                continue;
            }
            if (arg == "--uuid" && i + 1 < args.size()) {
                uuid = args[++i];
                continue;
            }
            if (arg.rfind("--uuid=", 0) == 0) {
                uuid = arg.substr(7);
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        return runOneCdAddCatalog(paths[3], args[4], uuid, stage, options);
    }
    if (subcommand == "createbase") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd createbase <файл.1CD>");
            return 2;
        }
        std::u16string error;
        if (!v8::storage::createEmptyDatabase(paths[3], &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Создана пустая база: " + paths[3].u16string());
        return 0;
    }
    if (subcommand == "initconfig") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool 1cd initconfig <база> [--name <имя>] "
                       u"[--uuid <uuid>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::string name;
        std::string uuid;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            if (arg == "--name" && i + 1 < args.size()) {
                name = args[++i];
                continue;
            }
            if (arg.rfind("--name=", 0) == 0) {
                name = arg.substr(7);
                continue;
            }
            if (arg == "--uuid" && i + 1 < args.size()) {
                uuid = args[++i];
                continue;
            }
            if (arg.rfind("--uuid=", 0) == 0) {
                uuid = arg.substr(7);
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        return runOneCdInitConfig(paths[3], name, uuid, options);
    }
    if (subcommand == "update") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd update <база> <справочник> "
                       u"[--name <новое>] [--synonym <текст>] [--comment <текст>] "
                       u"[--object-presentation <текст>] [--list-presentation <текст>] "
                       u"[--extended-object-presentation|--extended-list-presentation|--explanation] "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        v8::metadata::CatalogUpdate update;
        bool anyChange = false;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* prefix, std::string& value) {
                const std::string flag(prefix);
                if (arg == flag && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(flag + "=", 0) == 0) {
                    value = arg.substr(flag.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--name", value)) {
                update.name = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--synonym", value)) {
                update.synonym = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--comment", value)) {
                update.comment = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--object-presentation", value)) {
                update.objectPresentation = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--extended-object-presentation", value)) {
                update.extendedObjectPresentation = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--list-presentation", value)) {
                update.listPresentation = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--extended-list-presentation", value)) {
                update.extendedListPresentation = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            if (takeValue("--explanation", value)) {
                update.explanation = v8::base::fromUtf8(value);
                anyChange = true;
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        if (!anyChange) {
            printError(u"Укажите, что изменить: --name, --synonym или --comment");
            return 2;
        }
        return runOneCdUpdate(paths[3], args[4], update, options);
    }
    if (subcommand == "module" || subcommand == "setmodule") {
        if (args.size() < 6) {
            printError(subcommand == "module"
                           ? u"Использование: v8tool 1cd module <база> <справочник> "
                             u"<object|manager> [--out <файл>]"
                           : u"Использование: v8tool 1cd setmodule <база> <справочник> "
                             u"<object|manager> --file <файл.bsl> [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::string out;
        std::string file;
        bool haveFile = false;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* prefix, std::string& value) {
                const std::string flag(prefix);
                if (arg == flag && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(flag + "=", 0) == 0) {
                    value = arg.substr(flag.size() + 1);
                    return true;
                }
                return false;
            };
            if (takeValue("--out", out)) {
                continue;
            }
            if (takeValue("--file", file)) {
                haveFile = true;
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        if (subcommand == "module") {
            return runOneCdModule(paths[3], args[4], args[5], out);
        }
        if (!haveFile) {
            printError(u"Укажите файл модуля: --file <файл.bsl>");
            return 2;
        }
        return runOneCdSetModule(paths[3], args[4], args[5], file, options);
    }
    if (subcommand == "getblob") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd getblob <база> <таблица> <имя> [файл]");
            return 2;
        }
        return runOneCdGetBlob(paths[3], args[4], args[5], args.size() > 6 ? args[6] : std::string());
    }
    if (subcommand == "putraw") {
        if (args.size() < 8) {
            printError(u"Использование: v8tool 1cd putraw <база> <таблица> <запись> <поле> <файл>");
            return 2;
        }
        return runOneCdPutRaw(paths[3], args[4],
                              static_cast<std::uint32_t>(std::strtoul(args[5].c_str(), nullptr, 10)),
                              args[6], args[7]);
    }
    if (subcommand == "clearcaches") {
        bool dryRun = false;
        bool all = false;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                dryRun = true;
            } else if (args[i] == "--all") {
                all = true;
            }
        }
        return runOneCdClearCaches(paths[3], dryRun, all);
    }
    if (subcommand == "removeattribute") {
        bool dryRun = false;
        std::vector<std::string> positional;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                dryRun = true;
            } else {
                positional.push_back(args[i]);
            }
        }
        if (positional.size() < 2) {
            printError(u"Использование: v8tool 1cd removeattribute <база> <справочник> <имя> "
                       u"[--dry-run]");
            return 2;
        }
        return runOneCdRemoveAttribute(paths[3], positional[0], positional[1], dryRun);
    }
    if (subcommand == "purgecache") {
        std::u16string cacheError;
        const std::size_t purged =
            v8::metadata::invalidatePlatformCache(paths[3], &cacheError);
        printLine(u"Сброшено кэшей 1С: " + u16Number(static_cast<std::uint32_t>(purged)));
        return 0;
    }
    if (subcommand == "syncschema") {
        bool dryRun = false;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                dryRun = true;
            }
        }
        return runOneCdSyncSchema(paths[3], dryRun);
    }
    if (subcommand == "apply") {
        bool dryRun = false;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                dryRun = true;
            }
        }
        return runOneCdApply(paths[3], dryRun);
    }
    if (subcommand == "addfield") {
        bool dryRun = false;
        std::vector<std::string> positional;
        for (std::size_t i = 4; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                dryRun = true;
            } else {
                positional.push_back(args[i]);
            }
        }
        if (positional.size() < 3) {
            printError(u"Использование: v8tool 1cd addfield <база> <таблица> <имя> "
                       u"<string[:N]|number[:D.F]|bool> [--dry-run]");
            return 2;
        }
        return runOneCdAddField(paths[3], positional[0], positional[1], positional[2], dryRun);
    }
    if (subcommand == "blobfield") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool 1cd blobfield <база> <таблица> <запись> <поле> [файл]");
            return 2;
        }
        return runOneCdBlobField(paths[3], args[4],
                                 static_cast<std::uint32_t>(std::strtoul(args[5].c_str(), nullptr, 10)),
                                 args[6], args.size() > 7 ? args[7] : std::string());
    }
    if (subcommand == "attributes") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd attributes <база> <справочник>");
            return 2;
        }
        return runOneCdAttributes(paths[3], args[4]);
    }
    if (subcommand == "removetabsection") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd removetabsection <база> <справочник> <ТЧ> "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        for (std::size_t i = 6; i < args.size(); ++i) {
            if (args[i] == "--dry-run") {
                options.dryRun = true;
            } else if (args[i] == "--no-backup") {
                options.backup = false;
            }
        }
        std::u16string error;
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(paths[3], options, &error);
        if (editor == nullptr) {
            printError(error);
            return 1;
        }
        if (!v8::metadata::removeTabularSection(*editor, v8::base::fromUtf8(args[4]),
                                                v8::base::fromUtf8(args[5]), &error)) {
            printError(error);
            return 1;
        }
        if (!editor->save(&error)) {
            printError(error);
            return 1;
        }
        printLine(u"Табличная часть «" + v8::base::fromUtf8(args[5]) +
                  u"» удалена из справочника «" + v8::base::fromUtf8(args[4]) + u"»");
        return 0;
    }
    if (subcommand == "addtabsection") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addtabsection <база> <справочник> <имя> "
                       u"[--synonym <текст>] [--comment <текст>] "
                       u"[--attribute <имя:string[:N]|number[:D.F]|date|bool>]... "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        v8::metadata::TabularSectionDraft draft;
        draft.catalog = v8::base::fromUtf8(args[4]);
        draft.name = v8::base::fromUtf8(args[5]);
        for (std::size_t i = 6; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string name(flag);
                if (arg == name && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(name + "=", 0) == 0) {
                    value = arg.substr(name.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--synonym", value)) {
                draft.synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (takeValue("--comment", value)) {
                draft.comment = v8::base::fromUtf8(value);
                continue;
            }
            if (takeValue("--attribute", value)) {
                const std::size_t colon = value.find(':');
                if (colon == std::string::npos || colon == 0) {
                    printError(u"Реквизит ТЧ задаётся как <имя:тип>, например "
                               u"Количество:number:10.3");
                    return 2;
                }
                v8::metadata::CatalogAttributeDraft attribute;
                attribute.name = v8::base::fromUtf8(value.substr(0, colon));
                std::u16string typeError;
                if (!parseAttributeType(value.substr(colon + 1), &attribute, &typeError)) {
                    printError(typeError);
                    return 2;
                }
                draft.attributes.push_back(std::move(attribute));
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        return runOneCdAddTabularSection(paths[3], draft, options);
    }
    if (subcommand == "addtsattribute" || subcommand == "removetsattribute" ||
        subcommand == "settsattribute") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool 1cd addtsattribute|removetsattribute|settsattribute "
                       u"<база> <справочник> <ТЧ> --name <имя> [--type <тип>] "
                       u"[--new-name <имя>] [--synonym <текст>] [--comment <текст>] "
                       u"[--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        std::string name;
        std::string newName;
        std::string type;
        std::string synonym;
        std::string comment;
        for (std::size_t i = 6; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* flag, std::string& value) {
                const std::string flagName(flag);
                if (arg == flagName && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(flagName + "=", 0) == 0) {
                    value = arg.substr(flagName.size() + 1);
                    return true;
                }
                return false;
            };
            if (takeValue("--name", name)) {
                continue;
            }
            if (takeValue("--new-name", newName)) {
                continue;
            }
            if (takeValue("--type", type)) {
                continue;
            }
            if (takeValue("--synonym", synonym)) {
                continue;
            }
            if (takeValue("--comment", comment)) {
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        if (name.empty()) {
            printError(u"Укажите имя реквизита: --name <имя>");
            return 2;
        }
        const std::string mode = subcommand == "addtsattribute"
                                     ? "add"
                                     : (subcommand == "removetsattribute" ? "remove" : "set");
        if (mode == "add" && type.empty()) {
            printError(u"Укажите тип реквизита: --type <string[:N]|number[:D.F]|date|bool>");
            return 2;
        }
        return runOneCdTabularAttribute(paths[3], args[4], args[5], name, mode, newName, type,
                                        synonym, comment, options);
    }
    if (subcommand == "tabulars") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool 1cd tabulars <база> <справочник>");
            return 2;
        }
        return runOneCdTabulars(paths[3], args[4]);
    }
    if (subcommand == "addattribute" || subcommand == "setattribute") {
        const bool add = subcommand == "addattribute";
        if (args.size() < 6) {
            printError(add ? u"Использование: v8tool 1cd addattribute <база> <справочник> "
                             u"--name <имя> --type <string[:N]|number[:D.F]|date|bool|ref:<Справочник[,Справочник]>> "
                             u"[--synonym <текст>] [--comment <текст>] [--dry-run] [--no-backup]"
                           : u"Использование: v8tool 1cd setattribute <база> <справочник> "
                             u"--name <имя> [--new-name <имя>] [--type <тип>] [--synonym <текст>] "
                             u"[--comment <текст>] [--dry-run] [--no-backup]");
            return 2;
        }
        v8::storage::WriteOptions options;
        v8::metadata::CatalogAttributeDraft draft;
        v8::metadata::CatalogAttributeUpdate update;
        std::string name;
        std::string type;
        bool haveName = false;
        bool haveType = false;
        // args: 0 — программа, 1 — «1cd», 2 — подкоманда, 3 — база, 4 — справочник,
        // дальше ключи; как и у `1cd update`.
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--dry-run") {
                options.dryRun = true;
                continue;
            }
            if (arg == "--no-backup") {
                options.backup = false;
                continue;
            }
            const auto takeValue = [&](const char* prefix, std::string& value) {
                const std::string flag(prefix);
                if (arg == flag && i + 1 < args.size()) {
                    value = args[++i];
                    return true;
                }
                if (arg.rfind(flag + "=", 0) == 0) {
                    value = arg.substr(flag.size() + 1);
                    return true;
                }
                return false;
            };
            std::string value;
            if (takeValue("--name", value)) {
                name = value;
                haveName = true;
                continue;
            }
            if (takeValue("--type", value)) {
                type = value;
                haveType = true;
                continue;
            }
            if (takeValue("--new-name", value)) {
                update.newName = v8::base::fromUtf8(value);
                continue;
            }
            if (takeValue("--synonym", value)) {
                if (add) {
                    draft.synonym = v8::base::fromUtf8(value);
                } else {
                    update.synonym = v8::base::fromUtf8(value);
                }
                continue;
            }
            if (takeValue("--comment", value)) {
                if (add) {
                    draft.comment = v8::base::fromUtf8(value);
                } else {
                    update.comment = v8::base::fromUtf8(value);
                }
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
            return 2;
        }
        if (!haveName) {
            printError(u"Укажите имя реквизита: --name <имя>");
            return 2;
        }
        std::u16string typeError;
        if (haveType) {
            if (!parseAttributeType(type, &draft, &typeError)) {
                printError(typeError);
                return 2;
            }
            update.kind = draft.kind;
            update.length = draft.length;
            update.digits = draft.digits;
            update.fraction = draft.fraction;
        } else if (add) {
            printError(u"Укажите тип реквизита: --type <string[:N]|number[:D.F]|date|bool>");
            return 2;
        }
        if (add) {
            draft.name = v8::base::fromUtf8(name);
            return runOneCdAddAttribute(paths[3], args[4], draft, options);
        }
        update.name = v8::base::fromUtf8(name);
        return runOneCdSetAttribute(paths[3], args[4], update, options);
    }
    printError(u"Неизвестная подкоманда 1cd: " + v8::base::fromUtf8(subcommand) +
               u". Доступны: info, tables, fields, index, record, dump, config, blobs, verify, "
               u"desc, set, putblob, addrow, delrow, repack, addcatalog, createbase, initconfig, update, "
               u"module, setmodule, attributes, tabulars, addtabsection, removetabsection, addtsattribute, removetsattribute, settsattribute, addattribute, setattribute, getblob, blobfield, addfield, apply, removeattribute, clearcaches, putraw, syncschema, purgecache.");
    return 2;
}

std::u16string countText(std::size_t count) {
    const std::string text = std::to_string(count);
    return std::u16string(text.begin(), text.end());
}

std::u16string fieldLine(std::u16string_view title, std::u16string_view value) {
    std::u16string line(title);
    constexpr std::size_t kWidth = 16;
    while (line.size() < kWidth) {
        line += u' ';
    }
    line += value;
    return line;
}

void printField(std::u16string_view title, std::u16string_view value) {
    printLine(fieldLine(title, value));
}

/// Заготовки процедур, дописанные в модуль формы (ADR-0193): печать только
/// при непустом списке, чтобы вывод прочих команд формы не менялся.
void printHandlersCreated(const std::vector<std::u16string>& handlers) {
    if (handlers.empty()) {
        return;
    }
    std::u16string list;
    for (const std::u16string& handler : handlers) {
        if (!list.empty()) {
            list += u", ";
        }
        list += handler;
    }
    printField(u"Созданы обработчики:", list);
}

/// Число строк текста: считает переводы строк платформы (CRLF).
std::uint32_t textLineCount(const std::u16string& text) {
    std::uint32_t lines = text.empty() ? 0 : 1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == u'\n') {
            ++lines;
        }
    }
    return lines;
}

/// «v8tool inspect <проект>»: проект 1C:EDT из адаптера (ADR-0036).
int runInspect(const std::filesystem::path& path, bool full) {
    v8::base::DiagnosticSink diagnostics;
    const auto project = v8::metadata::edt::openProject(path, &diagnostics);
    if (!project.has_value()) {
        printDiagnostics(diagnostics);
        return 1;
    }

    const auto& configuration = project->configuration;
    printField(u"Проект:", project->path.u16string());
    printField(u"Раскладка:", v8::metadata::edt::layoutName(project->configurationPath));
    printField(u"Имя:", configuration.name);
    if (!configuration.synonym.empty() && configuration.synonym != configuration.name) {
        printField(u"Синоним:", configuration.synonym);
    }
    if (!configuration.version.empty()) {
        printField(u"Версия:", configuration.version);
    }
    if (!configuration.compatibilityMode.empty()) {
        printField(u"Совместимость:", configuration.compatibilityMode);
    }
    if (!configuration.defaultRunMode.empty()) {
        printField(u"Режим запуска:", configuration.defaultRunMode);
    }
    if (!configuration.defaultLanguage.empty()) {
        printField(u"Язык:", configuration.defaultLanguage);
    }
    if (!configuration.uuid.empty()) {
        printField(u"UUID:", configuration.uuid);
    }

    std::size_t attributeCount = 0;
    std::size_t formCount = 0;
    std::size_t moduleCount = 0;
    for (const auto& object : configuration.objects) {
        attributeCount += object.attributes.size();
        formCount += object.forms.size();
        moduleCount += object.hasModule ? 1 : 0;
    }

    std::size_t index = 0;
    while (index < configuration.objects.size()) {
        const std::u16string& collection = configuration.objects[index].collection;
        std::size_t end = index;
        while (end < configuration.objects.size() &&
               configuration.objects[end].collection == collection) {
            ++end;
        }

        const auto& first = configuration.objects[index];
        const std::u16string title =
            first.collectionTitle.empty() ? first.collection : first.collectionTitle;
        printLine(u"");
        printLine(title + u" (" + countText(end - index) + u")");

        for (; index < end; ++index) {
            const auto& object = configuration.objects[index];
            std::u16string line = u"  " + object.name;
            if (!object.synonym.empty() && object.synonym != object.name) {
                line += u" — " + object.synonym;
            }
            line += u" (реквизитов " + countText(object.attributes.size()) + u", форм " +
                    countText(object.forms.size());
            if (object.hasModule) {
                line += u", модуль";
            }
            line += u")";
            printLine(line);

            if (!full) {
                continue;
            }
            for (const auto& attribute : object.attributes) {
                std::u16string row = u"      " + attribute.name;
                if (!attribute.typeName.empty()) {
                    row += u" — " + attribute.typeName;
                }
                printLine(row);
            }
            for (const auto& form : object.forms) {
                std::u16string row = u"      форма " + form.name;
                if (!form.type.empty()) {
                    row += u" (" + form.type + u")";
                }
                printLine(row);
            }
        }
    }

    printLine(u"");
    printLine(u"Всего: объектов " + countText(configuration.objects.size()) + u", реквизитов " +
              countText(attributeCount) + u", форм " + countText(formCount) + u", модулей " +
              countText(moduleCount));
    std::cout.flush();
    printDiagnostics(diagnostics);
    return 0;
}

/// «v8tool xml check <файл>»: разбор и байтовый round-trip.
int runXmlCheck(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        printError(u"Не удалось открыть файл: " + path.u16string());
        return 1;
    }
    const std::string bytes((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());

    v8::base::DiagnosticSink diagnostics;
    const auto document = v8::xml::XmlDocument::parseUtf8(bytes, &diagnostics);
    printDiagnostics(diagnostics);
    if (!document.has_value()) {
        return 1;
    }

    printField(u"Файл:", path.u16string());
    printField(u"Размер:", countText(bytes.size()) + u" Б");
    printField(u"BOM:", document->hasByteOrderMark() ? u"есть" : u"нет");
    const v8::xml::Node* root = document->documentElement();
    printField(u"Корень:", root != nullptr ? root->name() : u"нет");

    if (document->serializeUtf8() == bytes) {
        printLine(u"Round-trip: байт в байт");
        return 0;
    }
    printLine(u"Round-trip: РАСХОЖДЕНИЕ");
    return 1;
}

/// «v8tool form create»: новая форма в выгрузке конфигурации.
int runFormCreate(const std::vector<std::string>& args,
                  const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form create <выгрузка> <справочник> "
                   u"<имя> [--synonym текст]");
        return 2;
    }
    std::u16string synonym;
    for (std::size_t i = 6; i < args.size(); ++i) {
        if (args[i] == "--synonym" && i + 1 < args.size()) {
            synonym = v8::base::fromUtf8(args[++i]);
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }

    v8::form::FormDumpCreateResult result;
    if (!v8::form::createFormInDump(paths[3], v8::base::fromUtf8(args[4]),
                                    v8::base::fromUtf8(args[5]), synonym, &result)) {
        printError(u"Не удалось создать форму: " + v8::base::fromUtf8(result.error));
        return 1;
    }
    printField(u"Создана форма:", v8::base::fromUtf8(result.formXmlPath));
    return 0;
}

/// «v8tool form create-db»: создание формы прямо в базе, без выгрузки.
int runFormCreateDb(const std::vector<std::string>& args,
                    const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form create-db <база> <справочник> "
                   u"<имя> [--synonym текст] [--from форма] [--apply]");
        return 2;
    }
    v8::metadata::FormDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.name = v8::base::fromUtf8(args[5]);
    bool apply = false;
    for (std::size_t i = 6; i < args.size(); ++i) {
        if (args[i] == "--synonym" && i + 1 < args.size()) {
            draft.synonym = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--from" && i + 1 < args.size()) {
            draft.sourceForm = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addEmptyForm(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Форма записана в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form rename-db»: переименование формы прямо в базе.
int runFormRenameDb(const std::vector<std::string>& args,
                    const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form rename-db <база> <справочник> "
                   u"<форма> <новое имя> [--synonym текст] [--apply]");
        return 2;
    }
    v8::metadata::FormUpdate update;
    update.catalog = v8::base::fromUtf8(args[4]);
    update.name = v8::base::fromUtf8(args[5]);
    update.newName = v8::base::fromUtf8(args[6]);
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--synonym" && i + 1 < args.size()) {
            update.synonym = v8::base::fromUtf8(args[++i]);
            update.updateSynonym = true;
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateForm(*editor, update, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Форма переименована в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form delete-db»: удаление формы прямо из базы.
int runFormDeleteDb(const std::vector<std::string>& args,
                    const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form delete-db <база> <справочник> "
                   u"<форма> [--apply]");
        return 2;
    }
    bool apply = false;
    for (std::size_t i = 6; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormDeleteResult result;
    if (!v8::metadata::removeForm(*editor, v8::base::fromUtf8(args[4]),
                                  v8::base::fromUtf8(args[5]), &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Форма удалена в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"Удалена форма:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-field-db»: добавление поля ввода прямо в форму базы.
int runFormAddFieldDb(const std::vector<std::string>& args,
                      const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form add-field-db <база> <справочник> "
                   u"<форма> <поле> [--attribute реквизит] [--apply]");
        return 2;
    }
    v8::metadata::FormFieldDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    std::u16string group;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--attribute" && i + 1 < args.size()) {
            draft.attribute = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--group" && i + 1 < args.size()) {
            group = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormField(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (!group.empty()) {
        v8::metadata::FormFieldGroupMove move;
        move.catalog = draft.catalog;
        move.form = draft.form;
        move.field = draft.name;
        move.group = group;
        if (!v8::metadata::moveFormFieldToGroup(*editor, move, &result, &error)) {
            printError(error);
            editor->discard();
            return 1;
        }
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле записано в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form remove-field-db»: удаление поля ввода из формы базы.
int runFormRemoveFieldDb(const std::vector<std::string>& args,
                         const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form remove-field-db <база> <справочник> "
                   u"<форма> <поле> [--apply]");
        return 2;
    }
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormFieldDelete draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::removeFormField(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле удалено в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form move-field-db»: перестановка поля ввода в форме.
int runFormMoveFieldDb(const std::vector<std::string>& args,
                       const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form move-field-db <база> <справочник> "
                   u"<форма> <поле> --up|--down [--apply]");
        return 2;
    }
    v8::metadata::FormFieldMove draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool direction = false;
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--up") {
            draft.offset = -1;
            direction = true;
            continue;
        }
        if (args[i] == "--down") {
            draft.offset = 1;
            direction = true;
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    if (!direction) {
        printError(u"Укажите направление: --up или --down");
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormField(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле переставлено в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form set-item-db»: свойства любого элемента формы прямо в базе.
/// Свойства обычной группы в параметрах командной строки: замер записи —
/// ADR-0184 и ADR-0185.  Таблица общая для `form add-group-db` и
/// `form set-item-db`: слова платформенной выгрузки и числа равнозначны.
/// Значение -1 — параметр не задавали.
struct GroupCliProperties {
    int orientation = -1;
    int behavior = -1;
    int representation = -1;
    int showTitle = -1;
    int collapsed = -1;
    int horizontalSpacing = -1;
    int verticalSpacing = -1;
    int horizontalAlign = -1;
    int verticalAlign = -1;
    int groupHorizontalAlign = -1;
    int groupVerticalAlign = -1;
    int throughAlign = -1;
    int showLeftMargin = -1;
    int childItemsWidth = -1;
    int childrenAlign = -1;
    int controlRepresentation = -1;
    int horizontalStretch = -1;
    int verticalStretch = -1;
    int width = -1;
    int height = -1;
    int toolTipRepresentation = -1;
    int enabled = -1;
    int readOnly = -1;
    int visible = -1;
    bool writeBackColor = false;
    std::u16string backColor;
    bool writeTitleTextColor = false;
    std::u16string titleTextColor;
    bool writeCollapsedTitle = false;
    std::u16string collapsedTitle;
    /// Шрифт заголовка (ADR-0186): спека `--title-font`.
    v8::metadata::FormFontSpec titleFont;
    bool writeShortcut = false;
    std::u16string shortcut;
    bool writeFormat = false;
    std::u16string format;
    int currentRowUse = -1;
    bool writeTitleDataPath = false;
    std::u16string titleDataPath;
    /// Представление закладок группы страниц (ADR-0189): 0 — None,
    /// 1 — TabsOnTop, 2 — TabsOnBottom; -1 — не задавали.
    int pagesRepresentation = -1;
    /// Отображение группы кнопок (ADR-0189): 0 — авто, 2 — компактно.
    int buttonGroupRepresentation = -1;
    /// Источник команд группы кнопок (ADR-0190): `Form`,
    /// `FormCommandPanelGlobalCommands` или `Item.<имя>`; пусто — снять.
    bool writeCommandSource = false;
    std::u16string commandSource;
};

enum class GroupOptionResult {
    /// Параметр не относится к группе — его разбирает вызывающий.
    Unknown,
    /// Параметр разобран и записан в `GroupCliProperties`.
    Applied,
    /// Параметр наш, но значение недопустимо; текст — в `error`.
    Failed,
};

bool groupBoolValue(const std::string& value, int* out) {
    if (value == "true" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "false" || value == "0") {
        *out = 0;
        return true;
    }
    return false;
}

bool groupStretchValue(const std::string& value, int* out) {
    if (groupBoolValue(value, out)) {
        return true;
    }
    if (value == "auto" || value == "Auto" || value == "2") {
        *out = 2;
        return true;
    }
    return false;
}

bool groupSpacingValue(const std::string& value, int* out) {
    if (value == "Auto" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "None" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "Half" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "Single" || value == "3") {
        *out = 3;
        return true;
    }
    if (value == "OneAndHalf" || value == "4") {
        *out = 4;
        return true;
    }
    if (value == "Double" || value == "5") {
        *out = 5;
        return true;
    }
    return false;
}

/// Выравнивание и положение: 0 — левое/верх, 1 — центр, 2 — правое/низ,
/// 3 — не задано.
bool groupAlignValue(const std::string& value, int* out) {
    if (value == "Left" || value == "Top" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "Center" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "Right" || value == "Bottom" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "Auto" || value == "3") {
        *out = 3;
        return true;
    }
    return false;
}

bool groupThroughAlignValue(const std::string& value, int* out) {
    if (value == "Use" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "DontUse" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "Auto" || value == "2") {
        *out = 2;
        return true;
    }
    return false;
}

bool groupChildItemsWidthValue(const std::string& value, int* out) {
    if (value == "Auto" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "Equal" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "LeftWide" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "LeftWidest" || value == "3") {
        *out = 3;
        return true;
    }
    if (value == "LeftNarrow" || value == "4") {
        *out = 4;
        return true;
    }
    if (value == "LeftNarrowest" || value == "5") {
        *out = 5;
        return true;
    }
    return false;
}

bool groupChildrenAlignValue(const std::string& value, int* out) {
    if (value == "None" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "ItemsLeftTitlesLeft" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "ItemsRightTitlesLeft" || value == "3") {
        *out = 3;
        return true;
    }
    if (value == "ItemsRightTitlesRight" || value == "5") {
        *out = 5;
        return true;
    }
    if (value == "TitlesLeftDataAuto" || value == "6") {
        *out = 6;
        return true;
    }
    return false;
}

bool groupToolTipValue(const std::string& value, int* out) {
    if (value == "Auto" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "None" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "Balloon" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "Button" || value == "3") {
        *out = 3;
        return true;
    }
    if (value == "ShowTop" || value == "5") {
        *out = 5;
        return true;
    }
    if (value == "ShowLeft" || value == "6") {
        *out = 6;
        return true;
    }
    if (value == "ShowBottom" || value == "7") {
        *out = 7;
        return true;
    }
    if (value == "ShowRight" || value == "8") {
        *out = 8;
        return true;
    }
    return false;
}

bool groupOrientationValue(const std::string& value, int* out) {
    if (value == "Vertical" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "Horizontal" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "AlwaysHorizontal" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "HorizontalIfPossible" || value == "3") {
        *out = 3;
        return true;
    }
    return false;
}

bool groupBehaviorValue(const std::string& value, int* out) {
    if (value == "Usual" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "Collapsible" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "PopUp" || value == "2") {
        *out = 2;
        return true;
    }
    return false;
}

bool groupRepresentationValue(const std::string& value, int* out) {
    if (value == "None" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "Strong" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "Weak" || value == "2") {
        *out = 2;
        return true;
    }
    if (value == "Normal" || value == "3") {
        *out = 3;
        return true;
    }
    return false;
}

/// Разбор `--title-font`/`--font` (ADR-0186, ADR-0187).  Спека — токены через
/// запятую: первый задаёт источник (`auto`, `style:Имя` или `face:Имя`),
/// остальные уточняют шрифт — `size:<пункты>`, `scale:<проценты>` и начертания
/// `bold`, `italic`, `underline`, `strikeout` (с явным значением `bold:false`,
/// чтобы снять начертание элемента стиля).
bool parseFontOption(const std::string& raw, v8::metadata::FormFontSpec* out,
                     std::u16string* error, const char* optionName = "--title-font") {
    const std::u16string text = v8::base::fromUtf8(raw);
    std::vector<std::u16string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t comma = text.find(u',', start);
        parts.push_back(v8::base::trim(text.substr(
            start, comma == std::u16string::npos ? std::u16string::npos : comma - start)));
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    *out = v8::metadata::FormFontSpec{};
    out->write = true;
    if (parts[0].empty() || v8::base::equalsIgnoreCase(parts[0], u"auto") ||
        v8::base::equalsIgnoreCase(parts[0], u"none")) {
        return true;
    }
    const auto hasPrefix = [&](std::u16string_view prefix, std::u16string* value) {
        if (parts[0].size() <= prefix.size() ||
            parts[0].compare(0, prefix.size(), prefix) != 0) {
            return false;
        }
        *value = parts[0].substr(prefix.size());
        return true;
    };
    std::u16string styleName;
    std::u16string faceName;
    if (hasPrefix(u"style:", &styleName)) {
        // Префикс сохраняется: в XML он часть значения `ref`, а писатель
        // записи снимает его сам и ищет номер элемента стиля.
        out->styleRef = u"style:" + styleName;
    } else if (hasPrefix(u"face:", &faceName)) {
        out->faceName = faceName;
    } else {
        *error = u"Для " + v8::base::fromUtf8(optionName) +
                 u" ожидается auto, style:Имя или face:Имя (получено «" + parts[0] + u"»)";
        return false;
    }
    for (std::size_t i = 1; i < parts.size(); ++i) {
        std::u16string name = parts[i];
        std::u16string argument;
        bool hasArgument = false;
        const std::size_t colon = parts[i].find(u':');
        if (colon != std::u16string::npos) {
            name = parts[i].substr(0, colon);
            argument = parts[i].substr(colon + 1);
            hasArgument = true;
        }
        if (name == u"bold" || name == u"italic" || name == u"underline" ||
            name == u"strikeout") {
            bool value = true;
            if (hasArgument) {
                if (argument == u"true" || argument == u"1") {
                    value = true;
                } else if (argument == u"false" || argument == u"0") {
                    value = false;
                } else {
                    *error = u"Для начертания «" + name + u"» ожидается true или false";
                    return false;
                }
            }
            if (name == u"bold") {
                out->bold = value;
            } else if (name == u"italic") {
                out->italic = value;
            } else if (name == u"underline") {
                out->underline = value;
            } else {
                out->strikeout = value;
            }
            out->hasFlags = true;
            continue;
        }
        if (name == u"size") {
            if (!hasArgument || argument.empty()) {
                *error = u"Для size ожидается кегль в пунктах, например size:12";
                return false;
            }
            double points = 0.0;
            try {
                points = std::stod(v8::base::toUtf8(argument));
            } catch (...) {
                *error = u"Кегль шрифта не число: «" + argument + u"»";
                return false;
            }
            if (points <= 0.0 || points > 200.0) {
                *error = u"Кегль шрифта: ожидается от 0 до 200 пунктов";
                return false;
            }
            out->heightTenths = static_cast<int>(points * 10.0 + 0.5);
            continue;
        }
        if (name == u"scale") {
            if (!hasArgument || argument.empty()) {
                *error = u"Для scale ожидается процент, например scale:150";
                return false;
            }
            int scale = 0;
            try {
                scale = std::stoi(v8::base::toUtf8(argument));
            } catch (...) {
                *error = u"Масштаб шрифта не число: «" + argument + u"»";
                return false;
            }
            if (scale < 10 || scale > 1000) {
                *error = u"Масштаб шрифта: ожидается 10..1000 процентов";
                return false;
            }
            out->scale = scale;
            continue;
        }
        *error = u"Для " + v8::base::fromUtf8(optionName) + u" неизвестен токен «" +
                 parts[i] + u"» (поддержаны size, scale, bold, italic, underline, strikeout)";
        return false;
    }
    return true;
}

/// Текущая строка группы: 0 — Use, 1 — DontUse, 2 — Auto (ADR-0186).
bool groupCurrentRowUseValue(const std::string& value, int* out) {
    if (value == "Use" || value == "0") {
        *out = 0;
        return true;
    }
    if (value == "DontUse" || value == "1") {
        *out = 1;
        return true;
    }
    if (value == "Auto" || value == "2") {
        *out = 2;
        return true;
    }
    return false;
}

/// Разбор одного параметра свойства группы: `--имя значение` (ADR-0185).
GroupOptionResult parseGroupCliOption(const std::string& option, const std::string& value,
                                      GroupCliProperties* out, std::u16string* error) {
    const std::string optionName = option;
    int number = 0;
    if (optionName == "--orientation") {
        if (!groupOrientationValue(value, &number)) {
            *error = u"Для --orientation ожидается Vertical, Horizontal, "
                     u"AlwaysHorizontal, HorizontalIfPossible или 0..3";
            return GroupOptionResult::Failed;
        }
        out->orientation = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--behavior") {
        if (!groupBehaviorValue(value, &number)) {
            *error = u"Для --behavior ожидается Usual, Collapsible, PopUp или 0..2";
            return GroupOptionResult::Failed;
        }
        out->behavior = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--representation") {
        if (!groupRepresentationValue(value, &number)) {
            *error = u"Для --representation ожидается None, Strong, Weak, Normal или 0..3";
            return GroupOptionResult::Failed;
        }
        out->representation = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--show-title") {
        if (!groupBoolValue(value, &number)) {
            *error = u"Для --show-title ожидается true или false";
            return GroupOptionResult::Failed;
        }
        out->showTitle = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--collapsed") {
        if (!groupBoolValue(value, &number)) {
            *error = u"Для --collapsed ожидается true или false";
            return GroupOptionResult::Failed;
        }
        out->collapsed = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--hspacing") {
        if (!groupSpacingValue(value, &number)) {
            *error = u"Для --hspacing ожидается None, Half, Single, OneAndHalf, "
                     u"Double, Auto или 0..5";
            return GroupOptionResult::Failed;
        }
        out->horizontalSpacing = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--vspacing") {
        if (!groupSpacingValue(value, &number)) {
            *error = u"Для --vspacing ожидается None, Half, Single, OneAndHalf, "
                     u"Double, Auto или 0..5";
            return GroupOptionResult::Failed;
        }
        out->verticalSpacing = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--halign") {
        if (!groupAlignValue(value, &number)) {
            *error = u"Для --halign ожидается Left, Center, Right, Auto или 0..3";
            return GroupOptionResult::Failed;
        }
        out->horizontalAlign = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--valign") {
        if (!groupAlignValue(value, &number)) {
            *error = u"Для --valign ожидается Top, Center, Bottom, Auto или 0..3";
            return GroupOptionResult::Failed;
        }
        out->verticalAlign = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--group-halign") {
        if (!groupAlignValue(value, &number)) {
            *error = u"Для --group-halign ожидается Left, Center, Right, Auto или 0..3";
            return GroupOptionResult::Failed;
        }
        out->groupHorizontalAlign = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--group-valign") {
        if (!groupAlignValue(value, &number)) {
            *error = u"Для --group-valign ожидается Top, Center, Bottom, Auto или 0..3";
            return GroupOptionResult::Failed;
        }
        out->groupVerticalAlign = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--through-align") {
        if (!groupThroughAlignValue(value, &number)) {
            *error = u"Для --through-align ожидается Use, DontUse, Auto или 0..2";
            return GroupOptionResult::Failed;
        }
        out->throughAlign = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--left-margin") {
        if (!groupBoolValue(value, &number)) {
            *error = u"Для --left-margin ожидается true или false";
            return GroupOptionResult::Failed;
        }
        out->showLeftMargin = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--child-items-width") {
        if (!groupChildItemsWidthValue(value, &number)) {
            *error = u"Для --child-items-width ожидается Equal, LeftWide, "
                     u"LeftWidest, LeftNarrow, LeftNarrowest, Auto или 0..5";
            return GroupOptionResult::Failed;
        }
        out->childItemsWidth = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--control-representation") {
        if (value == "Picture" || value == "1") {
            out->controlRepresentation = 1;
            return GroupOptionResult::Applied;
        }
        if (value == "None" || value == "0") {
            out->controlRepresentation = 0;
            return GroupOptionResult::Applied;
        }
        *error = u"Для --control-representation ожидается Picture или None (0..1)";
        return GroupOptionResult::Failed;
    }
    if (optionName == "--children-align") {
        if (!groupChildrenAlignValue(value, &number)) {
            *error = u"Для --children-align ожидается None, ItemsLeftTitlesLeft, "
                     u"ItemsRightTitlesLeft, ItemsRightTitlesRight, "
                     u"TitlesLeftDataAuto или 1, 2, 3, 5, 6";
            return GroupOptionResult::Failed;
        }
        out->childrenAlign = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--hstretch") {
        if (!groupStretchValue(value, &number)) {
            *error = u"Для --hstretch ожидается true, false или auto";
            return GroupOptionResult::Failed;
        }
        out->horizontalStretch = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--vstretch") {
        if (!groupStretchValue(value, &number)) {
            *error = u"Для --vstretch ожидается true, false или auto";
            return GroupOptionResult::Failed;
        }
        out->verticalStretch = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--tooltip-representation") {
        if (!groupToolTipValue(value, &number)) {
            *error = u"Для --tooltip-representation ожидается None, Balloon, "
                     u"Button, ShowTop, ShowLeft, ShowBottom, ShowRight, Auto "
                     u"или 0..3, 5..8";
            return GroupOptionResult::Failed;
        }
        out->toolTipRepresentation = number;
        return GroupOptionResult::Applied;
    }
    if (optionName == "--enabled" || optionName == "--read-only" || optionName == "--visible") {
        if (!groupBoolValue(value, &number)) {
            *error = u"Для " + v8::base::fromUtf8(optionName) + u" ожидается true или false";
            return GroupOptionResult::Failed;
        }
        if (optionName == "--enabled") {
            out->enabled = number;
        } else if (optionName == "--read-only") {
            out->readOnly = number;
        } else {
            out->visible = number;
        }
        return GroupOptionResult::Applied;
    }
    if (optionName == "--width" || optionName == "--height") {
        int parsed = 0;
        try {
            parsed = std::stoi(value);
        } catch (...) {
            *error = u"Для " + v8::base::fromUtf8(optionName) + u" ожидается число";
            return GroupOptionResult::Failed;
        }
        if (parsed < 0) {
            *error = u"Для " + v8::base::fromUtf8(optionName) + u" ожидается число не меньше нуля";
            return GroupOptionResult::Failed;
        }
        if (optionName == "--width") {
            out->width = parsed;
        } else {
            out->height = parsed;
        }
        return GroupOptionResult::Applied;
    }
    if (optionName == "--back-color") {
        out->writeBackColor = true;
        out->backColor = v8::base::fromUtf8(value);
        return GroupOptionResult::Applied;
    }
    if (optionName == "--title-text-color") {
        out->writeTitleTextColor = true;
        out->titleTextColor = v8::base::fromUtf8(value);
        return GroupOptionResult::Applied;
    }
    if (optionName == "--collapsed-title") {
        out->writeCollapsedTitle = true;
        out->collapsedTitle = v8::base::fromUtf8(value);
        return GroupOptionResult::Applied;
    }
    if (optionName == "--title-font") {
        if (!parseFontOption(value, &out->titleFont, error)) {
            return GroupOptionResult::Failed;
        }
        return GroupOptionResult::Applied;
    }
    if (optionName == "--shortcut") {
        out->writeShortcut = true;
        out->shortcut = v8::base::fromUtf8(value);
        return GroupOptionResult::Applied;
    }
    if (optionName == "--format") {
        out->writeFormat = true;
        out->format = v8::base::fromUtf8(value);
        return GroupOptionResult::Applied;
    }
    if (optionName == "--current-row-use") {
        if (!groupCurrentRowUseValue(value, &out->currentRowUse)) {
            *error = u"Для --current-row-use ожидается Use, DontUse, Auto или 0..2";
            return GroupOptionResult::Failed;
        }
        return GroupOptionResult::Applied;
    }
    if (optionName == "--title-data-path") {
        out->writeTitleDataPath = true;
        out->titleDataPath = v8::base::fromUtf8(value);
        return GroupOptionResult::Applied;
    }
    // Представление закладок группы страниц и отображение группы кнопок —
    // замер 8.3.27 (ADR-0189).  Это не свойства обычной группы: у неё
    // представление пишется ключом `--representation`.
    if (optionName == "--pages-representation") {
        if (value == "None" || value == "none" || value == "0") {
            out->pagesRepresentation = 0;
        } else if (value == "TabsOnTop" || value == "tabsontop" || value == "1") {
            out->pagesRepresentation = 1;
        } else if (value == "TabsOnBottom" || value == "tabsonbottom" || value == "2") {
            out->pagesRepresentation = 2;
        } else {
            *error = u"Для --pages-representation ожидается None, TabsOnTop, "
                     u"TabsOnBottom или 0..2";
            return GroupOptionResult::Failed;
        }
        return GroupOptionResult::Applied;
    }
    if (optionName == "--button-group-representation") {
        if (value == "Auto" || value == "auto" || value == "0") {
            out->buttonGroupRepresentation = 0;
        } else if (value == "Compact" || value == "compact" || value == "2") {
            out->buttonGroupRepresentation = 2;
        } else {
            *error = u"Для --button-group-representation ожидается Auto, Compact "
                     u"или 0, 2";
            return GroupOptionResult::Failed;
        }
        return GroupOptionResult::Applied;
    }
    // Источник команд группы кнопок — замер 8.3.27 (ADR-0190).
    if (optionName == "--command-source") {
        const std::u16string source = v8::base::trim(v8::base::fromUtf8(value));
        if (!source.empty() && !v8::base::equalsIgnoreCase(source, u"None") &&
            !v8::base::equalsIgnoreCase(source, u"Form") &&
            !v8::base::equalsIgnoreCase(source, u"FormCommandPanelGlobalCommands") &&
            !(source.size() > 5 &&
              v8::base::equalsIgnoreCase(source.substr(0, 5), u"Item."))) {
            *error = u"Для --command-source ожидается None, Form, "
                     u"FormCommandPanelGlobalCommands или Item.<имя>";
            return GroupOptionResult::Failed;
        }
        out->writeCommandSource = true;
        out->commandSource = v8::base::equalsIgnoreCase(source, u"None") ? std::u16string()
                                                                        : source;
        return GroupOptionResult::Applied;
    }
    return GroupOptionResult::Unknown;
}

int runFormSetItemDb(const std::vector<std::string>& args,
                     const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form set-item-db <база> <справочник> "
                   u"<форма> <элемент> [--title текст] [--tooltip текст] "
                   u"[--visible true|false] [--enabled true|false] "
                   u"[--read-only true|false] [--multi-line true|false] "
                   u"[--title-location 0..5] [--width N] [--height N] "
                   u"[--show-title true|false] [--orientation 0..3] "
                   u"[--representation 0..3] [--behavior 0..2] "
                   u"[--collapsed true|false] [--hspacing 0..5] [--vspacing 0..5] "
                   u"[--halign 0..3] [--valign 0..3] [--group-halign 0..3] "
                   u"[--group-valign 0..3] [--through-align 0..2] "
                   u"[--left-margin true|false] [--child-items-width 0..5] "
                   u"[--children-align 1,2,3,5,6] [--hstretch true|false|auto] "
                   u"[--vstretch true|false|auto] [--tooltip-representation 0..3,5..8] "
                   u"[--back-color #RRGGBB|auto] [--title-text-color #RRGGBB|auto] "
                   u"[--collapsed-title текст] [--title-font спека] [--font спека] "
                   u"[--shortcut сочетание] "
                   u"[--format текст] [--current-row-use Use|DontUse|Auto] "
                   u"[--title-data-path путь] "
                   u"[--pages-representation None|TabsOnTop|TabsOnBottom] "
                   u"[--button-group-representation Auto|Compact] "
                   u"[--command-source None|Form|FormCommandPanelGlobalCommands|Item.<имя>] "
                   u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events] "
                   u"[--no-handlers] [--apply]");
        return 2;
    }
    v8::metadata::FormItemUpdate draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    const auto parseBool = [](const std::string& value, bool* out) {
        if (value == "true" || value == "1") {
            *out = true;
            return true;
        }
        if (value == "false" || value == "0") {
            *out = false;
            return true;
        }
        return false;
    };
    const auto parseInt = [](const std::string& value, int* out) {
        try {
            *out = std::stoi(value);
            return true;
        } catch (...) {
            return false;
        }
    };
    GroupCliProperties groupProps;
    std::u16string optionError;
    for (std::size_t i = 7; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--apply") {
            apply = true;
            continue;
        }
        if (option == "--clear-events") {
            draft.events.clear = true;
            continue;
        }
        if (option == "--no-handlers") {
            // Заготовки процедур в модуль формы не дописываются (ADR-0193).
            draft.createHandlers = false;
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return 2;
        }
        const std::string value = args[++i];
        if (option == "--event") {
            // `--event Имя=Процедура`: ставит или заменяет обработчик события
            // элемента в двоичной форме (замер ADR-0192).
            const std::size_t separator = value.find('=');
            if (separator == std::string::npos || separator == 0 ||
                separator + 1 >= value.size()) {
                printError(u"Для --event ожидается Имя=Процедура, например "
                           u"OnChange=НаименованиеПриИзменении");
                return 2;
            }
            v8::metadata::FormEventBinding binding;
            binding.name = v8::base::trim(v8::base::fromUtf8(value.substr(0, separator)));
            binding.handler =
                v8::base::trim(v8::base::fromUtf8(value.substr(separator + 1)));
            if (binding.name.empty() || binding.handler.empty()) {
                printError(u"Для --event ожидается Имя=Процедура");
                return 2;
            }
            draft.events.set.push_back(std::move(binding));
            continue;
        }
        if (option == "--remove-event") {
            draft.events.remove.push_back(v8::base::trim(v8::base::fromUtf8(value)));
            continue;
        }
        if (option == "--title") {
            draft.title = v8::base::fromUtf8(value);
            draft.updateTitle = true;
        } else if (option == "--tooltip") {
            draft.tooltip = v8::base::fromUtf8(value);
            draft.updateTooltip = true;
        } else if (option == "--multi-line") {
            if (!parseBool(value, &draft.multiLine)) {
                printError(u"Для --multi-line ожидается true или false");
                return 2;
            }
            draft.updateMultiLine = true;
        } else if (option == "--title-location") {
            if (!parseInt(value, &draft.titleLocation)) {
                printError(u"Для --title-location ожидается число 0..5");
                return 2;
            }
            draft.updateTitleLocation = true;
        } else if (option == "--font") {
            // Шрифт элемента: у поля ввода, кнопки и надписи (ADR-0187).
            std::u16string fontError;
            if (!parseFontOption(value, &draft.font, &fontError, "--font")) {
                printError(fontError);
                return 2;
            }
        } else {
            // Остальные свойства — общая таблица группы (ADR-0185).
            const GroupOptionResult parsed =
                parseGroupCliOption(option, value, &groupProps, &optionError);
            if (parsed == GroupOptionResult::Failed) {
                printError(optionError);
                return 2;
            }
            if (parsed == GroupOptionResult::Unknown) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
                return 2;
            }
        }
    }
    if (groupProps.orientation >= 0) {
        draft.updateOrientation = true;
        draft.orientation = groupProps.orientation;
    }
    if (groupProps.behavior >= 0) {
        draft.updateBehavior = true;
        draft.behavior = groupProps.behavior;
    }
    if (groupProps.representation >= 0) {
        draft.updateRepresentation = true;
        draft.representation = groupProps.representation;
    }
    if (groupProps.showTitle >= 0) {
        draft.updateShowTitle = true;
        draft.showTitle = groupProps.showTitle != 0;
    }
    if (groupProps.collapsed >= 0) {
        draft.updateCollapsed = true;
        draft.collapsed = groupProps.collapsed != 0;
    }
    if (groupProps.horizontalSpacing >= 0) {
        draft.updateHorizontalSpacing = true;
        draft.horizontalSpacing = groupProps.horizontalSpacing;
    }
    if (groupProps.verticalSpacing >= 0) {
        draft.updateVerticalSpacing = true;
        draft.verticalSpacing = groupProps.verticalSpacing;
    }
    if (groupProps.horizontalAlign >= 0) {
        draft.updateHorizontalAlign = true;
        draft.horizontalAlign = groupProps.horizontalAlign;
    }
    if (groupProps.verticalAlign >= 0) {
        draft.updateVerticalAlign = true;
        draft.verticalAlign = groupProps.verticalAlign;
    }
    if (groupProps.groupHorizontalAlign >= 0) {
        draft.updateGroupHorizontalAlign = true;
        draft.groupHorizontalAlign = groupProps.groupHorizontalAlign;
    }
    if (groupProps.groupVerticalAlign >= 0) {
        draft.updateGroupVerticalAlign = true;
        draft.groupVerticalAlign = groupProps.groupVerticalAlign;
    }
    if (groupProps.throughAlign >= 0) {
        draft.updateThroughAlign = true;
        draft.throughAlign = groupProps.throughAlign;
    }
    if (groupProps.showLeftMargin >= 0) {
        draft.updateShowLeftMargin = true;
        draft.showLeftMargin = groupProps.showLeftMargin != 0;
    }
    if (groupProps.childItemsWidth >= 0) {
        draft.updateChildItemsWidth = true;
        draft.childItemsWidth = groupProps.childItemsWidth;
    }
    if (groupProps.childrenAlign >= 0) {
        draft.updateChildrenAlign = true;
        draft.childrenAlign = groupProps.childrenAlign;
    }
    if (groupProps.controlRepresentation >= 0) {
        draft.updateControlRepresentation = true;
        draft.controlRepresentation = groupProps.controlRepresentation;
    }
    if (groupProps.horizontalStretch >= 0 || groupProps.verticalStretch >= 0) {
        draft.updateStretch = true;
        if (groupProps.horizontalStretch >= 0) {
            draft.horizontalStretch = groupProps.horizontalStretch;
        }
        if (groupProps.verticalStretch >= 0) {
            draft.verticalStretch = groupProps.verticalStretch;
        }
    }
    if (groupProps.toolTipRepresentation >= 0) {
        draft.updateToolTipRepresentation = true;
        draft.toolTipRepresentation = groupProps.toolTipRepresentation;
    }
    if (groupProps.enabled >= 0) {
        draft.updateEnabled = true;
        draft.enabled = groupProps.enabled != 0;
    }
    if (groupProps.readOnly >= 0) {
        draft.updateReadOnly = true;
        draft.readOnly = groupProps.readOnly != 0;
    }
    if (groupProps.visible >= 0) {
        draft.updateVisible = true;
        draft.visible = groupProps.visible != 0;
    }
    if (groupProps.width >= 0) {
        draft.updateWidth = true;
        draft.width = groupProps.width;
    }
    if (groupProps.height >= 0) {
        draft.updateHeight = true;
        draft.height = groupProps.height;
    }
    if (groupProps.writeBackColor) {
        draft.updateBackColor = true;
        draft.backColor = groupProps.backColor;
    }
    if (groupProps.writeTitleTextColor) {
        draft.updateTitleTextColor = true;
        draft.titleTextColor = groupProps.titleTextColor;
    }
    if (groupProps.writeCollapsedTitle) {
        draft.updateCollapsedTitle = true;
        draft.collapsedTitle = groupProps.collapsedTitle;
    }
    if (groupProps.titleFont.write) {
        draft.titleFont = groupProps.titleFont;
    }
    if (groupProps.writeShortcut) {
        draft.updateShortcut = true;
        draft.shortcut = groupProps.shortcut;
    }
    if (groupProps.writeFormat) {
        draft.updateFormat = true;
        draft.format = groupProps.format;
    }
    if (groupProps.currentRowUse >= 0) {
        draft.updateCurrentRowUse = true;
        draft.currentRowUse = groupProps.currentRowUse;
    }
    if (groupProps.pagesRepresentation >= 0) {
        draft.updatePagesRepresentation = true;
        draft.pagesRepresentation = groupProps.pagesRepresentation;
    }
    if (groupProps.buttonGroupRepresentation >= 0) {
        draft.updateButtonGroupRepresentation = true;
        draft.buttonGroupRepresentation = groupProps.buttonGroupRepresentation;
    }
    if (groupProps.writeCommandSource) {
        draft.updateCommandSource = true;
        draft.commandSource = groupProps.commandSource;
    }
    if (groupProps.writeTitleDataPath) {
        draft.updateTitleDataPath = true;
        draft.titleDataPath = groupProps.titleDataPath;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormItem(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Элемент записан в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printHandlersCreated(result.handlersCreated);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form module-db»: модуль формы из базы.  Текст тот же, что в
/// `Ext/Form/Module.bsl` выгрузки: третий элемент корня двоичной записи формы,
/// строки CRLF (замер ADR-0193).  С `--out` файл пишется UTF-8 с BOM — так его
/// пишет платформа, и выгрузку можно сравнить побайтово.
int runFormModuleDb(const std::vector<std::string>& args,
                    const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form module-db <база> <владелец> <форма> "
                   u"[--out <файл>]");
        return 2;
    }
    std::string outPath;
    for (std::size_t i = 6; i < args.size(); ++i) {
        if (args[i] == "--out") {
            if (i + 1 >= args.size()) {
                printError(u"Не хватает значения для --out");
                return 2;
            }
            outPath = args[++i];
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::metadata::FormModuleInfo info;
    std::u16string error;
    if (!v8::metadata::readFormModule(paths[3], v8::base::fromUtf8(args[4]),
                                      v8::base::fromUtf8(args[5]), &info, &error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", info.uuid);
    printField(u"Символов в модуле:", u16Number(static_cast<std::uint32_t>(info.text.size())));
    printField(u"Строк:", u16Number(textLineCount(info.text)));
    if (outPath.empty()) {
        printLine(info.text);
        return 0;
    }
    std::ofstream stream(std::filesystem::path(v8::base::fromUtf8(outPath)),
                         std::ios::binary | std::ios::trunc);
    if (!stream) {
        printError(u"Не удалось открыть файл для записи: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    const std::string bom("\xEF\xBB\xBF");
    stream.write(bom.data(), static_cast<std::streamsize>(bom.size()));
    const std::string bytes = v8::base::toUtf8(info.text);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    if (!stream) {
        printError(u"Не удалось записать файл: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    printField(u"Модуль выгружен в:", v8::base::fromUtf8(outPath));
    return 0;
}

/// «v8tool form payload-db»: текст двоичной записи формы из базы.  Печатается
/// как есть — это тот же текст, что разбирает `v8::form::parseForm`, поэтому в
/// нём видны поля, которых нет в разобранной модели (тип реквизита, служебные
/// узлы).  С `--out` файл пишется UTF-8 с BOM, как выгрузка платформы.
int runFormPayloadDb(const std::vector<std::string>& args,
                     const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form payload-db <база> <владелец> <форма> "
                   u"[--out <файл>]");
        return 2;
    }
    std::string outPath;
    for (std::size_t i = 6; i < args.size(); ++i) {
        if (args[i] == "--out") {
            if (i + 1 >= args.size()) {
                printError(u"Не хватает значения для --out");
                return 2;
            }
            outPath = args[++i];
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    std::u16string text;
    std::u16string uuid;
    std::u16string error;
    if (!v8::metadata::readFormPayloadText(paths[3], v8::base::fromUtf8(args[4]),
                                           v8::base::fromUtf8(args[5]), &text, &uuid,
                                           &error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", uuid);
    printField(u"Символов в записи:", u16Number(static_cast<std::uint32_t>(text.size())));
    if (outPath.empty()) {
        printLine(text);
        return 0;
    }
    std::ofstream stream(std::filesystem::path(v8::base::fromUtf8(outPath)),
                         std::ios::binary | std::ios::trunc);
    if (!stream) {
        printError(u"Не удалось открыть файл для записи: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    const std::string bom("\xEF\xBB\xBF");
    stream.write(bom.data(), static_cast<std::streamsize>(bom.size()));
    const std::string bytes = v8::base::toUtf8(text);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    if (!stream) {
        printError(u"Не удалось записать файл: " + v8::base::fromUtf8(outPath));
        return 1;
    }
    printField(u"Запись выгружена в:", v8::base::fromUtf8(outPath));
    return 0;
}

/// «v8tool form set-module-db»: модуль формы в CONFIGSAVE.  Строки приводятся к
/// CRLF, BOM убирается — в таком виде текст лежит в двоичной записи формы.
/// `--check` дополнительно проверяет синтаксис нашим разборщиком BSL: он знает
/// директивы, но не знает тернарного `?(…)`, поэтому проверка не по умолчанию.
int runFormSetModuleDb(const std::vector<std::string>& args,
                       const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form set-module-db <база> <владелец> <форма> "
                   u"--file <модуль.bsl> [--check] [--apply]");
        return 2;
    }
    std::string filePath;
    bool apply = false;
    bool checkSyntax = false;
    for (std::size_t i = 6; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        if (args[i] == "--check") {
            checkSyntax = true;
            continue;
        }
        if (args[i] == "--file") {
            if (i + 1 >= args.size()) {
                printError(u"Не хватает значения для --file");
                return 2;
            }
            filePath = args[++i];
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    if (filePath.empty()) {
        printError(u"Не указан файл модуля: нужен --file <модуль.bsl>");
        return 2;
    }
    std::ifstream input(std::filesystem::path(v8::base::fromUtf8(filePath)),
                        std::ios::binary);
    if (!input) {
        printError(u"Не удалось открыть файл модуля: " + v8::base::fromUtf8(filePath));
        return 1;
    }
    const std::string bytes((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    std::string_view view(bytes);
    if (view.size() >= 3 && static_cast<unsigned char>(view[0]) == 0xEF &&
        static_cast<unsigned char>(view[1]) == 0xBB &&
        static_cast<unsigned char>(view[2]) == 0xBF) {
        view.remove_prefix(3);
    }
    const std::u16string text =
        v8::metadata::normalizeFormModule(v8::base::fromUtf8(view));
    if (checkSyntax) {
        v8::base::DiagnosticSink diagnostics;
        const std::unique_ptr<v8::bsl::Module> parsed = v8::bsl::parseModule(text, diagnostics);
        printDiagnostics(diagnostics);
        if (parsed == nullptr) {
            printError(u"Модуль не записан: синтаксис не принят разборщиком.");
            return 1;
        }
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormModule(*editor, v8::base::fromUtf8(args[4]),
                                        v8::base::fromUtf8(args[5]), text, &result,
                                        &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Модуль записан в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:",
                   u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Символов в модуле:", u16Number(static_cast<std::uint32_t>(text.size())));
    printField(u"Состояние:", apply ? u"применена в CONFIG"
                                    : u"ожидает применения (CONFIGSAVE)");
    return 0;
}
/// «v8tool form set-events-db»: обработчики событий самой формы прямо в базе.
int runFormSetEventsDb(const std::vector<std::string>& args,
                       const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form set-events-db <база> <справочник> "
                   u"<форма> [--event Имя=Процедура] [--remove-event Имя] "
                   u"[--clear-events] [--apply]");
        return 2;
    }
    v8::metadata::FormEventsUpdate draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    bool apply = false;
    for (std::size_t i = 6; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--apply") {
            apply = true;
            continue;
        }
        if (option == "--clear-events") {
            draft.events.clear = true;
            continue;
        }
        if (option == "--no-handlers") {
            draft.createHandlers = false;
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return 2;
        }
        const std::string value = args[++i];
        if (option == "--event") {
            const std::size_t separator = value.find('=');
            if (separator == std::string::npos || separator == 0 ||
                separator + 1 >= value.size()) {
                printError(u"Для --event ожидается Имя=Процедура, например "
                           u"OnCreateAtServer=ПриСозданииНаСервере");
                return 2;
            }
            v8::metadata::FormEventBinding binding;
            binding.name = v8::base::trim(v8::base::fromUtf8(value.substr(0, separator)));
            binding.handler =
                v8::base::trim(v8::base::fromUtf8(value.substr(separator + 1)));
            if (binding.name.empty() || binding.handler.empty()) {
                printError(u"Для --event ожидается Имя=Процедура");
                return 2;
            }
            draft.events.set.push_back(std::move(binding));
            continue;
        }
        if (option == "--remove-event") {
            draft.events.remove.push_back(v8::base::trim(v8::base::fromUtf8(value)));
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormEvents(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"События записаны в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printHandlersCreated(result.handlersCreated);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form set-field-db»: свойства поля ввода прямо в базе.
int runFormSetFieldDb(const std::vector<std::string>& args,
                      const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form set-field-db <база> <справочник> "
                   u"<форма> <поле> [--new-name имя] [--title текст] "
                   u"[--visible true|false] [--apply]");
        return 2;
    }
    v8::metadata::FormFieldUpdate draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--new-name" && i + 1 < args.size()) {
            draft.newName = v8::base::fromUtf8(args[++i]);
            draft.rename = true;
            continue;
        }
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            draft.updateTitle = true;
            continue;
        }
        if (args[i] == "--visible" && i + 1 < args.size()) {
            const std::string value = args[++i];
            if (value != "true" && value != "false") {
                printError(u"Для --visible ожидается true или false");
                return 2;
            }
            draft.visible = value == "true";
            draft.updateVisible = true;
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormField(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле изменено в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-button-db»: кнопка командной панели с командой формы.
int runFormAddButtonDb(const std::vector<std::string>& args,
                       const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form add-button-db <база> <владелец> "
                   u"<форма> <кнопка> [--title текст] [--command команда] "
                   u"[--action обработчик] [--group контейнер] [--no-handlers] "
                   u"[--apply]");
        return 2;
    }
    v8::metadata::FormButtonDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--command" && i + 1 < args.size()) {
            draft.command = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--action" && i + 1 < args.size()) {
            draft.action = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--group" && i + 1 < args.size()) {
            draft.group = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--no-handlers") {
            draft.createHandlers = false;
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormButton(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Кнопка записана в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printHandlersCreated(result.handlersCreated);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-decoration-db»: надпись в форму базы.
int runFormAddDecorationDb(const std::vector<std::string>& args,
                           const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form add-decoration-db <база> <владелец> "
                   u"<форма> <надпись> [--title текст] [--group группа] [--apply]");
        return 2;
    }
    v8::metadata::FormDecorationDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--group" && i + 1 < args.size()) {
            draft.group = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormDecoration(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Надпись записана в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-pages-db»: группа страниц в форму базы.
int runFormAddPagesDb(const std::vector<std::string>& args,
                      const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form add-pages-db <база> <владелец> "
                   u"<форма> <страницы> [--title текст] [--group группа] [--apply]");
        return 2;
    }
    v8::metadata::FormPagesDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--group" && i + 1 < args.size()) {
            draft.group = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormPages(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Страницы записаны в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-page-db»: страница в группу страниц формы базы.
int runFormAddPageDb(const std::vector<std::string>& args,
                     const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 8 || paths.size() < 8) {
        printError(u"Использование: v8tool form add-page-db <база> <владелец> "
                   u"<форма> <страницы> <страница> [--title текст] [--apply]");
        return 2;
    }
    v8::metadata::FormPageDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.pages = v8::base::fromUtf8(args[6]);
    draft.name = v8::base::fromUtf8(args[7]);
    bool apply = false;
    for (std::size_t i = 8; i < args.size(); ++i) {
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormPage(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Страница записана в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form remove-item-db»: удаление элемента формы из базы.
int runFormRemoveItemDb(const std::vector<std::string>& args,
                        const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form remove-item-db <база> <владелец> "
                   u"<форма> <элемент> [--apply]");
        return 2;
    }
    v8::metadata::FormItemDelete draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::removeFormItem(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Элемент удалён в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form move-item-db»: перестановка элемента формы внутри контейнера.
int runFormMoveItemDb(const std::vector<std::string>& args,
                      const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form move-item-db <база> <владелец> "
                   u"<форма> <элемент> --up|--down [--apply]");
        return 2;
    }
    v8::metadata::FormItemMove draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    draft.offset = 0;
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--up") {
            draft.offset = -1;
            continue;
        }
        if (args[i] == "--down") {
            draft.offset = 1;
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    if (draft.offset == 0) {
        printError(u"Укажите --up или --down");
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormItem(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Элемент переставлен в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-group-db»: создание обычной группы в форме базы вместе с
/// её свойствами — ориентацией, поведением, представлением, показом заголовка
/// и свёрнутостью (замер записи — ADR-0184).
int runFormAddGroupDb(const std::vector<std::string>& args,
                      const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form add-group-db <база> <справочник> "
                   u"<форма> <группа> [--title текст] "
                   u"[--orientation Vertical|Horizontal|AlwaysHorizontal|HorizontalIfPossible] "
                   u"[--behavior Usual|Collapsible|PopUp] "
                   u"[--representation None|Strong|Weak|Normal] "
                   u"[--show-title true|false] [--collapsed true|false] "
                   u"[--hspacing None|Half|Single|OneAndHalf|Double] "
                   u"[--vspacing ...] [--halign Left|Center|Right|Auto] "
                   u"[--valign Top|Center|Bottom|Auto] [--group-halign ...] "
                   u"[--group-valign ...] [--through-align Use|DontUse|Auto] "
                   u"[--left-margin true|false] "
                   u"[--child-items-width Equal|LeftWide|LeftWidest|LeftNarrow|LeftNarrowest] "
                   u"[--children-align None|ItemsLeftTitlesLeft|ItemsRightTitlesLeft|"
                   u"ItemsRightTitlesRight|TitlesLeftDataAuto] "
                   u"[--hstretch true|false|auto] [--vstretch true|false|auto] "
                   u"[--enabled true|false] [--read-only true|false] "
                   u"[--tooltip-representation None|Balloon|Button|ShowTop|ShowLeft|"
                   u"ShowBottom|ShowRight|Auto] [--back-color #RRGGBB|auto] "
                   u"[--title-text-color #RRGGBB|auto] [--collapsed-title текст] "
                   u"[--title-font спека] [--shortcut сочетание] [--format текст] "
                   u"[--current-row-use Use|DontUse|Auto] [--title-data-path путь] [--apply]");
        return 2;
    }
    v8::metadata::FormGroupDraft draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    bool apply = false;
    GroupCliProperties groupProps;
    std::u16string optionError;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        const std::string option = args[i];
        const std::string value = args[++i];
        const GroupOptionResult parsed =
            parseGroupCliOption(option, value, &groupProps, &optionError);
        if (parsed == GroupOptionResult::Failed) {
            printError(optionError);
            return 2;
        }
        if (parsed == GroupOptionResult::Unknown) {
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
            return 2;
        }
    }
    if (groupProps.orientation >= 0) {
        draft.orientation = groupProps.orientation;
    }
    draft.behavior = groupProps.behavior;
    draft.representation = groupProps.representation;
    draft.showTitle = groupProps.showTitle;
    draft.collapsed = groupProps.collapsed;
    draft.horizontalSpacing = groupProps.horizontalSpacing;
    draft.verticalSpacing = groupProps.verticalSpacing;
    draft.horizontalAlign = groupProps.horizontalAlign;
    draft.verticalAlign = groupProps.verticalAlign;
    draft.groupHorizontalAlign = groupProps.groupHorizontalAlign;
    draft.groupVerticalAlign = groupProps.groupVerticalAlign;
    draft.throughAlign = groupProps.throughAlign;
    draft.showLeftMargin = groupProps.showLeftMargin;
    draft.childItemsWidth = groupProps.childItemsWidth;
    draft.childrenAlign = groupProps.childrenAlign;
    draft.controlRepresentation = groupProps.controlRepresentation;
    draft.horizontalStretch = groupProps.horizontalStretch;
    draft.verticalStretch = groupProps.verticalStretch;
    draft.width = groupProps.width;
    draft.height = groupProps.height;
    draft.toolTipRepresentation = groupProps.toolTipRepresentation;
    draft.enabled = groupProps.enabled;
    draft.readOnly = groupProps.readOnly;
    draft.writeBackColor = groupProps.writeBackColor;
    draft.backColor = groupProps.backColor;
    draft.writeTitleTextColor = groupProps.writeTitleTextColor;
    draft.titleTextColor = groupProps.titleTextColor;
    draft.writeCollapsedTitle = groupProps.writeCollapsedTitle;
    draft.collapsedTitle = groupProps.collapsedTitle;
    draft.titleFont = groupProps.titleFont;
    draft.writeShortcut = groupProps.writeShortcut;
    draft.shortcut = groupProps.shortcut;
    draft.writeFormat = groupProps.writeFormat;
    draft.format = groupProps.format;
    draft.currentRowUse = groupProps.currentRowUse;
    draft.writeTitleDataPath = groupProps.writeTitleDataPath;
    draft.titleDataPath = groupProps.titleDataPath;
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormGroup(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Группа записана в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form move-field-in-group-db»: перестановка поля в группе.
int runFormMoveFieldInGroupDb(const std::vector<std::string>& args,
                              const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 8 || paths.size() < 8) {
        printError(u"Использование: v8tool form move-field-in-group-db <база> "
                   u"<справочник> <форма> <группа|страница> <поле> --up|--down [--apply]");
        return 2;
    }
    v8::metadata::FormFieldGroupReorder draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.group = v8::base::fromUtf8(args[6]);
    draft.field = v8::base::fromUtf8(args[7]);
    bool apply = false;
    for (std::size_t i = 8; i < args.size(); ++i) {
        if (args[i] == "--up") {
            draft.offset = -1;
            continue;
        }
        if (args[i] == "--down") {
            draft.offset = 1;
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    if (draft.offset == 0) {
        printError(u"Укажите --up или --down");
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormFieldInGroup(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле переставлено в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form move-field-out-group-db»: возврат поля из группы.
int runFormMoveFieldOutGroupDb(const std::vector<std::string>& args,
                               const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form move-field-out-group-db <база> "
                   u"<справочник> <форма> <поле> [<группа|страница>] [--apply]");
        return 2;
    }
    bool apply = false;
    std::u16string groupWanted;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        // Имя группы необязательно: поле ищется по всему дереву, а группа,
        // если названа, только проверяется.
        if (groupWanted.empty()) {
            groupWanted = v8::base::fromUtf8(args[i]);
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormFieldGroupOut draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.field = v8::base::fromUtf8(args[6]);
    draft.group = groupWanted;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormFieldOutOfGroup(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле возвращено в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form rename-group-db»: переименование группы формы.
int runFormRenameGroupDb(const std::vector<std::string>& args,
                         const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 8 || paths.size() < 8) {
        printError(u"Использование: v8tool form rename-group-db <база> <справочник> "
                   u"<форма> <группа> <новое имя> [--title текст] [--apply]");
        return 2;
    }
    v8::metadata::FormGroupUpdate draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    draft.newName = v8::base::fromUtf8(args[7]);
    bool apply = false;
    for (std::size_t i = 8; i < args.size(); ++i) {
        if (args[i] == "--title" && i + 1 < args.size()) {
            draft.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormGroup(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Группа переименована в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form remove-group-db»: удаление пустой пользовательской группы.
int runFormRemoveGroupDb(const std::vector<std::string>& args,
                         const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 7 || paths.size() < 7) {
        printError(u"Использование: v8tool form remove-group-db <база> <справочник> "
                   u"<форма> <группа> [--apply]");
        return 2;
    }
    bool apply = false;
    for (std::size_t i = 7; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormGroupDelete draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.name = v8::base::fromUtf8(args[6]);
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::removeFormGroup(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Группа удалена из CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form move-field-group-db»: перенос поля в группу или на страницу.
int runFormMoveFieldGroupDb(const std::vector<std::string>& args,
                            const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 8 || paths.size() < 8) {
        printError(u"Использование: v8tool form move-field-group-db <база> "
                   u"<справочник> <форма> <поле> <группа|страница> [--apply]");
        return 2;
    }
    bool apply = false;
    for (std::size_t i = 8; i < args.size(); ++i) {
        if (args[i] == "--apply") {
            apply = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormFieldGroupMove draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    draft.field = v8::base::fromUtf8(args[6]);
    draft.group = v8::base::fromUtf8(args[7]);
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormFieldToGroup(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Поле перенесено в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:", u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

/// «v8tool form add-button»: добавление кнопки в группу или AutoCommandBar.
int runFormAddButton(const std::vector<std::string>& args,
                     const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form add-button <Form.xml> <id-родителя> "
                   u"<имя> [--title текст] [--command команда] [--default]");
        return 2;
    }

    v8::form::FormButtonCreate create;
    create.parentId = v8::base::fromUtf8(args[4]);
    create.name = v8::base::fromUtf8(args[5]);
    create.commandName = u"Form.StandardCommand.Write";
    for (std::size_t i = 6; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--title" && i + 1 < args.size()) {
            create.title = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (option == "--command" && i + 1 < args.size()) {
            create.commandName = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (option == "--default") {
            create.defaultButton = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return 2;
    }

    v8::form::FormSaveResult result;
    if (!v8::form::addUsualButton(paths[3], create, &result)) {
        printError(u"Не удалось добавить кнопку: " + v8::base::fromUtf8(result.error));
        return 1;
    }
    printField(u"Сохранено:", paths[3].u16string());
    if (!result.backup.empty()) {
        printField(u"Резервная копия:", v8::base::fromUtf8(result.backup));
    }
    return 0;
}

/// «v8tool form set»: правка свойств элемента Form.xml без платформы.
int runFormSet(const std::vector<std::string>& args,
               const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 5 || paths.size() < 5) {
        printError(u"Использование: v8tool form set <Form.xml> <id> "
                   u"[--name имя] [--title текст] [--tooltip текст] "
                   u"[--visible true|false] [--enabled true|false] "
                   u"[--readonly true|false] [--multi-line true|false] "
                   u"[--show-title true|false] [--title-location 0..5] "
                   u"[--orientation Vertical|Horizontal] "
                   u"[--representation None|Strong|Weak|Normal] "
                   u"[--behavior Usual|Collapsible] [--collapsed true|false] "
                   u"[--columns N] [--width N] [--height N] "
                   u"[--title-font спека] [--font спека] [--shortcut сочетание] [--format текст] "
                   u"[--current-row-use Use|DontUse|Auto] [--title-data-path путь] "
                   u"[--pages-representation None|TabsOnTop|TabsOnBottom] "
                   u"[--button-group-representation Auto|Compact] "
                   u"[--command-source None|Form|FormCommandPanelGlobalCommands|Item.<имя>] "
                   u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events]");
        return 2;
    }

    v8::form::FormItemEdit edit;
    edit.id = v8::base::fromUtf8(args[4]);
    edit.updateTitle = false;
    edit.updateVisible = false;
    edit.updateWidth = false;
    edit.updateHeight = false;

    for (std::size_t i = 5; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--name" && i + 1 < args.size()) {
            edit.name = v8::base::fromUtf8(args[++i]);
            continue;
        }
        if (option == "--title" && i + 1 < args.size()) {
            edit.title = v8::base::fromUtf8(args[++i]);
            edit.updateTitle = true;
            continue;
        }
        if (option == "--visible" && i + 1 < args.size()) {
            const std::string value = args[++i];
            edit.visible = value == "true" || value == "1";
            edit.updateVisible = true;
            continue;
        }
        if (option == "--tooltip" && i + 1 < args.size()) {
            edit.tooltip = v8::base::fromUtf8(args[++i]);
            edit.updateTooltip = true;
            continue;
        }
        if (option == "--enabled" && i + 1 < args.size()) {
            edit.enabled = args[++i] == "true" || args[i] == "1";
            edit.updateEnabled = true;
            continue;
        }
        if (option == "--readonly" && i + 1 < args.size()) {
            edit.readOnly = args[++i] == "true" || args[i] == "1";
            edit.updateReadOnly = true;
            continue;
        }
        if (option == "--multi-line" && i + 1 < args.size()) {
            edit.multiLine = args[++i] == "true" || args[i] == "1";
            edit.updateMultiLine = true;
            continue;
        }
        if (option == "--show-title" && i + 1 < args.size()) {
            edit.showTitle = args[++i] == "true" || args[i] == "1";
            edit.updateShowTitle = true;
            continue;
        }
        if (option == "--collapsed" && i + 1 < args.size()) {
            edit.collapsed = args[++i] == "true" || args[i] == "1";
            edit.updateCollapsed = true;
            continue;
        }
        if (option == "--title-location" && i + 1 < args.size()) {
            try {
                edit.titleLocation = std::stoi(args[++i]);
            } catch (...) {
                printError(u"Положение заголовка должно быть числом 0..5");
                return 2;
            }
            edit.updateTitleLocation = true;
            continue;
        }
        if (option == "--orientation" && i + 1 < args.size()) {
            edit.orientation = v8::base::fromUtf8(args[++i]);
            edit.updateOrientation = true;
            continue;
        }
        if (option == "--representation" && i + 1 < args.size()) {
            edit.representation = v8::base::fromUtf8(args[++i]);
            edit.updateRepresentation = true;
            continue;
        }
        if (option == "--pages-representation" && i + 1 < args.size()) {
            const std::string value = args[++i];
            if (value == "None" || value == "none" || value == "0") {
                edit.pagesRepresentation = u"None";
            } else if (value == "TabsOnTop" || value == "tabsontop" || value == "1") {
                edit.pagesRepresentation = u"TabsOnTop";
            } else if (value == "TabsOnBottom" || value == "tabsonbottom" || value == "2") {
                edit.pagesRepresentation = u"TabsOnBottom";
            } else {
                printError(u"Для --pages-representation ожидается None, TabsOnTop "
                           u"или TabsOnBottom");
                return 2;
            }
            edit.updatePagesRepresentation = true;
            continue;
        }
        if (option == "--button-group-representation" && i + 1 < args.size()) {
            const std::string value = args[++i];
            if (value == "Auto" || value == "auto" || value == "0") {
                edit.buttonGroupRepresentation = u"Auto";
            } else if (value == "Compact" || value == "compact" || value == "2") {
                edit.buttonGroupRepresentation = u"Compact";
            } else {
                printError(u"Для --button-group-representation ожидается Auto или Compact");
                return 2;
            }
            edit.updateButtonGroupRepresentation = true;
            continue;
        }
        if (option == "--command-source" && i + 1 < args.size()) {
            const std::string value = args[++i];
            const std::u16string source = v8::base::trim(v8::base::fromUtf8(value));
            if (source.empty() || v8::base::equalsIgnoreCase(source, u"None")) {
                edit.commandSource.clear();
            } else if (v8::base::equalsIgnoreCase(source, u"Form")) {
                edit.commandSource = u"Form";
            } else if (v8::base::equalsIgnoreCase(source, u"FormCommandPanelGlobalCommands")) {
                edit.commandSource = u"FormCommandPanelGlobalCommands";
            } else if (source.size() > 5 &&
                       v8::base::equalsIgnoreCase(source.substr(0, 5), u"Item.")) {
                edit.commandSource = source;
            } else {
                printError(u"Для --command-source ожидается None, Form, "
                           u"FormCommandPanelGlobalCommands или Item.<имя>");
                return 2;
            }
            edit.updateCommandSource = true;
            continue;
        }
        if (option == "--behavior" && i + 1 < args.size()) {
            edit.behavior = v8::base::fromUtf8(args[++i]);
            edit.updateBehavior = true;
            continue;
        }
        if (option == "--columns" && i + 1 < args.size()) {
            try {
                edit.columnsCount = std::stoi(args[++i]);
            } catch (...) {
                printError(u"Число колонок должно быть числом");
                return 2;
            }
            edit.updateColumnsCount = true;
            continue;
        }
        if (option == "--width" && i + 1 < args.size()) {
            try {
                edit.width = std::stoi(args[++i]);
            } catch (...) {
                printError(u"Ширина должна быть числом");
                return 2;
            }
            edit.updateWidth = true;
            continue;
        }
        if (option == "--height" && i + 1 < args.size()) {
            try {
                edit.height = std::stoi(args[++i]);
            } catch (...) {
                printError(u"Высота должна быть числом");
                return 2;
            }
            edit.updateHeight = true;
            continue;
        }
        if (option == "--title-font" && i + 1 < args.size()) {
            const std::string value = args[++i];
            v8::metadata::FormFontSpec font;
            std::u16string fontError;
            if (!parseFontOption(value, &font, &fontError)) {
                printError(fontError);
                return 2;
            }
            edit.titleFont = v8::form::FontSpec();
            edit.titleFont.styleRef = font.styleRef;
            edit.titleFont.faceName = font.faceName;
            edit.titleFont.heightTenths = font.heightTenths > 0 ? font.heightTenths : -1;
            edit.titleFont.bold = font.bold;
            edit.titleFont.italic = font.italic;
            edit.titleFont.underline = font.underline;
            edit.titleFont.strikeout = font.strikeout;
            edit.titleFont.hasFlags = font.hasFlags;
            edit.titleFont.styleItem = !font.styleRef.empty();
            // `defined` не поднимается: пустая спека (`auto`) снимает шрифт,
            // и тег `<TitleFont>` из выгрузки удаляется.
            edit.titleFontScale = font.scale;
            edit.updateTitleFont = true;
            continue;
        }
        if (option == "--font" && i + 1 < args.size()) {
            const std::string value = args[++i];
            v8::metadata::FormFontSpec font;
            std::u16string fontError;
            if (!parseFontOption(value, &font, &fontError, "--font")) {
                printError(fontError);
                return 2;
            }
            edit.font = v8::form::FontSpec();
            edit.font.styleRef = font.styleRef;
            edit.font.faceName = font.faceName;
            edit.font.heightTenths = font.heightTenths > 0 ? font.heightTenths : -1;
            edit.font.bold = font.bold;
            edit.font.italic = font.italic;
            edit.font.underline = font.underline;
            edit.font.strikeout = font.strikeout;
            edit.font.hasFlags = font.hasFlags;
            edit.font.styleItem = !font.styleRef.empty();
            // Пустая спека (`auto`) снимает `<Font>` из выгрузки.
            edit.fontScale = font.scale;
            edit.updateFont = true;
            continue;
        }
        if (option == "--shortcut" && i + 1 < args.size()) {
            edit.shortcut = v8::base::fromUtf8(args[++i]);
            if (v8::base::equalsIgnoreCase(edit.shortcut, u"none")) {
                edit.shortcut.clear();
            }
            edit.updateShortcut = true;
            continue;
        }
        if (option == "--format" && i + 1 < args.size()) {
            edit.format = v8::base::fromUtf8(args[++i]);
            edit.updateFormat = true;
            continue;
        }
        if (option == "--current-row-use" && i + 1 < args.size()) {
            const std::string value = args[++i];
            int code = 2;
            if (!groupCurrentRowUseValue(value, &code)) {
                printError(u"Для --current-row-use ожидается Use, DontUse, Auto или 0..2");
                return 2;
            }
            edit.currentRowUse = code;
            edit.updateCurrentRowUse = true;
            continue;
        }
        if (option == "--title-data-path" && i + 1 < args.size()) {
            edit.titleDataPath = v8::base::fromUtf8(args[++i]);
            edit.updateTitleDataPath = true;
            continue;
        }
        // События элемента `<Events>` (замер ADR-0191): `--event Имя=Процедура`
        // добавляет или заменяет обработчик, `--remove-event Имя` снимает его,
        // `--clear-events` снимает все.  Допустимость события у элемента
        // проверяет платформа при загрузке выгрузки.
        if (option == "--event" && i + 1 < args.size()) {
            const std::u16string value = v8::base::fromUtf8(args[++i]);
            const std::size_t separator = value.find(u'=');
            if (separator == std::u16string::npos || separator == 0 ||
                separator + 1 >= value.size()) {
                printError(u"Для --event ожидается Имя=Процедура, например "
                           u"OnChange=ТоварыПриИзменении");
                return 2;
            }
            v8::form::EventBinding binding;
            binding.name = v8::base::trim(value.substr(0, separator));
            binding.handler = v8::base::trim(value.substr(separator + 1));
            if (binding.name.empty() || binding.handler.empty()) {
                printError(u"Для --event ожидается Имя=Процедура");
                return 2;
            }
            edit.events.push_back(std::move(binding));
            edit.updateEvents = true;
            continue;
        }
        if (option == "--remove-event" && i + 1 < args.size()) {
            edit.removeEvents.push_back(v8::base::trim(v8::base::fromUtf8(args[++i])));
            edit.updateEvents = true;
            continue;
        }
        if (option == "--clear-events") {
            edit.clearEvents = true;
            edit.updateEvents = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return 2;
    }

    v8::form::FormSaveResult result;
    if (!v8::form::saveFormItemProperties(paths[3], edit, &result)) {
        printError(u"Не удалось сохранить Form.xml: " +
                   v8::base::fromUtf8(result.error));
        return 1;
    }
    printField(u"Сохранено:", paths[3].u16string());
    if (!result.backup.empty()) {
        printField(u"Резервная копия:", v8::base::fromUtf8(result.backup));
    }
    return 0;
}

/// «v8tool form set-form»: свойства заголовка и обработчики событий самой
/// формы в XML-выгрузке.  Заголовок (`<Title>`, `<AutoTitle>`,
/// `<CommandBarLocation>`, `<VerticalScroll>`) встаёт в порядке платформы,
/// события — блоком `<Events>` рядом с `<AutoCommandBar>` (замер ADR-0197).
int runFormSetForm(const std::vector<std::string>& args,
                   const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 4 || paths.size() < 4) {
        printError(u"Использование: v8tool form set-form <Form.xml> [--title текст] "
                   u"[--auto-title true|false] [--command-bar none|auto|top|bottom] "
                   u"[--vertical-scroll auto|use|use-if-necessary|use-without-stretch] "
                   u"[--event Имя=Процедура] [--remove-event Имя] [--clear-events] "
                   u"[--no-handlers]");
        return 2;
    }
    v8::form::FormHeaderEdit header;
    std::vector<v8::form::EventBinding> events;
    std::vector<std::u16string> removeEvents;
    bool clearEvents = false;
    bool changed = false;
    bool createHandlers = true;
    const auto parseSwitch = [](const std::string& value, bool* out) {
        if (value == "true" || value == "1") {
            *out = true;
            return true;
        }
        if (value == "false" || value == "0") {
            *out = false;
            return true;
        }
        return false;
    };
    for (std::size_t i = 4; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--clear-events") {
            clearEvents = true;
            changed = true;
            continue;
        }
        if (option == "--no-handlers") {
            createHandlers = false;
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return 2;
        }
        const std::string value = args[++i];
        if (option == "--event") {
            const std::size_t separator = value.find('=');
            if (separator == std::string::npos || separator == 0 ||
                separator + 1 >= value.size()) {
                printError(u"Для --event ожидается Имя=Процедура, например "
                           u"OnCreateAtServer=ПриСозданииНаСервере");
                return 2;
            }
            v8::form::EventBinding binding;
            binding.name = v8::base::trim(v8::base::fromUtf8(value.substr(0, separator)));
            binding.handler =
                v8::base::trim(v8::base::fromUtf8(value.substr(separator + 1)));
            if (binding.name.empty() || binding.handler.empty()) {
                printError(u"Для --event ожидается Имя=Процедура");
                return 2;
            }
            events.push_back(std::move(binding));
            changed = true;
            continue;
        }
        if (option == "--remove-event") {
            removeEvents.push_back(v8::base::trim(v8::base::fromUtf8(value)));
            changed = true;
            continue;
        }
        if (option == "--title") {
            header.updateTitle = true;
            header.title = v8::base::fromUtf8(value);
            changed = true;
            continue;
        }
        if (option == "--auto-title") {
            bool flag = true;
            if (!parseSwitch(value, &flag)) {
                printError(u"Для --auto-title ожидается true или false");
                return 2;
            }
            header.updateAutoTitle = true;
            header.autoTitle = flag;
            changed = true;
            continue;
        }
        if (option == "--command-bar") {
            int code = 1;
            if (value == "none") {
                code = 0;
            } else if (value == "auto") {
                code = 1;
            } else if (value == "top") {
                code = 2;
            } else if (value == "bottom") {
                code = 3;
            } else {
                printError(u"Для --command-bar ожидается none, auto, top или bottom");
                return 2;
            }
            header.updateCommandBarLocation = true;
            header.commandBarLocation = code;
            changed = true;
            continue;
        }
        if (option == "--vertical-scroll") {
            v8::form::ScrollPolicy policy = v8::form::ScrollPolicy::Auto;
            if (value == "auto") {
                policy = v8::form::ScrollPolicy::Auto;
            } else if (value == "use") {
                policy = v8::form::ScrollPolicy::Use;
            } else if (value == "use-if-necessary") {
                policy = v8::form::ScrollPolicy::UseIfNecessary;
            } else if (value == "use-without-stretch") {
                policy = v8::form::ScrollPolicy::UseWithoutStretch;
            } else {
                printError(u"Для --vertical-scroll ожидается auto, use, "
                           u"use-if-necessary или use-without-stretch");
                return 2;
            }
            header.updateVerticalScroll = true;
            header.verticalScroll = policy;
            changed = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return 2;
    }
    if (!changed) {
        printError(u"Не указаны изменения формы: нужен --title, --auto-title, "
                   u"--command-bar, --vertical-scroll, --event, --remove-event "
                   u"или --clear-events");
        return 2;
    }
    v8::form::FormSaveResult formResult;
    if (!v8::form::saveFormSettings(paths[3], header, events, removeEvents, clearEvents,
                                    &formResult, createHandlers)) {
        printError(u"Не удалось сохранить Form.xml: " +
                   v8::base::fromUtf8(formResult.error));
        return 1;
    }
    printField(u"Сохранено:", paths[3].u16string());
    if (header.updateTitle) {
        printField(u"Заголовок:", header.title.empty() ? std::u16string(u"(снят)")
                                                       : header.title);
    }
    if (header.updateAutoTitle) {
        printField(u"Автозаголовок:", header.autoTitle ? u"да" : u"нет");
    }
    if (header.updateCommandBarLocation) {
        printField(u"Командная панель:",
                   v8::form::commandBarLocationTitle(header.commandBarLocation));
    }
    if (header.updateVerticalScroll) {
        printField(u"Прокрутка:", v8::form::scrollPolicyTitle(header.verticalScroll));
    }
    if (!formResult.backup.empty()) {
        printField(u"Резервная копия:", v8::base::fromUtf8(formResult.backup));
    }
    if (!formResult.moduleBackup.empty()) {
        printField(u"Копия модуля:", v8::base::fromUtf8(formResult.moduleBackup));
    }
    for (const std::string& handler : formResult.handlersCreated) {
        printField(u"Создан обработчик:", v8::base::fromUtf8(handler));
    }
    return 0;
}

/// «v8tool form set-header-db»: свойства заголовка формы прямо в базе —
/// заголовок (поле 10), автозаголовок (9), положение командной панели (17) и
/// вертикальная прокрутка (блок из 24 полей в конце заголовка, поля 5 и 15
/// блока); номера полей и значения сняты с платформы 8.3.27
/// (ADR-0197, ADR-0198).
int runFormSetHeaderDb(const std::vector<std::string>& args,
                       const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 6 || paths.size() < 6) {
        printError(u"Использование: v8tool form set-header-db <база> <справочник> "
                   u"<форма> [--title текст] [--auto-title true|false] "
                   u"[--command-bar none|auto|top|bottom] "
                   u"[--vertical-scroll auto|use|use-if-necessary|use-without-stretch] "
                   u"[--apply]");
        return 2;
    }
    v8::metadata::FormHeaderUpdate draft;
    draft.catalog = v8::base::fromUtf8(args[4]);
    draft.form = v8::base::fromUtf8(args[5]);
    bool apply = false;
    bool changed = false;
    const auto parseSwitch = [](const std::string& value, bool* out) {
        if (value == "true" || value == "1") {
            *out = true;
            return true;
        }
        if (value == "false" || value == "0") {
            *out = false;
            return true;
        }
        return false;
    };
    for (std::size_t i = 6; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--apply") {
            apply = true;
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return 2;
        }
        const std::string value = args[++i];
        if (option == "--title") {
            draft.updateTitle = true;
            draft.title = v8::base::fromUtf8(value);
            changed = true;
            continue;
        }
        if (option == "--auto-title") {
            bool flag = true;
            if (!parseSwitch(value, &flag)) {
                printError(u"Для --auto-title ожидается true или false");
                return 2;
            }
            draft.updateAutoTitle = true;
            draft.autoTitle = flag;
            changed = true;
            continue;
        }
        if (option == "--command-bar") {
            int code = 1;
            if (value == "none") {
                code = 0;
            } else if (value == "auto") {
                code = 1;
            } else if (value == "top") {
                code = 2;
            } else if (value == "bottom") {
                code = 3;
            } else {
                printError(u"Для --command-bar ожидается none, auto, top или bottom");
                return 2;
            }
            draft.updateCommandBarLocation = true;
            draft.commandBarLocation = code;
            changed = true;
            continue;
        }
        if (option == "--vertical-scroll") {
            int code = 0;
            if (value == "auto") {
                code = 0;
            } else if (value == "use") {
                code = 1;
            } else if (value == "use-if-necessary") {
                code = 2;
            } else if (value == "use-without-stretch") {
                code = 3;
            } else {
                printError(u"Для --vertical-scroll ожидается auto, use, "
                           u"use-if-necessary или use-without-stretch");
                return 2;
            }
            draft.updateVerticalScroll = true;
            draft.verticalScroll = code;
            changed = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return 2;
    }
    if (!changed) {
        printError(u"Не указаны изменения заголовка формы: нужен --title, "
                   u"--auto-title, --command-bar или --vertical-scroll");
        return 2;
    }
    v8::storage::WriteOptions options;
    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(paths[3], options, &error);
    if (editor == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormHeader(*editor, draft, &result, &error)) {
        printError(error);
        editor->discard();
        return 1;
    }
    if (apply) {
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            printError(u"Заголовок записан в CONFIGSAVE, но применить не удалось: " + error);
            editor->discard();
            return 1;
        }
        printField(u"Применено файлов:",
                   u16Number(static_cast<std::uint32_t>(applied.filesApplied)));
    }
    if (!editor->save(&error)) {
        printError(error);
        return 1;
    }
    printField(u"UUID формы:", result.uuid);
    if (draft.updateTitle) {
        printField(u"Заголовок:", draft.title.empty() ? std::u16string(u"(снят)")
                                                      : draft.title);
    }
    if (draft.updateAutoTitle) {
        printField(u"Автозаголовок:", draft.autoTitle ? u"да" : u"нет");
    }
    if (draft.updateCommandBarLocation) {
        printField(u"Командная панель:",
                   v8::form::commandBarLocationTitle(draft.commandBarLocation));
    }
    if (draft.updateVerticalScroll) {
        printField(u"Прокрутка:", v8::form::scrollPolicyTitle(
                                      v8::form::scrollPolicyFromCode(draft.verticalScroll)));
    }
    printField(u"Состояние:", apply ? u"применена в CONFIG" : u"ожидает применения (CONFIGSAVE)");
    return 0;
}

bool takeExternalOption(const std::vector<std::string>& args, std::size_t& i, const char* name,
                        std::string* value, bool* matched) {
    *matched = false;
    const std::string option(name);
    const std::string& argument = args[i];
    if (argument == option) {
        *matched = true;
        if (i + 1 >= args.size()) {
            value->clear();
            return false;
        }
        *value = args[++i];
        return true;
    }
    if (argument.size() > option.size() && argument.compare(0, option.size(), option) == 0 &&
        argument[option.size()] == '=') {
        *matched = true;
        *value = argument.substr(option.size() + 1);
        return true;
    }
    return false;
}

bool parseExternalValueKind(const std::string& text,
                            v8::metadata::cf::ExternalValueKind* kind) {
    const std::string name = v8::base::toUtf8(v8::base::foldCase(v8::base::fromUtf8(text)));
    if (name == "string" || name == "str" || name == "строка") {
        *kind = v8::metadata::cf::ExternalValueKind::String;
        return true;
    }
    if (name == "number" || name == "num" || name == "число") {
        *kind = v8::metadata::cf::ExternalValueKind::Number;
        return true;
    }
    if (name == "date" || name == "дата") {
        *kind = v8::metadata::cf::ExternalValueKind::Date;
        return true;
    }
    if (name == "boolean" || name == "bool" || name == "булево") {
        *kind = v8::metadata::cf::ExternalValueKind::Boolean;
        return true;
    }
    if (name == "reference" || name == "ref" || name == "ссылка") {
        *kind = v8::metadata::cf::ExternalValueKind::Reference;
        return true;
    }
    return false;
}

bool parseExternalUint32(const std::string& text, std::uint32_t* value) {
    std::uint64_t parsed = 0;
    if (!parseCount(text, parsed) || parsed > 0xffffffffULL) {
        return false;
    }
    *value = static_cast<std::uint32_t>(parsed);
    return true;
}

/// GUID-ы типов ссылочного реквизита в выводе CLI: «Ссылка (guid, guid)».
std::u16string externalReferenceSuffix(const std::vector<std::u16string>& referenceTypes) {
    if (referenceTypes.empty()) {
        return {};
    }
    std::u16string suffix = u" (";
    for (std::size_t i = 0; i < referenceTypes.size(); ++i) {
        if (i != 0) {
            suffix += u", ";
        }
        suffix += referenceTypes[i];
    }
    suffix += u")";
    return suffix;
}

void printExternalAttribute(const v8::metadata::cf::ExternalAttributeInfo& attribute,
                            const std::u16string& indent) {
    std::u16string line = indent + attribute.name + u" — " + attribute.typeText +
                          externalReferenceSuffix(attribute.referenceTypes);
    if (!attribute.synonym.empty() && attribute.synonym != attribute.name) {
        line += u" («" + attribute.synonym + u"»)";
    }
    if (!attribute.comment.empty()) {
        line += u" # " + attribute.comment;
    }
    line += u"  [" + attribute.uuid + u"]";
    printLine(line);
}

std::u16string externalFormAttributeTypeText(
    const v8::metadata::cf::ExternalFormAttributeInfo& attribute) {
    std::u16string typeText = attribute.typeText;
    if (attribute.kind == v8::metadata::cf::ExternalValueKind::Unknown &&
        !attribute.typePattern.empty()) {
        typeText += u": ";
        for (char16_t character : attribute.typePattern) {
            typeText += (character == u'\r' || character == u'\n' || character == u'\t')
                            ? u' '
                            : character;
        }
    }
    return typeText;
}

void printExternalFormAttribute(const v8::metadata::cf::ExternalFormAttributeInfo& attribute,
                                const std::u16string& indent) {
    std::u16string line = indent + attribute.name + u" — " +
                          externalFormAttributeTypeText(attribute) +
                          externalReferenceSuffix(attribute.referenceTypes);
    if (!attribute.synonym.empty() && attribute.synonym != attribute.name) {
        line += u" («" + attribute.synonym + u"»)";
    }
    if (attribute.hasUnknownBranches &&
        attribute.kind != v8::metadata::cf::ExternalValueKind::Unknown) {
        line += u" (есть неучтённые ветви)";
    }
    line += u" [id " + u16Number(attribute.id) + u"]";
    if (attribute.isMain) {
        line += u" (главный)";
    }
    printLine(line);
}

void printExternalRemoveError(const std::u16string& error, bool clearReferences) {
    printError(error);
    if (!clearReferences && error.find(u"используется") != std::u16string::npos) {
        printError(u"Повторите с --clear-references, чтобы очистить ссылки и удалить.");
    }
}

void printExternalInfo(const v8::metadata::cf::ExternalObjectInfo& info,
                       const std::vector<v8::metadata::cf::ExternalFormInfo>& forms) {
    printLine(u"Внешний объект: " + std::u16string(v8::metadata::cf::externalKindTitle(info.kind)));
    printLine(u"Имя:        " + info.name);
    if (!info.synonym.empty()) {
        printLine(u"Синоним:    " + info.synonym);
    }
    if (!info.comment.empty()) {
        printLine(u"Комментарий: " + info.comment);
    }
    printLine(u"GUID:       " + info.objectUuid);
    printLine(u"Обёртка:    " + info.rootUuid);
    printLine(u"Реквизиты:  " + u16Number(static_cast<std::uint64_t>(info.attributes.size())));
    for (const v8::metadata::cf::ExternalAttributeInfo& attribute : info.attributes) {
        printExternalAttribute(attribute, u"  ");
    }
    printLine(u"Табличные части: " +
              u16Number(static_cast<std::uint64_t>(info.tabularSections.size())));
    for (const v8::metadata::cf::ExternalTabularSectionInfo& section : info.tabularSections) {
        std::u16string line = u"  " + section.name;
        if (!section.synonym.empty() && section.synonym != section.name) {
            line += u" («" + section.synonym + u"»)";
        }
        line += u"  [" + section.uuid + u"], реквизитов: " +
                u16Number(static_cast<std::uint64_t>(section.attributes.size()));
        printLine(line);
        for (const v8::metadata::cf::ExternalAttributeInfo& attribute : section.attributes) {
            printExternalAttribute(attribute, u"    ");
        }
    }
    printLine(u"Формы:      " + u16Number(static_cast<std::uint64_t>(forms.size())));
    for (const v8::metadata::cf::ExternalFormInfo& form : forms) {
        std::u16string line = u"  " + form.name + u" [" + form.uuid + u"]";
        if (!info.defaultFormUuid.empty() &&
            v8::base::equalsIgnoreCase(form.uuid, info.defaultFormUuid)) {
            line += u" (основная)";
        }
        printLine(line);
    }
    if (info.defaultFormUuid.empty()) {
        printLine(u"Основная форма: не назначена");
    } else {
        bool found = false;
        for (const v8::metadata::cf::ExternalFormInfo& form : forms) {
            if (v8::base::equalsIgnoreCase(form.uuid, info.defaultFormUuid)) {
                printLine(u"Основная форма: " + form.name);
                found = true;
                break;
            }
        }
        if (!found) {
            printLine(u"Основная форма: " + info.defaultFormUuid + u" (форма не найдена)");
        }
    }
}

struct ExternalFieldOptions {
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<v8::metadata::cf::ExternalValueKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
    /// GUID-ы типов ссылочного реквизита (`--ref-guid`).
    std::vector<std::u16string> referenceTypes;
    bool referenceTypesGiven = false;
    bool any() const {
        return newName.has_value() || synonym.has_value() || comment.has_value() ||
               kind.has_value() || length.has_value() || digits.has_value() ||
               fraction.has_value() || referenceTypesGiven;
    }
    bool anyType() const {
        return kind.has_value() || length.has_value() || digits.has_value() ||
               fraction.has_value() || referenceTypesGiven;
    }
};

/// `--ref-guid GUID[,GUID…]` (повторяемый; `--ref` — синоним).  Каждый GUID
/// проверяется и приводится к нижнему регистру: составные типы ссылок 1C
/// задаёт несколькими GUID-ами, а без конфигурации CLI взять их неоткуда.
bool parseExternalReferenceOption(const std::vector<std::string>& args, std::size_t& i,
                                  ExternalFieldOptions* options, bool* matched, bool* ok) {
    *matched = false;
    std::string value;
    bool hit = false;
    bool guids = takeExternalOption(args, i, "--ref-guid", &value, &hit);
    if (!guids && hit) {
        printError(u"Не указано значение --ref-guid");
        *matched = true;
        *ok = false;
        return true;
    }
    if (!guids) {
        bool refHit = false;
        guids = takeExternalOption(args, i, "--ref", &value, &refHit);
        if (!guids && refHit) {
            printError(u"Не указано значение --ref");
            *matched = true;
            *ok = false;
            return true;
        }
    }
    if (!guids) {
        return false;
    }
    *matched = true;
    const std::u16string raw = v8::base::fromUtf8(value);
    std::size_t start = 0;
    std::size_t added = 0;
    while (start <= raw.size()) {
        const std::size_t separator = raw.find_first_of(u",;", start);
        const std::u16string piece = v8::base::trim(raw.substr(
            start, separator == std::u16string::npos ? std::u16string::npos
                                                     : separator - start));
        if (!piece.empty()) {
            if (!v8::metadata::cf::isGuidText(piece)) {
                printError(u"Для --ref-guid ожидается GUID, получено «" + piece + u"»");
                *ok = false;
                return true;
            }
            options->referenceTypes.push_back(v8::metadata::cf::normalizeGuidText(piece));
            ++added;
        }
        if (separator == std::u16string::npos) {
            break;
        }
        start = separator + 1;
    }
    if (added == 0) {
        printError(u"Для --ref-guid нужен хотя бы один GUID");
        *ok = false;
        return true;
    }
    options->referenceTypesGiven = true;
    return true;
}

/// Согласует --type и --ref-guid: --ref-guid допустим только вместе с
/// --type reference, а ссылочному реквизиту нужен хотя бы один GUID типа.
bool validateExternalReferenceOptions(const ExternalFieldOptions& options,
                                      std::u16string* error) {
    if (options.referenceTypesGiven) {
        if (!options.kind.has_value()) {
            *error = u"Для --ref-guid укажите --type reference (ссылка)";
            return false;
        }
        if (*options.kind != v8::metadata::cf::ExternalValueKind::Reference) {
            *error = u"Параметр --ref-guid допустим только с типом reference (ссылка)";
            return false;
        }
    }
    if (options.kind == v8::metadata::cf::ExternalValueKind::Reference &&
        options.referenceTypes.empty()) {
        *error = u"Для типа reference (ссылка) нужен хотя бы один --ref-guid <GUID>";
        return false;
    }
    return true;
}

bool parseExternalFieldOption(const std::vector<std::string>& args, std::size_t& i,
                               ExternalFieldOptions* options, bool* matched, bool* ok) {
    std::string value;
    *matched = false;
    *ok = true;
    if (takeExternalOption(args, i, "--new-name", &value, matched)) {
        options->newName = v8::base::fromUtf8(value);
        return true;
    }
    if (*matched) {
        *ok = false;
        return true;
    }
    if (takeExternalOption(args, i, "--synonym", &value, matched)) {
        options->synonym = v8::base::fromUtf8(value);
        return true;
    }
    if (*matched) {
        *ok = false;
        return true;
    }
    if (takeExternalOption(args, i, "--comment", &value, matched)) {
        options->comment = v8::base::fromUtf8(value);
        return true;
    }
    if (*matched) {
        *ok = false;
        return true;
    }
    if (takeExternalOption(args, i, "--type", &value, matched)) {
        v8::metadata::cf::ExternalValueKind kind = v8::metadata::cf::ExternalValueKind::String;
        if (!parseExternalValueKind(value, &kind)) {
            printError(u"Неизвестный тип реквизита: " + v8::base::fromUtf8(value));
            *ok = false;
            return true;
        }
        options->kind = kind;
        return true;
    }
    if (*matched) {
        *ok = false;
        return true;
    }
    const char* countOptions[] = {"--length", "--digits", "--fraction"};
    std::optional<std::uint32_t>* targets[] = {&options->length, &options->digits,
                                               &options->fraction};
    for (std::size_t k = 0; k < 3; ++k) {
        if (takeExternalOption(args, i, countOptions[k], &value, matched)) {
            std::uint32_t number = 0;
            if (!parseExternalUint32(value, &number)) {
                printError(u"Неверное число в параметре " + v8::base::fromUtf8(countOptions[k]));
                *ok = false;
                return true;
            }
            *targets[k] = number;
            return true;
        }
        if (*matched) {
            *ok = false;
            return true;
        }
    }
    if (parseExternalReferenceOption(args, i, options, matched, ok)) {
        return true;
    }
    return false;
}

// ---- внешние управляемые формы: общие помощники правки ----

/// Команда формы для `ext form command list`.  Действие (обработчик) в
/// `v8::form::Command` не читается, поэтому список берётся из узла формы:
/// запись команды — `{9,{номер,коллекция},"Имя",{…синоним…},…,"Обработчик",…}`.
struct ExternalFormCommandEntry {
    std::u16string id;
    std::u16string name;
    std::u16string synonym;
    std::u16string action;
};

/// Текст двоичной записи формы внешнего объекта.  Форма ищется по имени в
/// составе объекта через `cf`-ридер — тем же путём, что `cf form`.
bool readExternalFormPayloadText(const std::filesystem::path& path,
                                 std::u16string_view formName, std::u16string* text,
                                 std::u16string* error) {
    std::u16string readerError;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &readerError);
    if (reader == nullptr) {
        *error = readerError.empty() ? u"Не удалось открыть внешний файл" : readerError;
        return false;
    }
    v8::metadata::cf::Configuration& configuration = reader->configuration();
    std::u16string formUuid;
    for (v8::metadata::cf::Category& category : configuration.categories) {
        for (v8::metadata::cf::Object& object : category.objects) {
            if (!object.sectionsLoaded && !reader->loadSections(object)) {
                continue;
            }
            const v8::metadata::cf::Section* forms =
                object.section(v8::metadata::cf::SectionKind::Forms);
            if (forms == nullptr) {
                continue;
            }
            for (const v8::metadata::cf::Entry& entry : forms->entries) {
                if (v8::base::equalsIgnoreCase(entry.name, formName)) {
                    formUuid = entry.guid;
                    break;
                }
            }
            if (!formUuid.empty()) {
                break;
            }
        }
        if (!formUuid.empty()) {
            break;
        }
    }
    if (formUuid.empty() || formUuid == u"0") {
        *error = u"Форма «" + std::u16string(formName) + u"» не найдена";
        return false;
    }
    const std::u16string elementName = v8::metadata::cf::referencePayloadName(formUuid);
    std::vector<std::uint8_t> payload;
    if (!reader->readElementPayload(elementName, &payload, &readerError)) {
        *error = readerError.empty()
                     ? u"У формы «" + std::u16string(formName) + u"» не найден payload"
                     : readerError;
        return false;
    }
    const std::optional<std::u16string> decoded = v8::metadata::cf::decodeText(payload);
    if (!decoded.has_value()) {
        *error = u"Не удалось определить кодировку записи формы «" +
                 std::u16string(formName) + u"»";
        return false;
    }
    *text = *decoded;
    return true;
}

bool readExternalFormCommands(const std::filesystem::path& path, std::u16string_view formName,
                              std::vector<ExternalFormCommandEntry>* result,
                              std::u16string* error) {
    std::u16string text;
    if (!readExternalFormPayloadText(path, formName, &text, error)) {
        return false;
    }
    v8::metadata::cf::TextNode root;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(text, root, &parseError)) {
        *error = u"Запись формы не разобрана: " + parseError.toString();
        return false;
    }
    const v8::metadata::cf::TextNode* commands = root.child(5);
    if (commands == nullptr || !commands->isList()) {
        *error = u"В форме нет раздела команд";
        return false;
    }
    result->clear();
    for (std::size_t i = 2; i < commands->children.size(); ++i) {
        const v8::metadata::cf::TextNode& node = commands->children[i];
        if (!node.isList() || node.children.size() < 3) {
            continue;
        }
        ExternalFormCommandEntry entry;
        if (node.children[1].isList() && !node.children[1].children.empty()) {
            entry.id = node.children[1].children[0].scalar();
        }
        entry.name = node.children[2].scalar();
        if (node.children.size() > 3 && node.children[3].isList()) {
            for (const v8::metadata::cf::TextNode& part : node.children[3].children) {
                if (part.isList() && part.children.size() >= 2 &&
                    part.children[0].scalar() == u"ru") {
                    entry.synonym = part.children[1].scalar();
                }
            }
        }
        if (node.children.size() > 8) {
            entry.action = node.children[8].scalar();
        }
        if (!entry.name.empty()) {
            result->push_back(std::move(entry));
        }
    }
    return true;
}

/// Итог правки формы внешнего объекта: строка о выполненном действии, UUID
/// формы и дописанные заготовки обработчиков.
void printExternalFormResult(const v8::metadata::FormWriteResult& result,
                             std::u16string_view message) {
    printLine(message);
    if (!result.uuid.empty()) {
        printField(u"UUID формы:", result.uuid);
    }
    printHandlersCreated(result.handlersCreated);
}

/// Свойства элемента формы из общей таблицы параметров группы: та же
/// раскладка, что у `form set-item-db` (замеры ADR-0184…ADR-0190).
void applyExternalGroupPropertiesToItem(const GroupCliProperties& groupProps,
                                        v8::metadata::FormItemUpdate* draft) {
    if (groupProps.orientation >= 0) {
        draft->updateOrientation = true;
        draft->orientation = groupProps.orientation;
    }
    if (groupProps.behavior >= 0) {
        draft->updateBehavior = true;
        draft->behavior = groupProps.behavior;
    }
    if (groupProps.representation >= 0) {
        draft->updateRepresentation = true;
        draft->representation = groupProps.representation;
    }
    if (groupProps.showTitle >= 0) {
        draft->updateShowTitle = true;
        draft->showTitle = groupProps.showTitle != 0;
    }
    if (groupProps.collapsed >= 0) {
        draft->updateCollapsed = true;
        draft->collapsed = groupProps.collapsed != 0;
    }
    if (groupProps.horizontalSpacing >= 0) {
        draft->updateHorizontalSpacing = true;
        draft->horizontalSpacing = groupProps.horizontalSpacing;
    }
    if (groupProps.verticalSpacing >= 0) {
        draft->updateVerticalSpacing = true;
        draft->verticalSpacing = groupProps.verticalSpacing;
    }
    if (groupProps.horizontalAlign >= 0) {
        draft->updateHorizontalAlign = true;
        draft->horizontalAlign = groupProps.horizontalAlign;
    }
    if (groupProps.verticalAlign >= 0) {
        draft->updateVerticalAlign = true;
        draft->verticalAlign = groupProps.verticalAlign;
    }
    if (groupProps.groupHorizontalAlign >= 0) {
        draft->updateGroupHorizontalAlign = true;
        draft->groupHorizontalAlign = groupProps.groupHorizontalAlign;
    }
    if (groupProps.groupVerticalAlign >= 0) {
        draft->updateGroupVerticalAlign = true;
        draft->groupVerticalAlign = groupProps.groupVerticalAlign;
    }
    if (groupProps.throughAlign >= 0) {
        draft->updateThroughAlign = true;
        draft->throughAlign = groupProps.throughAlign;
    }
    if (groupProps.showLeftMargin >= 0) {
        draft->updateShowLeftMargin = true;
        draft->showLeftMargin = groupProps.showLeftMargin != 0;
    }
    if (groupProps.childItemsWidth >= 0) {
        draft->updateChildItemsWidth = true;
        draft->childItemsWidth = groupProps.childItemsWidth;
    }
    if (groupProps.childrenAlign >= 0) {
        draft->updateChildrenAlign = true;
        draft->childrenAlign = groupProps.childrenAlign;
    }
    if (groupProps.controlRepresentation >= 0) {
        draft->updateControlRepresentation = true;
        draft->controlRepresentation = groupProps.controlRepresentation;
    }
    if (groupProps.horizontalStretch >= 0 || groupProps.verticalStretch >= 0) {
        draft->updateStretch = true;
        if (groupProps.horizontalStretch >= 0) {
            draft->horizontalStretch = groupProps.horizontalStretch;
        }
        if (groupProps.verticalStretch >= 0) {
            draft->verticalStretch = groupProps.verticalStretch;
        }
    }
    if (groupProps.toolTipRepresentation >= 0) {
        draft->updateToolTipRepresentation = true;
        draft->toolTipRepresentation = groupProps.toolTipRepresentation;
    }
    if (groupProps.enabled >= 0) {
        draft->updateEnabled = true;
        draft->enabled = groupProps.enabled != 0;
    }
    if (groupProps.readOnly >= 0) {
        draft->updateReadOnly = true;
        draft->readOnly = groupProps.readOnly != 0;
    }
    if (groupProps.visible >= 0) {
        draft->updateVisible = true;
        draft->visible = groupProps.visible != 0;
    }
    if (groupProps.width >= 0) {
        draft->updateWidth = true;
        draft->width = groupProps.width;
    }
    if (groupProps.height >= 0) {
        draft->updateHeight = true;
        draft->height = groupProps.height;
    }
    if (groupProps.writeBackColor) {
        draft->updateBackColor = true;
        draft->backColor = groupProps.backColor;
    }
    if (groupProps.writeTitleTextColor) {
        draft->updateTitleTextColor = true;
        draft->titleTextColor = groupProps.titleTextColor;
    }
    if (groupProps.writeCollapsedTitle) {
        draft->updateCollapsedTitle = true;
        draft->collapsedTitle = groupProps.collapsedTitle;
    }
    if (groupProps.titleFont.write) {
        draft->titleFont = groupProps.titleFont;
    }
    if (groupProps.writeShortcut) {
        draft->updateShortcut = true;
        draft->shortcut = groupProps.shortcut;
    }
    if (groupProps.writeFormat) {
        draft->updateFormat = true;
        draft->format = groupProps.format;
    }
    if (groupProps.currentRowUse >= 0) {
        draft->updateCurrentRowUse = true;
        draft->currentRowUse = groupProps.currentRowUse;
    }
    if (groupProps.pagesRepresentation >= 0) {
        draft->updatePagesRepresentation = true;
        draft->pagesRepresentation = groupProps.pagesRepresentation;
    }
    if (groupProps.buttonGroupRepresentation >= 0) {
        draft->updateButtonGroupRepresentation = true;
        draft->buttonGroupRepresentation = groupProps.buttonGroupRepresentation;
    }
    if (groupProps.writeCommandSource) {
        draft->updateCommandSource = true;
        draft->commandSource = groupProps.commandSource;
    }
    if (groupProps.writeTitleDataPath) {
        draft->updateTitleDataPath = true;
        draft->titleDataPath = groupProps.titleDataPath;
    }
}

/// Свойства новой группы: та же раскладка, что у `form add-group-db`.
void applyExternalGroupPropertiesToDraft(const GroupCliProperties& groupProps,
                                         v8::metadata::FormGroupDraft* draft) {
    if (groupProps.orientation >= 0) {
        draft->orientation = groupProps.orientation;
    }
    draft->behavior = groupProps.behavior;
    draft->representation = groupProps.representation;
    draft->showTitle = groupProps.showTitle;
    draft->collapsed = groupProps.collapsed;
    draft->horizontalSpacing = groupProps.horizontalSpacing;
    draft->verticalSpacing = groupProps.verticalSpacing;
    draft->horizontalAlign = groupProps.horizontalAlign;
    draft->verticalAlign = groupProps.verticalAlign;
    draft->groupHorizontalAlign = groupProps.groupHorizontalAlign;
    draft->groupVerticalAlign = groupProps.groupVerticalAlign;
    draft->throughAlign = groupProps.throughAlign;
    draft->showLeftMargin = groupProps.showLeftMargin;
    draft->childItemsWidth = groupProps.childItemsWidth;
    draft->childrenAlign = groupProps.childrenAlign;
    draft->controlRepresentation = groupProps.controlRepresentation;
    draft->horizontalStretch = groupProps.horizontalStretch;
    draft->verticalStretch = groupProps.verticalStretch;
    draft->width = groupProps.width;
    draft->height = groupProps.height;
    draft->toolTipRepresentation = groupProps.toolTipRepresentation;
    draft->enabled = groupProps.enabled;
    draft->readOnly = groupProps.readOnly;
    draft->writeBackColor = groupProps.writeBackColor;
    draft->backColor = groupProps.backColor;
    draft->writeTitleTextColor = groupProps.writeTitleTextColor;
    draft->titleTextColor = groupProps.titleTextColor;
    draft->writeCollapsedTitle = groupProps.writeCollapsedTitle;
    draft->collapsedTitle = groupProps.collapsedTitle;
    draft->titleFont = groupProps.titleFont;
    draft->writeShortcut = groupProps.writeShortcut;
    draft->shortcut = groupProps.shortcut;
    draft->writeFormat = groupProps.writeFormat;
    draft->format = groupProps.format;
    draft->currentRowUse = groupProps.currentRowUse;
    draft->writeTitleDataPath = groupProps.writeTitleDataPath;
    draft->titleDataPath = groupProps.titleDataPath;
}

/// Параметры `ext form set-item`: те же, что у `form set-item-db`, кроме
/// `--apply` — внешний файл сохраняется сразу.  При ошибке печатает сообщение.
bool parseExternalFormItemOptions(const std::vector<std::string>& args, std::size_t start,
                                  v8::metadata::FormItemUpdate* draft) {
    const auto parseBool = [](const std::string& value, bool* out) {
        if (value == "true" || value == "1") {
            *out = true;
            return true;
        }
        if (value == "false" || value == "0") {
            *out = false;
            return true;
        }
        return false;
    };
    const auto parseInt = [](const std::string& value, int* out) {
        try {
            *out = std::stoi(value);
            return true;
        } catch (...) {
            return false;
        }
    };
    GroupCliProperties groupProps;
    std::u16string optionError;
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--apply") {
            printError(u"Параметр --apply внешнему файлу не нужен: изменения сохраняются сразу");
            return false;
        }
        if (option == "--clear-events") {
            draft->events.clear = true;
            continue;
        }
        if (option == "--no-handlers") {
            // Заготовки процедур в модуль формы не дописываются (ADR-0193).
            draft->createHandlers = false;
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return false;
        }
        const std::string value = args[++i];
        if (option == "--event") {
            // `--event Имя=Процедура`: ставит или заменяет обработчик события
            // элемента в двоичной форме (замер ADR-0192).
            const std::size_t separator = value.find('=');
            if (separator == std::string::npos || separator == 0 ||
                separator + 1 >= value.size()) {
                printError(u"Для --event ожидается Имя=Процедура, например "
                           u"OnChange=НаименованиеПриИзменении");
                return false;
            }
            v8::metadata::FormEventBinding binding;
            binding.name = v8::base::trim(v8::base::fromUtf8(value.substr(0, separator)));
            binding.handler =
                v8::base::trim(v8::base::fromUtf8(value.substr(separator + 1)));
            if (binding.name.empty() || binding.handler.empty()) {
                printError(u"Для --event ожидается Имя=Процедура");
                return false;
            }
            draft->events.set.push_back(std::move(binding));
            continue;
        }
        if (option == "--remove-event") {
            draft->events.remove.push_back(v8::base::trim(v8::base::fromUtf8(value)));
            continue;
        }
        if (option == "--title") {
            draft->title = v8::base::fromUtf8(value);
            draft->updateTitle = true;
        } else if (option == "--tooltip") {
            draft->tooltip = v8::base::fromUtf8(value);
            draft->updateTooltip = true;
        } else if (option == "--multi-line") {
            if (!parseBool(value, &draft->multiLine)) {
                printError(u"Для --multi-line ожидается true или false");
                return false;
            }
            draft->updateMultiLine = true;
        } else if (option == "--title-location") {
            if (!parseInt(value, &draft->titleLocation)) {
                printError(u"Для --title-location ожидается число 0..5");
                return false;
            }
            draft->updateTitleLocation = true;
        } else if (option == "--font") {
            // Шрифт элемента: у поля ввода, кнопки и надписи (ADR-0187).
            std::u16string fontError;
            if (!parseFontOption(value, &draft->font, &fontError, "--font")) {
                printError(fontError);
                return false;
            }
        } else {
            // Остальные свойства — общая таблица группы (ADR-0185).
            const GroupOptionResult parsed =
                parseGroupCliOption(option, value, &groupProps, &optionError);
            if (parsed == GroupOptionResult::Failed) {
                printError(optionError);
                return false;
            }
            if (parsed == GroupOptionResult::Unknown) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
                return false;
            }
        }
    }
    applyExternalGroupPropertiesToItem(groupProps, draft);
    return true;
}

/// Параметры `ext form set-events`: как у `form set-events-db`, без `--apply`.
/// `changed` сообщает, задано ли хоть одно изменение событий.
bool parseExternalFormEventsOptions(const std::vector<std::string>& args, std::size_t start,
                                    v8::metadata::FormEventsUpdate* draft, bool* changed) {
    if (changed != nullptr) {
        *changed = false;
    }
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--apply") {
            printError(u"Параметр --apply внешнему файлу не нужен: изменения сохраняются сразу");
            return false;
        }
        if (option == "--no-handlers") {
            draft->createHandlers = false;
            continue;
        }
        if (option == "--clear-events") {
            draft->events.clear = true;
            if (changed != nullptr) {
                *changed = true;
            }
            continue;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return false;
        }
        const std::string value = args[++i];
        if (option == "--event") {
            const std::size_t separator = value.find('=');
            if (separator == std::string::npos || separator == 0 ||
                separator + 1 >= value.size()) {
                printError(u"Для --event ожидается Имя=Процедура, например "
                           u"OnCreateAtServer=ПриСозданииНаСервере");
                return false;
            }
            v8::metadata::FormEventBinding binding;
            binding.name = v8::base::trim(v8::base::fromUtf8(value.substr(0, separator)));
            binding.handler =
                v8::base::trim(v8::base::fromUtf8(value.substr(separator + 1)));
            if (binding.name.empty() || binding.handler.empty()) {
                printError(u"Для --event ожидается Имя=Процедура");
                return false;
            }
            draft->events.set.push_back(std::move(binding));
            if (changed != nullptr) {
                *changed = true;
            }
            continue;
        }
        if (option == "--remove-event") {
            draft->events.remove.push_back(v8::base::trim(v8::base::fromUtf8(value)));
            if (changed != nullptr) {
                *changed = true;
            }
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return false;
    }
    return true;
}

/// Параметры `ext form set-header`: как у `form set-header-db`, без `--apply`.
bool parseExternalFormHeaderOptions(const std::vector<std::string>& args, std::size_t start,
                                    v8::metadata::FormHeaderUpdate* draft) {
    bool changed = false;
    const auto parseSwitch = [](const std::string& value, bool* out) {
        if (value == "true" || value == "1") {
            *out = true;
            return true;
        }
        if (value == "false" || value == "0") {
            *out = false;
            return true;
        }
        return false;
    };
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& option = args[i];
        if (option == "--apply") {
            printError(u"Параметр --apply внешнему файлу не нужен: изменения сохраняются сразу");
            return false;
        }
        if (i + 1 >= args.size()) {
            printError(u"Не хватает значения для " + v8::base::fromUtf8(option));
            return false;
        }
        const std::string value = args[++i];
        if (option == "--title") {
            draft->updateTitle = true;
            draft->title = v8::base::fromUtf8(value);
            changed = true;
            continue;
        }
        if (option == "--auto-title") {
            bool flag = true;
            if (!parseSwitch(value, &flag)) {
                printError(u"Для --auto-title ожидается true или false");
                return false;
            }
            draft->updateAutoTitle = true;
            draft->autoTitle = flag;
            changed = true;
            continue;
        }
        if (option == "--command-bar") {
            int code = 1;
            if (value == "none") {
                code = 0;
            } else if (value == "auto") {
                code = 1;
            } else if (value == "top") {
                code = 2;
            } else if (value == "bottom") {
                code = 3;
            } else {
                printError(u"Для --command-bar ожидается none, auto, top или bottom");
                return false;
            }
            draft->updateCommandBarLocation = true;
            draft->commandBarLocation = code;
            changed = true;
            continue;
        }
        if (option == "--vertical-scroll") {
            int code = 0;
            if (value == "auto") {
                code = 0;
            } else if (value == "use") {
                code = 1;
            } else if (value == "use-if-necessary") {
                code = 2;
            } else if (value == "use-without-stretch") {
                code = 3;
            } else {
                printError(u"Для --vertical-scroll ожидается auto, use, "
                           u"use-if-necessary или use-without-stretch");
                return false;
            }
            draft->updateVerticalScroll = true;
            draft->verticalScroll = code;
            changed = true;
            continue;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
        return false;
    }
    if (!changed) {
        printError(u"Не указаны изменения заголовка формы: нужен --title, "
                   u"--auto-title, --command-bar или --vertical-scroll");
        return false;
    }
    return true;
}

/// `ext form command list|add|set|remove`: команды управляемой формы внешнего
/// объекта.  `add` создаёт команду без кнопки; ссылки кнопок на команду
/// хранят её номер, поэтому переименование команды и смена обработчика
/// кнопку не ломают; занятую кнопкой команду удалить нельзя (проверяет
/// библиотека).
int runExternalFormCommand(const std::vector<std::string>& args) {
    if (args.size() < 7) {
        printError(u"Использование: v8tool ext form command list|add|set|remove <файл> <форма> "
                   u"[<команда>] [--new-name имя] [--synonym текст] "
                   u"[--action обработчик] [--no-handlers]");
        return 2;
    }
    const std::string& operation = args[4];
    const std::filesystem::path path(v8::base::fromUtf8(args[5]));
    const std::u16string form = v8::base::fromUtf8(args[6]);
    std::u16string error;
    if (operation == "list") {
        if (args.size() != 7) {
            printError(u"Использование: v8tool ext form command list <файл> <форма>");
            return 2;
        }
        std::vector<ExternalFormCommandEntry> commands;
        if (!readExternalFormCommands(path, form, &commands, &error)) {
            printError(error);
            return 1;
        }
        if (commands.empty()) {
            printLine(u"У формы «" + form + u"» нет команд");
            return 0;
        }
        printLine(u"Команды формы «" + form + u"»: " +
                  u16Number(static_cast<std::uint32_t>(commands.size())));
        for (const ExternalFormCommandEntry& command : commands) {
            std::u16string line = u"  " + command.name;
            if (!command.synonym.empty() && command.synonym != command.name) {
                line += u" («" + command.synonym + u"»)";
            }
            if (!command.id.empty()) {
                line += u" [id " + command.id + u"]";
            }
            line += u" → действие: " + (command.action.empty()
                                             ? std::u16string(u"(не задано)")
                                             : command.action);
            printLine(line);
        }
        return 0;
    }
    if (args.size() < 8) {
        printError(u"Использование: v8tool ext form command add|set|remove <файл> <форма> "
                   u"<команда> [--new-name имя] [--synonym текст] "
                   u"[--action обработчик] [--no-handlers]");
        return 2;
    }
    const std::u16string name = v8::base::fromUtf8(args[7]);
    if (operation == "add") {
        v8::metadata::cf::ExternalFormCommandDraft draft;
        draft.form = form;
        draft.name = name;
        for (std::size_t i = 8; i < args.size(); ++i) {
            if (args[i] == "--no-handlers") {
                draft.createHandlers = false;
                continue;
            }
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
                draft.synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --synonym");
                return 2;
            }
            if (takeExternalOption(args, i, "--action", &value, &matched)) {
                draft.action = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --action");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        if (!v8::metadata::cf::addExternalFormCommand(path, draft, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Команда формы добавлена: " + name);
        if (!draft.synonym.empty()) {
            printField(u"Синоним:", draft.synonym);
        }
        printField(u"Обработчик:",
                   draft.action.empty() ? name : draft.action);
        return 0;
    }
    if (operation == "remove") {
        if (args.size() != 8) {
            printError(u"Использование: v8tool ext form command remove <файл> <форма> "
                       u"<команда>");
            return 2;
        }
        if (!v8::metadata::cf::removeExternalFormCommand(path, form, name, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Команда формы удалена: " + name);
        return 0;
    }
    if (operation != "set") {
        printError(u"Неизвестная операция команды формы: " + v8::base::fromUtf8(operation));
        return 2;
    }
    v8::metadata::cf::ExternalFormCommandUpdate update;
    update.form = form;
    update.name = name;
    for (std::size_t i = 8; i < args.size(); ++i) {
        std::string value;
        bool matched = false;
        if (args[i] == "--no-handlers") {
            update.createHandlers = false;
            continue;
        }
        if (args[i] == "--apply") {
            printError(u"Параметр --apply внешнему файлу не нужен: изменения сохраняются сразу");
            return 2;
        }
        if (takeExternalOption(args, i, "--new-name", &value, &matched)) {
            update.newName = v8::base::fromUtf8(value);
            continue;
        }
        if (matched) {
            printError(u"Не указано значение --new-name");
            return 2;
        }
        if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
            update.synonym = v8::base::fromUtf8(value);
            continue;
        }
        if (matched) {
            printError(u"Не указано значение --synonym");
            return 2;
        }
        if (takeExternalOption(args, i, "--action", &value, &matched)) {
            update.action = v8::base::fromUtf8(value);
            continue;
        }
        if (matched) {
            printError(u"Не указано значение --action");
            return 2;
        }
        printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
        return 2;
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.action.has_value()) {
        printError(u"Не указано, что менять у команды: --new-name, --synonym или --action");
        return 2;
    }
    if (!v8::metadata::cf::updateExternalFormCommand(path, update, &error)) {
        printError(error);
        return 1;
    }
    printLine(u"Команда формы сохранена: " + update.newName.value_or(name));
    if (update.synonym.has_value()) {
        printField(u"Синоним:", update.synonym->empty() ? std::u16string(u"(снят)")
                                                        : *update.synonym);
    }
    if (update.action.has_value()) {
        printField(u"Обработчик:", update.action->empty() ? std::u16string(u"(снят)")
                                                         : *update.action);
    }
    return 0;
}

/// Правка состава, порядка и свойств элементов внешней управляемой формы:
/// `ext form set-item|set-group|set-events|set-header|add-group|add-button|
/// add-decoration|add-pages|add-page|remove-item|move-item|move-field-to-group|
/// move-field-out-of-group|move-field-in-group`.  Параметры повторяют
/// `form *-db`, но `--apply` не нужен — внешний файл сохраняется сразу.
int runExternalFormItemEdit(const std::string& operation,
                            const std::vector<std::string>& args) {
    const std::filesystem::path path(v8::base::fromUtf8(args[4]));
    const std::u16string form = v8::base::fromUtf8(args[5]);
    std::u16string error;

    if (operation == "set-item") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form set-item <файл> <форма> <элемент> "
                       u"[--title текст] [--tooltip текст] [--visible true|false] "
                       u"[--enabled true|false] [--read-only true|false] "
                       u"[--multi-line true|false] [--show-title true|false] "
                       u"[--title-location 0..5] [--width N] [--height N] "
                       u"[--orientation 0..3] [--representation 0..3] [--behavior 0..2] "
                       u"[--collapsed true|false] [--hspacing 0..5] [--vspacing 0..5] "
                       u"[--halign 0..3] [--valign 0..3] [--group-halign 0..3] "
                       u"[--group-valign 0..3] [--through-align 0..2] "
                       u"[--left-margin true|false] [--child-items-width 0..5] "
                       u"[--children-align 1,2,3,5,6] [--hstretch true|false|auto] "
                       u"[--vstretch true|false|auto] [--tooltip-representation 0..3,5..8] "
                       u"[--back-color #RRGGBB|auto] [--title-text-color #RRGGBB|auto] "
                       u"[--collapsed-title текст] [--title-font спека] [--font спека] "
                       u"[--shortcut сочетание] [--format текст] "
                       u"[--current-row-use Use|DontUse|Auto] [--title-data-path путь] "
                       u"[--pages-representation None|TabsOnTop|TabsOnBottom] "
                       u"[--button-group-representation Auto|Compact] "
                       u"[--command-source None|Form|FormCommandPanelGlobalCommands|"
                       u"Item.<имя>] [--event Имя=Процедура] [--remove-event Имя] "
                       u"[--clear-events] [--no-handlers]");
            return 2;
        }
        v8::metadata::FormItemUpdate draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        if (!parseExternalFormItemOptions(args, 7, &draft)) {
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::updateExternalFormItem(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Элемент формы сохранён: " + draft.name);
        return 0;
    }
    if (operation == "set-group") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form set-group <файл> <форма> <группа> "
                       u"[<новое имя>] [--new-name имя] [--title текст]");
            return 2;
        }
        v8::metadata::FormGroupUpdate draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        draft.newName = draft.name;
        bool haveName = false;
        bool haveTitle = false;
        for (std::size_t i = 7; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            if (takeExternalOption(args, i, "--new-name", &value, &matched)) {
                if (haveName) {
                    printError(u"Новое имя группы указано дважды");
                    return 2;
                }
                draft.newName = v8::base::fromUtf8(value);
                haveName = true;
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --new-name");
                return 2;
            }
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                haveTitle = true;
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (args[i].rfind("--", 0) == 0) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            if (haveName) {
                printError(u"Новое имя группы указано дважды");
                return 2;
            }
            draft.newName = v8::base::fromUtf8(args[i]);
            haveName = true;
        }
        if (!haveName && !haveTitle) {
            printError(u"Не указано, что менять у группы: новое имя или --title");
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::updateExternalFormGroup(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Группа формы сохранена: " + draft.newName);
        return 0;
    }
    if (operation == "set-events") {
        v8::metadata::FormEventsUpdate draft;
        draft.form = form;
        bool changed = false;
        if (!parseExternalFormEventsOptions(args, 6, &draft, &changed)) {
            return 2;
        }
        if (!changed) {
            printError(u"Не указаны события: нужен --event, --remove-event или "
                       u"--clear-events");
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::updateExternalFormEvents(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"События формы сохранены");
        return 0;
    }
    if (operation == "set-header") {
        v8::metadata::FormHeaderUpdate draft;
        draft.form = form;
        if (!parseExternalFormHeaderOptions(args, 6, &draft)) {
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::updateExternalFormHeader(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Заголовок формы сохранён");
        if (draft.updateTitle) {
            printField(u"Заголовок:", draft.title.empty() ? std::u16string(u"(снят)")
                                                          : draft.title);
        }
        if (draft.updateAutoTitle) {
            printField(u"Автозаголовок:", draft.autoTitle ? u"да" : u"нет");
        }
        if (draft.updateCommandBarLocation) {
            printField(u"Командная панель:",
                       v8::form::commandBarLocationTitle(draft.commandBarLocation));
        }
        if (draft.updateVerticalScroll) {
            printField(u"Прокрутка:", v8::form::scrollPolicyTitle(
                                          v8::form::scrollPolicyFromCode(draft.verticalScroll)));
        }
        return 0;
    }
    if (operation == "add-group") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form add-group <файл> <форма> <группа> "
                       u"[--title текст] [--orientation Vertical|Horizontal|"
                       u"AlwaysHorizontal|HorizontalIfPossible] "
                       u"[--behavior Usual|Collapsible|PopUp] "
                       u"[--representation None|Strong|Weak|Normal] "
                       u"[--show-title true|false] [--collapsed true|false] "
                       u"[--hspacing 0..5] [--vspacing 0..5] [--halign 0..3] "
                       u"[--valign 0..3] [--group-halign 0..3] [--group-valign 0..3] "
                       u"[--through-align 0..2] [--left-margin true|false] "
                       u"[--child-items-width 0..5] [--children-align 1,2,3,5,6] "
                       u"[--hstretch true|false|auto] [--vstretch true|false|auto] "
                       u"[--enabled true|false] [--read-only true|false] "
                       u"[--tooltip-representation 0..3,5..8] "
                       u"[--back-color #RRGGBB|auto] [--title-text-color #RRGGBB|auto] "
                       u"[--collapsed-title текст] [--title-font спека] "
                       u"[--shortcut сочетание] [--format текст] "
                       u"[--current-row-use Use|DontUse|Auto] [--title-data-path путь]");
            return 2;
        }
        v8::metadata::FormGroupDraft draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        GroupCliProperties groupProps;
        std::u16string optionError;
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (i + 1 >= args.size()) {
                printError(u"Не хватает значения для " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            const std::string option = args[i];
            const std::string optionValue = args[++i];
            const GroupOptionResult parsed =
                parseGroupCliOption(option, optionValue, &groupProps, &optionError);
            if (parsed == GroupOptionResult::Failed) {
                printError(optionError);
                return 2;
            }
            if (parsed == GroupOptionResult::Unknown) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(option));
                return 2;
            }
        }
        applyExternalGroupPropertiesToDraft(groupProps, &draft);
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::addExternalFormGroup(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Группа добавлена: " + draft.name);
        return 0;
    }
    if (operation == "add-button") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form add-button <файл> <форма> <кнопка> "
                       u"[--title текст] [--command команда] [--action обработчик] "
                       u"[--group контейнер] [--no-handlers]");
            return 2;
        }
        v8::metadata::FormButtonDraft draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--no-handlers") {
                draft.createHandlers = false;
                continue;
            }
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (takeExternalOption(args, i, "--command", &value, &matched)) {
                draft.command = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --command");
                return 2;
            }
            if (takeExternalOption(args, i, "--action", &value, &matched)) {
                draft.action = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --action");
                return 2;
            }
            if (takeExternalOption(args, i, "--group", &value, &matched)) {
                draft.group = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --group");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::addExternalFormButton(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Кнопка добавлена: " + draft.name);
        return 0;
    }
    if (operation == "add-decoration") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form add-decoration <файл> <форма> "
                       u"<надпись> [--title текст] [--group группа]");
            return 2;
        }
        v8::metadata::FormDecorationDraft draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (takeExternalOption(args, i, "--group", &value, &matched)) {
                draft.group = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --group");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::addExternalFormDecoration(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Надпись добавлена: " + draft.name);
        return 0;
    }
    if (operation == "add-pages") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form add-pages <файл> <форма> <страницы> "
                       u"[--title текст] [--group группа]");
            return 2;
        }
        v8::metadata::FormPagesDraft draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (takeExternalOption(args, i, "--group", &value, &matched)) {
                draft.group = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --group");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::addExternalFormPages(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Группа страниц добавлена: " + draft.name);
        return 0;
    }
    if (operation == "add-page") {
        if (args.size() < 8) {
            printError(u"Использование: v8tool ext form add-page <файл> <форма> <страницы> "
                       u"<страница> [--title текст]");
            return 2;
        }
        v8::metadata::FormPageDraft draft;
        draft.form = form;
        draft.pages = v8::base::fromUtf8(args[6]);
        draft.name = v8::base::fromUtf8(args[7]);
        for (std::size_t i = 8; i < args.size(); ++i) {
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::addExternalFormPage(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Страница добавлена: " + draft.name);
        return 0;
    }
    if (operation == "remove-item") {
        if (args.size() != 7) {
            printError(u"Использование: v8tool ext form remove-item <файл> <форма> <элемент>");
            return 2;
        }
        v8::metadata::FormItemDelete draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::removeExternalFormItem(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Элемент формы удалён: " + draft.name);
        return 0;
    }
    if (operation == "move-item") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form move-item <файл> <форма> <элемент> "
                       u"--up|--down");
            return 2;
        }
        v8::metadata::FormItemMove draft;
        draft.form = form;
        draft.name = v8::base::fromUtf8(args[6]);
        draft.offset = 0;
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--up") {
                draft.offset = -1;
                continue;
            }
            if (args[i] == "--down") {
                draft.offset = 1;
                continue;
            }
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        if (draft.offset == 0) {
            printError(u"Укажите --up или --down");
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::moveExternalFormItem(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Элемент формы переставлен: " + draft.name);
        return 0;
    }
    if (operation == "move-field-to-group") {
        if (args.size() < 8) {
            printError(u"Использование: v8tool ext form move-field-to-group <файл> <форма> "
                       u"<поле> <группа|страница>");
            return 2;
        }
        v8::metadata::FormFieldGroupMove draft;
        draft.form = form;
        draft.field = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--group", &value, &matched)) {
                if (!draft.group.empty()) {
                    printError(u"Группа указана дважды");
                    return 2;
                }
                draft.group = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --group");
                return 2;
            }
            if (args[i].rfind("--", 0) == 0) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            if (!draft.group.empty()) {
                printError(u"Группа указана дважды");
                return 2;
            }
            draft.group = v8::base::fromUtf8(args[i]);
        }
        if (draft.group.empty()) {
            printError(u"Не указана группа или страница: <группа|страница>");
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::moveExternalFormFieldToGroup(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Поле перенесено в группу: " + draft.field +
                                             u" → " + draft.group);
        return 0;
    }
    if (operation == "move-field-out-of-group") {
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form move-field-out-of-group <файл> "
                       u"<форма> <поле> [<группа|страница>]");
            return 2;
        }
        v8::metadata::FormFieldGroupOut draft;
        draft.form = form;
        draft.field = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--group", &value, &matched)) {
                if (!draft.group.empty()) {
                    printError(u"Группа указана дважды");
                    return 2;
                }
                draft.group = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --group");
                return 2;
            }
            if (args[i].rfind("--", 0) == 0) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            if (!draft.group.empty()) {
                printError(u"Группа указана дважды");
                return 2;
            }
            draft.group = v8::base::fromUtf8(args[i]);
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, draft, &result,
                                                               &error)) {
            printError(error);
            return 1;
        }
        std::u16string message = u"Поле возвращено на верхний уровень: " + draft.field;
        if (!draft.group.empty()) {
            message += u" (из «" + draft.group + u"»)";
        }
        printExternalFormResult(result, message);
        return 0;
    }
    if (operation == "move-field-in-group") {
        if (args.size() < 8) {
            printError(u"Использование: v8tool ext form move-field-in-group <файл> "
                       u"<форма> <группа|страница> <поле> --up|--down");
            return 2;
        }
        v8::metadata::FormFieldGroupReorder draft;
        draft.form = form;
        draft.group = v8::base::fromUtf8(args[6]);
        draft.field = v8::base::fromUtf8(args[7]);
        draft.offset = 0;
        for (std::size_t i = 8; i < args.size(); ++i) {
            if (args[i] == "--up") {
                draft.offset = -1;
                continue;
            }
            if (args[i] == "--down") {
                draft.offset = 1;
                continue;
            }
            if (args[i] == "--apply") {
                printError(u"Параметр --apply внешнему файлу не нужен: изменения "
                           u"сохраняются сразу");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        if (draft.offset == 0) {
            printError(u"Укажите --up или --down");
            return 2;
        }
        v8::metadata::FormWriteResult result;
        if (!v8::metadata::cf::moveExternalFormFieldInGroup(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printExternalFormResult(result, u"Поле переставлено в группе «" + draft.group +
                                             u"»: " + draft.field);
        return 0;
    }
    printError(u"Неизвестная операция формы: " + v8::base::fromUtf8(operation));
    return 2;
}

int runExternal(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        printError(u"Использование: v8tool ext "
                   u"info|new|set|attr|tab|tab-attr|form|form-attr|form-field|form-table|"
                   u"form-module|template|module …");
        return 2;
    }
    const std::string& action = args[2];
    if (action == "info") {
        if (args.size() != 4) {
            printError(u"Использование: v8tool ext info <файл.epf|.erf>");
            return 2;
        }
        v8::metadata::cf::ExternalObjectInfo info;
        std::u16string error;
        if (!v8::metadata::cf::readExternalObject(
                std::filesystem::path(v8::base::fromUtf8(args[3])), &info, &error)) {
            printError(error);
            return 1;
        }
        std::vector<v8::metadata::cf::ExternalFormInfo> forms;
        if (!v8::metadata::cf::readExternalForms(
                std::filesystem::path(v8::base::fromUtf8(args[3])), &forms, &error)) {
            printError(error);
            return 1;
        }
        printExternalInfo(info, forms);
        return 0;
    }
    if (action == "new") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool ext new <файл.epf|.erf> <имя> "
                       u"[--synonym текст] [--comment текст]");
            return 2;
        }
        const std::filesystem::path path(v8::base::fromUtf8(args[3]));
        const std::u16string extension = v8::base::foldCase(path.extension().u16string());
        v8::metadata::cf::ExternalKind kind = v8::metadata::cf::ExternalKind::DataProcessor;
        if (extension == u".erf") {
            kind = v8::metadata::cf::ExternalKind::Report;
        } else if (extension != u".epf") {
            printError(u"Нужен файл с расширением .epf (обработка) или .erf (отчёт)");
            return 2;
        }
        std::u16string synonym;
        std::u16string comment;
        for (std::size_t i = 5; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
                synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --synonym");
                return 2;
            }
            if (takeExternalOption(args, i, "--comment", &value, &matched)) {
                comment = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --comment");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        std::u16string error;
        v8::metadata::cf::ExternalObjectInfo info;
        if (!v8::metadata::cf::createExternalObject(path, kind,
                                                     v8::base::fromUtf8(args[4]), synonym,
                                                     comment, &info, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Создан внешний объект: " + info.name + u" [" + info.objectUuid + u"]");
        return 0;
    }
    if (action == "set") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool ext set <файл> [--name имя] "
                       u"[--synonym текст] [--comment текст]");
            return 2;
        }
        v8::metadata::cf::ExternalObjectUpdate update;
        for (std::size_t i = 4; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--name", &value, &matched)) {
                update.name = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --name");
                return 2;
            }
            if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
                update.synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --synonym");
                return 2;
            }
            if (takeExternalOption(args, i, "--comment", &value, &matched)) {
                update.comment = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --comment");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        if (!update.name.has_value() && !update.synonym.has_value() &&
            !update.comment.has_value()) {
            printError(u"Не указано, что менять: --name, --synonym или --comment");
            return 2;
        }
        std::u16string error;
        v8::metadata::cf::ExternalObjectInfo info;
        if (!v8::metadata::cf::updateExternalObject(
                std::filesystem::path(v8::base::fromUtf8(args[3])), update, &info, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Сохранено: " + info.name);
        return 0;
    }
    if (action == "attr" || action == "tab" || action == "tab-attr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool ext " + v8::base::fromUtf8(action) +
                       u" add|set|remove <файл> <имя> …");
            return 2;
        }
        const std::string& operation = args[3];
        const std::filesystem::path path(v8::base::fromUtf8(args[4]));
        std::u16string error;
        if (action == "attr") {
            if (operation == "remove") {
                bool clearReferences = false;
                for (std::size_t i = 6; i < args.size(); ++i) {
                    if (args[i] == "--clear-references") {
                        clearReferences = true;
                        continue;
                    }
                    printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                    return 2;
                }
                std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
                v8::metadata::cf::ExternalRemoveOptions removeOptions;
                removeOptions.clearReferences = clearReferences;
                removeOptions.references = &references;
                if (!v8::metadata::cf::removeExternalAttribute(
                        path, v8::base::fromUtf8(args[5]), removeOptions, &error)) {
                    printExternalRemoveError(error, clearReferences);
                    return 1;
                }
                printLine(u"Реквизит удалён: " + v8::base::fromUtf8(args[5]));
                if (clearReferences && !references.empty()) {
                    printLine(u"Ссылки очищены: " +
                              u16Number(static_cast<std::uint64_t>(references.size())));
                }
                return 0;
            }
            if (operation != "add" && operation != "set") {
                printError(u"Неизвестная операция: " + v8::base::fromUtf8(operation));
                return 2;
            }
            ExternalFieldOptions options;
            for (std::size_t i = 6; i < args.size(); ++i) {
                bool matched = false;
                bool ok = true;
                if (parseExternalFieldOption(args, i, &options, &matched, &ok)) {
                    if (!ok) {
                        return 2;
                    }
                    continue;
                }
                if (!matched) {
                    printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                    return 2;
                }
            }
            std::u16string referenceError;
            if (!validateExternalReferenceOptions(options, &referenceError)) {
                printError(referenceError);
                return 2;
            }
            if (operation == "add") {
                if (options.newName.has_value()) {
                    printError(u"Для добавления имя задаётся позиционно, а не --new-name");
                    return 2;
                }
                v8::metadata::cf::ExternalAttributeDraft draft;
                draft.name = v8::base::fromUtf8(args[5]);
                draft.synonym = options.synonym.value_or(u"");
                draft.comment = options.comment.value_or(u"");
                draft.kind = options.kind.value_or(v8::metadata::cf::ExternalValueKind::String);
                draft.length = options.length.value_or(20);
                draft.digits = options.digits.value_or(10);
                draft.fraction = options.fraction.value_or(2);
                draft.referenceTypes = options.referenceTypes;
                v8::metadata::cf::ExternalAttributeInfo result;
                if (!v8::metadata::cf::addExternalAttribute(path, draft, &result, &error)) {
                    printError(error);
                    return 1;
                }
                printLine(u"Реквизит добавлен: " + result.name + u" — " + result.typeText +
                          externalReferenceSuffix(result.referenceTypes));
                return 0;
            }
            v8::metadata::cf::ExternalAttributeUpdate update;
            update.name = v8::base::fromUtf8(args[5]);
            update.newName = options.newName;
            update.synonym = options.synonym;
            update.comment = options.comment;
            update.kind = options.kind;
            update.length = options.length;
            update.digits = options.digits;
            update.fraction = options.fraction;
            if (options.referenceTypesGiven) {
                update.referenceTypes = options.referenceTypes;
            }
            if (!update.newName.has_value() && !update.synonym.has_value() &&
                !update.comment.has_value() && !update.kind.has_value() &&
                !update.length.has_value() && !update.digits.has_value() &&
                !update.fraction.has_value() && !update.referenceTypes.has_value()) {
                printError(u"Не указано, что менять у реквизита");
                return 2;
            }
            v8::metadata::cf::ExternalAttributeInfo result;
            if (!v8::metadata::cf::updateExternalAttribute(path, update, &result, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Реквизит сохранён: " + result.name + u" — " + result.typeText +
                      externalReferenceSuffix(result.referenceTypes));
            return 0;
        }
        if (action == "tab") {
            if (operation == "remove") {
                bool clearReferences = false;
                for (std::size_t i = 6; i < args.size(); ++i) {
                    if (args[i] == "--clear-references") {
                        clearReferences = true;
                        continue;
                    }
                    printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                    return 2;
                }
                std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
                v8::metadata::cf::ExternalRemoveOptions removeOptions;
                removeOptions.clearReferences = clearReferences;
                removeOptions.references = &references;
                if (!v8::metadata::cf::removeExternalTabularSection(
                        path, v8::base::fromUtf8(args[5]), removeOptions, &error)) {
                    printExternalRemoveError(error, clearReferences);
                    return 1;
                }
                printLine(u"Табличная часть удалена: " + v8::base::fromUtf8(args[5]));
                if (clearReferences && !references.empty()) {
                    printLine(u"Ссылки очищены: " +
                              u16Number(static_cast<std::uint64_t>(references.size())));
                }
                return 0;
            }
            if (operation != "add" && operation != "set") {
                printError(u"Неизвестная операция: " + v8::base::fromUtf8(operation));
                return 2;
            }
            std::optional<std::u16string> newName;
            std::optional<std::u16string> synonym;
            std::optional<std::u16string> comment;
            for (std::size_t i = 6; i < args.size(); ++i) {
                std::string value;
                bool matched = false;
                if (takeExternalOption(args, i, "--new-name", &value, &matched)) {
                    newName = v8::base::fromUtf8(value);
                    continue;
                }
                if (matched) {
                    printError(u"Не указано значение --new-name");
                    return 2;
                }
                if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
                    synonym = v8::base::fromUtf8(value);
                    continue;
                }
                if (matched) {
                    printError(u"Не указано значение --synonym");
                    return 2;
                }
                if (takeExternalOption(args, i, "--comment", &value, &matched)) {
                    comment = v8::base::fromUtf8(value);
                    continue;
                }
                if (matched) {
                    printError(u"Не указано значение --comment");
                    return 2;
                }
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            if (operation == "add") {
                v8::metadata::cf::ExternalTabularSectionDraft draft;
                draft.name = v8::base::fromUtf8(args[5]);
                draft.synonym = synonym.value_or(u"");
                draft.comment = comment.value_or(u"");
                if (!v8::metadata::cf::addExternalTabularSection(path, draft, nullptr, &error)) {
                    printError(error);
                    return 1;
                }
                printLine(u"Табличная часть добавлена: " + draft.name);
                return 0;
            }
            v8::metadata::cf::ExternalTabularSectionUpdate update;
            update.name = v8::base::fromUtf8(args[5]);
            update.newName = newName;
            update.synonym = synonym;
            update.comment = comment;
            if (!update.newName.has_value() && !update.synonym.has_value() &&
                !update.comment.has_value()) {
                printError(u"Не указано, что менять у табличной части");
                return 2;
            }
            if (!v8::metadata::cf::updateExternalTabularSection(path, update, nullptr, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Табличная часть сохранена: " + v8::base::fromUtf8(args[5]));
            return 0;
        }
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext tab-attr <операция> <файл> "
                       u"<табличная часть> <имя> …");
            return 2;
        }
        const std::u16string tabular = v8::base::fromUtf8(args[5]);
        const std::string& name = args[6];
        if (operation == "remove") {
            bool clearReferences = false;
            for (std::size_t i = 7; i < args.size(); ++i) {
                if (args[i] == "--clear-references") {
                    clearReferences = true;
                    continue;
                }
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
            v8::metadata::cf::ExternalRemoveOptions removeOptions;
            removeOptions.clearReferences = clearReferences;
            removeOptions.references = &references;
            if (!v8::metadata::cf::removeExternalTabularAttribute(
                    path, tabular, v8::base::fromUtf8(name), removeOptions, &error)) {
                printExternalRemoveError(error, clearReferences);
                return 1;
            }
            printLine(u"Реквизит табличной части удалён: " + v8::base::fromUtf8(name));
            if (clearReferences && !references.empty()) {
                printLine(u"Ссылки очищены: " +
                          u16Number(static_cast<std::uint64_t>(references.size())));
            }
            return 0;
        }
        if (operation != "add" && operation != "set") {
            printError(u"Неизвестная операция: " + v8::base::fromUtf8(operation));
            return 2;
        }
        ExternalFieldOptions options;
        for (std::size_t i = 7; i < args.size(); ++i) {
            bool matched = false;
            bool ok = true;
            if (parseExternalFieldOption(args, i, &options, &matched, &ok)) {
                if (!ok) {
                    return 2;
                }
                continue;
            }
            if (!matched) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        std::u16string referenceError;
        if (!validateExternalReferenceOptions(options, &referenceError)) {
            printError(referenceError);
            return 2;
        }
        if (operation == "add") {
            if (options.newName.has_value()) {
                printError(u"Для добавления имя задаётся позиционно, а не --new-name");
                return 2;
            }
            v8::metadata::cf::ExternalTabularAttributeDraft draft;
            draft.tabular = tabular;
            draft.name = v8::base::fromUtf8(name);
            draft.synonym = options.synonym.value_or(u"");
            draft.comment = options.comment.value_or(u"");
            draft.kind = options.kind.value_or(v8::metadata::cf::ExternalValueKind::String);
            draft.length = options.length.value_or(20);
            draft.digits = options.digits.value_or(10);
            draft.fraction = options.fraction.value_or(2);
            draft.referenceTypes = options.referenceTypes;
            v8::metadata::cf::ExternalAttributeInfo result;
            if (!v8::metadata::cf::addExternalTabularAttribute(path, draft, &result, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Реквизит табличной части добавлен: " + result.name + u" — " +
                      result.typeText + externalReferenceSuffix(result.referenceTypes));
            return 0;
        }
        v8::metadata::cf::ExternalTabularAttributeUpdate update;
        update.tabular = tabular;
        update.name = v8::base::fromUtf8(name);
        update.newName = options.newName;
        update.synonym = options.synonym;
        update.comment = options.comment;
        update.kind = options.kind;
        update.length = options.length;
        update.digits = options.digits;
        update.fraction = options.fraction;
        if (options.referenceTypesGiven) {
            update.referenceTypes = options.referenceTypes;
        }
        if (!update.newName.has_value() && !update.synonym.has_value() &&
            !update.comment.has_value() && !update.kind.has_value() &&
            !update.length.has_value() && !update.digits.has_value() &&
            !update.fraction.has_value() && !update.referenceTypes.has_value()) {
            printError(u"Не указано, что менять у реквизита табличной части");
            return 2;
        }
        v8::metadata::cf::ExternalAttributeInfo result;
        if (!v8::metadata::cf::updateExternalTabularAttribute(path, update, &result, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит табличной части сохранён: " + result.name + u" — " +
                  result.typeText + externalReferenceSuffix(result.referenceTypes));
        return 0;
    }
    if (action == "form") {
        if (args.size() < 6) {
            if (args.size() >= 4 && args[3] == "command") {
                printError(u"Использование: v8tool ext form command list|add|set|remove "
                           u"<файл> "
                           u"<форма> [<команда>] [--new-name имя] [--synonym текст] "
                           u"[--action обработчик] [--no-handlers]");
                return 2;
            }
            printError(u"Использование: v8tool ext form add|set|remove|set-default "
                       u"<файл> <имя> …");
            return 2;
        }
        const std::string& operation = args[3];
        if (operation == "command") {
            return runExternalFormCommand(args);
        }
        // Правка элементов, команд и заголовка внешней формы: параметры те же,
        // что у `form *-db`, но без --apply — файл сохраняется сразу.
        const bool itemOperation =
            operation == "set-item" || operation == "set-group" ||
            operation == "set-events" || operation == "set-header" ||
            operation == "add-group" || operation == "add-button" ||
            operation == "add-decoration" || operation == "add-pages" ||
            operation == "add-page" || operation == "remove-item" ||
            operation == "move-item" || operation == "move-field-to-group" ||
            operation == "move-field-out-of-group" || operation == "move-field-in-group";
        if (itemOperation) {
            return runExternalFormItemEdit(operation, args);
        }
        const std::filesystem::path path(v8::base::fromUtf8(args[4]));
        const std::u16string name = v8::base::fromUtf8(args[5]);
        std::u16string error;
        if (operation == "set-default") {
            if (args.size() != 6) {
                printError(u"Использование: v8tool ext form set-default <файл> <форма>");
                return 2;
            }
            if (!v8::metadata::cf::setExternalFormDefault(path, name, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Основная форма: " + name);
            return 0;
        }
        if (operation == "remove") {
            if (args.size() != 6) {
                printError(u"Использование: v8tool ext form remove <файл> <имя>");
                return 2;
            }
            if (!v8::metadata::cf::removeExternalForm(path, name, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Форма удалена: " + name);
            return 0;
        }
        if (operation != "add" && operation != "set") {
            printError(u"Неизвестная операция: " + v8::base::fromUtf8(operation));
            return 2;
        }
        std::optional<std::u16string> newName;
        std::optional<std::u16string> synonym;
        std::optional<std::u16string> comment;
        for (std::size_t i = 6; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--new-name", &value, &matched)) {
                newName = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --new-name");
                return 2;
            }
            if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
                synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --synonym");
                return 2;
            }
            if (takeExternalOption(args, i, "--comment", &value, &matched)) {
                comment = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --comment");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        if (operation == "add") {
            v8::metadata::cf::ExternalFormDraft draft;
            draft.name = name;
            draft.synonym = synonym.value_or(u"");
            draft.comment = comment.value_or(u"");
            v8::metadata::cf::ExternalFormInfo result;
            if (!v8::metadata::cf::addExternalForm(path, draft, &result, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Форма добавлена: " + result.name + u" [" + result.uuid + u"]");
            return 0;
        }
        v8::metadata::cf::ExternalFormUpdate update;
        update.name = name;
        update.newName = newName;
        update.synonym = synonym;
        update.comment = comment;
        if (!update.newName.has_value() && !update.synonym.has_value() &&
            !update.comment.has_value()) {
            printError(u"Не указано, что менять у формы");
            return 2;
        }
        if (!v8::metadata::cf::updateExternalForm(path, update, nullptr, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Форма сохранена: " + newName.value_or(name));
        return 0;
    }
    if (action == "form-attr") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool ext form-attr add|set|remove|list|use-always <файл> "
                       u"<форма> [<имя>] [--type string|number|date|boolean|reference] "
                       u"[--length N] [--digits N] [--fraction N] [--ref-guid GUID] "
                       u"[--synonym текст] [--new-name имя]; "
                       u"use-always <файл> <форма> <реквизит> <колонка> on|off");
            return 2;
        }
        const std::string& operation = args[3];
        const std::filesystem::path path(v8::base::fromUtf8(args[4]));
        const std::u16string form = v8::base::fromUtf8(args[5]);
        std::u16string error;
        if (operation == "list") {
            if (args.size() != 6) {
                printError(u"Использование: v8tool ext form-attr list <файл> <форма>");
                return 2;
            }
            std::vector<v8::metadata::cf::ExternalFormAttributeInfo> attributes;
            if (!v8::metadata::cf::readExternalFormAttributes(path, form, &attributes,
                                                              &error)) {
                printError(error);
                return 1;
            }
            if (attributes.empty()) {
                printLine(u"У формы «" + form + u"» нет реквизитов");
                return 0;
            }
            printLine(u"Реквизиты формы «" + form + u"»: " +
                      u16Number(static_cast<std::uint32_t>(attributes.size())));
            for (const v8::metadata::cf::ExternalFormAttributeInfo& attribute : attributes) {
                printExternalFormAttribute(attribute, u"  ");
            }
            return 0;
        }
        if (args.size() < 7) {
            printError(u"Использование: v8tool ext form-attr add|set|remove <файл> <форма> "
                       u"<имя> [--type string|number|date|boolean|reference] [--length N] "
                       u"[--digits N] [--fraction N] [--ref-guid GUID] [--synonym текст] "
                       u"[--new-name имя]");
            return 2;
        }
        const std::u16string name = v8::base::fromUtf8(args[6]);
        if (operation == "use-always") {
            if (args.size() != 9 ||
                (args[8] != "on" && args[8] != "off")) {
                printError(u"Использование: v8tool ext form-attr use-always <файл> <форма> "
                           u"<реквизит> <колонка> on|off");
                return 2;
            }
            if (!v8::metadata::cf::setExternalFormAttributeUseAlways(
                    path, form, name, v8::base::fromUtf8(args[7]), args[8] == "on",
                    &error)) {
                printError(error);
                return 1;
            }
            printLine(u"«Использовать всегда» " +
                      std::u16string(args[8] == "on" ? u"включено: " : u"выключено: ") +
                      name + u"." + v8::base::fromUtf8(args[7]));
            return 0;
        }
        if (operation == "remove") {
            bool clearReferences = false;
            for (std::size_t i = 7; i < args.size(); ++i) {
                if (args[i] == "--clear-references") {
                    clearReferences = true;
                    continue;
                }
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
            v8::metadata::cf::ExternalRemoveOptions removeOptions;
            removeOptions.clearReferences = clearReferences;
            removeOptions.references = &references;
            if (!v8::metadata::cf::removeExternalFormAttribute(path, form, name, removeOptions,
                                                              &error)) {
                printExternalRemoveError(error, clearReferences);
                return 1;
            }
            printLine(u"Реквизит формы удалён: " + name);
            if (clearReferences && !references.empty()) {
                printLine(u"Ссылки очищены: " +
                          u16Number(static_cast<std::uint64_t>(references.size())));
            }
            return 0;
        }
        if (operation != "add" && operation != "set") {
            printError(u"Неизвестная операция: " + v8::base::fromUtf8(operation));
            return 2;
        }
        ExternalFieldOptions options;
        for (std::size_t i = 7; i < args.size(); ++i) {
            bool matched = false;
            bool ok = true;
            if (parseExternalFieldOption(args, i, &options, &matched, &ok)) {
                if (!ok) {
                    return 2;
                }
                continue;
            }
            if (!matched) {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
        }
        std::u16string referenceError;
        if (!validateExternalReferenceOptions(options, &referenceError)) {
            printError(referenceError);
            return 2;
        }
        if (options.comment.has_value()) {
            printError(u"У реквизита формы нет комментария");
            return 2;
        }
        if (operation == "set") {
            v8::metadata::cf::ExternalFormAttributeUpdate update;
            update.form = form;
            update.name = name;
            update.newName = options.newName;
            update.synonym = options.synonym;
            update.kind = options.kind;
            update.length = options.length;
            update.digits = options.digits;
            update.fraction = options.fraction;
            if (options.referenceTypesGiven) {
                update.referenceTypes = options.referenceTypes;
            }
            if (!update.newName.has_value() && !update.synonym.has_value() &&
                !update.kind.has_value() && !update.length.has_value() &&
                !update.digits.has_value() && !update.fraction.has_value() &&
                !update.referenceTypes.has_value()) {
                printError(u"Не указано, что менять у реквизита формы");
                return 2;
            }
            v8::metadata::cf::ExternalFormAttributeInfo result;
            if (!v8::metadata::cf::updateExternalFormAttribute(path, update, &result,
                                                               &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Реквизит формы сохранён: " + result.name + u" — " +
                      externalFormAttributeTypeText(result) +
                      externalReferenceSuffix(result.referenceTypes) +
                      u" [id " + u16Number(result.id) + u"]");
            return 0;
        }
        if (options.newName.has_value()) {
            printError(u"Для добавления имя задаётся позиционно, а не --new-name");
            return 2;
        }
        v8::metadata::cf::ExternalFormAttributeDraft draft;
        draft.form = form;
        draft.name = name;
        draft.synonym = options.synonym.value_or(u"");
        draft.kind = options.kind.value_or(v8::metadata::cf::ExternalValueKind::String);
        draft.length = options.length.value_or(20);
        draft.digits = options.digits.value_or(10);
        draft.fraction = options.fraction.value_or(2);
        draft.referenceTypes = options.referenceTypes;
        v8::metadata::cf::ExternalFormAttributeInfo result;
        if (!v8::metadata::cf::addExternalFormAttribute(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Реквизит формы добавлен: " + result.name + u" — " + result.typeText +
                  externalReferenceSuffix(result.referenceTypes) + u" [id " +
                  u16Number(result.id) + u"]");
        return 0;
    }
    if (action == "form-field") {
        if (args.size() < 7 || args[3] != "add") {
            printError(u"Использование: v8tool ext form-field add <файл> <форма> <реквизит> "
                       u"[--name <поле>] [--title <заголовок>] "
                       u"[--source form|object|column] [--tabular <ТЧ>]");
            return 2;
        }
        const std::filesystem::path path(v8::base::fromUtf8(args[4]));
        v8::metadata::cf::ExternalFormFieldDraft draft;
        draft.form = v8::base::fromUtf8(args[5]);
        draft.attribute = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--name", &value, &matched)) {
                draft.name = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --name");
                return 2;
            }
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (takeExternalOption(args, i, "--source", &value, &matched)) {
                if (value == "form") {
                    draft.source = v8::metadata::cf::ExternalFormFieldSource::FormAttribute;
                } else if (value == "object") {
                    draft.source = v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute;
                } else if (value == "column") {
                    draft.source = v8::metadata::cf::ExternalFormFieldSource::TabularColumn;
                } else {
                    printError(u"Источник поля должен быть form, object или column");
                    return 2;
                }
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --source");
                return 2;
            }
            if (takeExternalOption(args, i, "--tabular", &value, &matched)) {
                draft.tabular = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --tabular");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        std::u16string error;
        v8::metadata::cf::ExternalFormFieldInfo result;
        if (!v8::metadata::cf::addExternalFormField(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Поле ввода добавлено: " + result.name + u" — " + result.attribute +
                  u" «" + result.title + u"» [id " + u16Number(result.id) + u"]");
        return 0;
    }
    if (action == "form-table") {
        if (args.size() < 7 || args[3] != "add") {
            printError(u"Использование: v8tool ext form-table add <файл> <форма> <ТЧ> "
                       u"[--name <таблица>] [--title <заголовок>] [--no-line-number]");
            return 2;
        }
        const std::filesystem::path path(v8::base::fromUtf8(args[4]));
        v8::metadata::cf::ExternalFormTableDraft draft;
        draft.form = v8::base::fromUtf8(args[5]);
        draft.tabularSection = v8::base::fromUtf8(args[6]);
        for (std::size_t i = 7; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--name", &value, &matched)) {
                draft.name = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --name");
                return 2;
            }
            if (takeExternalOption(args, i, "--title", &value, &matched)) {
                draft.title = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --title");
                return 2;
            }
            if (args[i] == "--no-line-number") {
                draft.withLineNumber = false;
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        std::u16string error;
        v8::metadata::cf::ExternalFormTableInfo result;
        if (!v8::metadata::cf::addExternalFormTable(path, draft, &result, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Таблица добавлена на форму: " + result.name + u" — " +
                  result.tabularSection + u" («" + result.title + u"»), колонок: " +
                  u16Number(static_cast<std::uint64_t>(result.columns.size())));
        return 0;
    }
    if (action == "template") {
        if (args.size() < 6) {
            printError(u"Использование: v8tool ext template add|set|remove|get <файл> <имя> …");
            return 2;
        }
        const std::string& operation = args[3];
        const std::filesystem::path path(v8::base::fromUtf8(args[4]));
        const std::u16string name = v8::base::fromUtf8(args[5]);
        std::u16string error;
        if (operation == "get") {
            std::filesystem::path output;
            for (std::size_t i = 6; i < args.size(); ++i) {
                std::string value;
                bool matched = false;
                if (takeExternalOption(args, i, "--out", &value, &matched)) {
                    output = std::filesystem::path(v8::base::fromUtf8(value));
                    continue;
                }
                if (matched) {
                    printError(u"Не указано значение --out");
                    return 2;
                }
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            v8::metadata::cf::ExternalTemplateKind kind =
                v8::metadata::cf::ExternalTemplateKind::SpreadsheetDocument;
            std::vector<std::uint8_t> body;
            if (!v8::metadata::cf::readExternalTemplateBody(path, name, &kind, &body, &error)) {
                printError(error);
                return 1;
            }
            if (!output.empty()) {
                if (!writeBytes(output, body, &error)) {
                    printError(error);
                    return 1;
                }
                printLine(u"Тело макета выгружено: " + output.u16string());
            }
            printLine(u"Макет: " + name + u" — " +
                      std::u16string(v8::metadata::cf::externalTemplateKindName(kind)) +
                      u", тело: " + u16Number(static_cast<std::uint64_t>(body.size())) + u" байт");
            return 0;
        }
        if (operation == "remove") {
            if (args.size() != 6) {
                printError(u"Использование: v8tool ext template remove <файл> <имя>");
                return 2;
            }
            if (!v8::metadata::cf::removeExternalTemplate(path, name, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Макет удалён: " + name);
            return 0;
        }
        if (operation != "add" && operation != "set") {
            printError(u"Неизвестная операция: " + v8::base::fromUtf8(operation));
            return 2;
        }
        std::optional<std::u16string> newName;
        std::optional<std::u16string> synonym;
        std::optional<std::u16string> comment;
        std::optional<v8::metadata::cf::ExternalTemplateKind> kind;
        std::vector<std::uint8_t> body;
        bool haveBody = false;
        for (std::size_t i = 6; i < args.size(); ++i) {
            std::string value;
            bool matched = false;
            if (takeExternalOption(args, i, "--new-name", &value, &matched)) {
                newName = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --new-name");
                return 2;
            }
            if (takeExternalOption(args, i, "--synonym", &value, &matched)) {
                synonym = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --synonym");
                return 2;
            }
            if (takeExternalOption(args, i, "--comment", &value, &matched)) {
                comment = v8::base::fromUtf8(value);
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --comment");
                return 2;
            }
            if (takeExternalOption(args, i, "--type", &value, &matched)) {
                const std::string type =
                    v8::base::toUtf8(v8::base::foldCase(v8::base::fromUtf8(value)));
                if (type == "spreadsheet" || type == "spreadsheetdocument" || type == "mxl") {
                    kind = v8::metadata::cf::ExternalTemplateKind::SpreadsheetDocument;
                } else if (type == "text" || type == "textdocument") {
                    kind = v8::metadata::cf::ExternalTemplateKind::TextDocument;
                } else if (type == "dcs" || type == "datacompositionschema") {
                    kind = v8::metadata::cf::ExternalTemplateKind::DataCompositionSchema;
                } else if (type == "html" || type == "htmldocument") {
                    kind = v8::metadata::cf::ExternalTemplateKind::HTMLDocument;
                } else if (type == "active" || type == "activedocument") {
                    kind = v8::metadata::cf::ExternalTemplateKind::ActiveDocument;
                } else if (type == "graphic" || type == "graphicalschema") {
                    kind = v8::metadata::cf::ExternalTemplateKind::GraphicalSchema;
                } else if (type == "binary" || type == "binarydata" ||
                           type == "двоичныеданные") {
                    kind = v8::metadata::cf::ExternalTemplateKind::BinaryData;
                } else {
                    printError(u"Неизвестный тип макета: " + v8::base::fromUtf8(value));
                    return 2;
                }
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --type");
                return 2;
            }
            if (takeExternalOption(args, i, "--file", &value, &matched)) {
                std::ifstream source(std::filesystem::path(v8::base::fromUtf8(value)),
                                     std::ios::binary);
                if (!source) {
                    printError(u"Не удалось открыть тело макета: " + v8::base::fromUtf8(value));
                    return 1;
                }
                body.assign(std::istreambuf_iterator<char>(source),
                            std::istreambuf_iterator<char>());
                haveBody = true;
                continue;
            }
            if (matched) {
                printError(u"Не указано значение --file");
                return 2;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        if (operation == "add") {
            v8::metadata::cf::ExternalTemplateDraft draft;
            draft.name = name;
            draft.synonym = synonym.value_or(u"");
            draft.comment = comment.value_or(u"");
            draft.kind =
                kind.value_or(v8::metadata::cf::ExternalTemplateKind::SpreadsheetDocument);
            draft.body = std::move(body);
            v8::metadata::cf::ExternalTemplateInfo result;
            if (!v8::metadata::cf::addExternalTemplate(path, draft, &result, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Макет добавлен: " + result.name + u" — " +
                      std::u16string(v8::metadata::cf::externalTemplateKindName(result.kind)) +
                      u" [" + result.uuid + u"]");
            return 0;
        }
        v8::metadata::cf::ExternalTemplateUpdate update;
        update.name = name;
        update.newName = newName;
        update.synonym = synonym;
        update.comment = comment;
        if (haveBody) {
            update.body = std::move(body);
        }
        if (!update.newName.has_value() && !update.synonym.has_value() &&
            !update.comment.has_value() && !update.body.has_value()) {
            printError(u"Не указано, что менять у макета");
            return 2;
        }
        if (!v8::metadata::cf::updateExternalTemplate(path, update, nullptr, &error)) {
            printError(error);
            return 1;
        }
        printLine(u"Макет сохранён: " + newName.value_or(name));
        return 0;
    }
    if (action == "module") {
        if (args.size() < 4) {
            printError(u"Использование: v8tool ext module get <файл> [--out <файл>] | "
                       u"set <файл> <файл.bsl>");
            return 2;
        }
        const std::string& operation = args[3];
        if (operation == "get") {
            if (args.size() < 5) {
                printError(u"Использование: v8tool ext module get <файл> [--out <файл>]");
                return 2;
            }
            const std::filesystem::path path(v8::base::fromUtf8(args[4]));
            std::filesystem::path output;
            for (std::size_t i = 5; i < args.size(); ++i) {
                std::string value;
                bool matched = false;
                if (takeExternalOption(args, i, "--out", &value, &matched)) {
                    output = std::filesystem::path(v8::base::fromUtf8(value));
                    continue;
                }
                if (matched) {
                    printError(u"Не указано значение --out");
                    return 2;
                }
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            std::u16string text;
            bool present = false;
            std::u16string error;
            if (!v8::metadata::cf::readExternalModule(path, &text, &present, &error)) {
                printError(error);
                return 1;
            }
            if (!present) {
                printLine(u"Модуль объекта не заполнен");
            }
            if (!output.empty()) {
                std::vector<std::uint8_t> bytes;
                const std::string utf8 = v8::base::toUtf8(text);
                bytes.assign(utf8.begin(), utf8.end());
                if (!writeBytes(output, bytes, &error)) {
                    printError(error);
                    return 1;
                }
                printLine(u"Модуль выгружен: " + output.u16string());
                return 0;
            }
            if (!text.empty()) {
                printLine(text);
            }
            return 0;
        }
        if (operation == "set") {
            if (args.size() != 6) {
                printError(u"Использование: v8tool ext module set <файл> <файл.bsl>");
                return 2;
            }
            std::ifstream source(std::filesystem::path(v8::base::fromUtf8(args[5])),
                                 std::ios::binary);
            if (!source) {
                printError(u"Не удалось открыть файл модуля: " + v8::base::fromUtf8(args[5]));
                return 1;
            }
            std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(source)),
                                            std::istreambuf_iterator<char>());
            std::u16string text;
            if (!v8::metadata::cf::decodeText(bytes, nullptr).has_value()) {
                printError(u"Не удалось определить кодировку файла модуля");
                return 1;
            }
            text = *v8::metadata::cf::decodeText(bytes, nullptr);
            std::u16string error;
            if (!v8::metadata::cf::writeExternalModule(
                    std::filesystem::path(v8::base::fromUtf8(args[4])), text, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Модуль объекта сохранён");
            return 0;
        }
        printError(u"Неизвестная операция модуля: " + v8::base::fromUtf8(operation));
        return 2;
    }
    if (action == "form-module") {
        if (args.size() < 5) {
            printError(u"Использование: v8tool ext form-module get <файл> <форма> "
                       u"[--out <файл>] | set <файл> <форма> <файл.bsl>");
            return 2;
        }
        const std::string& operation = args[3];
        if (operation == "get") {
            if (args.size() < 6) {
                printError(u"Использование: v8tool ext form-module get <файл> <форма> "
                           u"[--out <файл>]");
                return 2;
            }
            const std::filesystem::path path(v8::base::fromUtf8(args[4]));
            const std::u16string form = v8::base::fromUtf8(args[5]);
            std::filesystem::path output;
            for (std::size_t i = 6; i < args.size(); ++i) {
                std::string value;
                bool matched = false;
                if (takeExternalOption(args, i, "--out", &value, &matched)) {
                    output = std::filesystem::path(v8::base::fromUtf8(value));
                    continue;
                }
                if (matched) {
                    printError(u"Не указано значение --out");
                    return 2;
                }
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
                return 2;
            }
            v8::metadata::FormModuleInfo info;
            std::u16string error;
            if (!v8::metadata::cf::readExternalFormModule(path, form, &info, &error)) {
                printError(error);
                return 1;
            }
            if (!info.present) {
                printLine(u"Модуль формы не заполнен");
            }
            if (!output.empty()) {
                std::vector<std::uint8_t> bytes;
                const std::string utf8 = v8::base::toUtf8(info.text);
                bytes.assign(utf8.begin(), utf8.end());
                if (!writeBytes(output, bytes, &error)) {
                    printError(error);
                    return 1;
                }
                printLine(u"Модуль формы выгружен: " + output.u16string());
                return 0;
            }
            if (!info.text.empty()) {
                printLine(info.text);
            }
            return 0;
        }
        if (operation == "set") {
            if (args.size() != 7) {
                printError(u"Использование: v8tool ext form-module set <файл> <форма> "
                           u"<файл.bsl>");
                return 2;
            }
            const std::filesystem::path path(v8::base::fromUtf8(args[4]));
            const std::u16string form = v8::base::fromUtf8(args[5]);
            std::ifstream source(std::filesystem::path(v8::base::fromUtf8(args[6])),
                                 std::ios::binary);
            if (!source) {
                printError(u"Не удалось открыть файл модуля: " +
                           v8::base::fromUtf8(args[6]));
                return 1;
            }
            std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(source)),
                                            std::istreambuf_iterator<char>());
            const std::optional<std::u16string> text =
                v8::metadata::cf::decodeText(bytes, nullptr);
            if (!text.has_value()) {
                printError(u"Не удалось определить кодировку файла модуля");
                return 1;
            }
            std::u16string error;
            if (!v8::metadata::cf::writeExternalFormModule(path, form, *text, &error)) {
                printError(error);
                return 1;
            }
            printLine(u"Модуль формы сохранён");
            return 0;
        }
        printError(u"Неизвестная операция модуля формы: " + v8::base::fromUtf8(operation));
        return 2;
    }
    printError(u"Неизвестная команда ext: " + v8::base::fromUtf8(action));
    return 2;
}

int runCli(const std::vector<std::string>& args, const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 2) {
        printUsage();
        return 2;
    }

    const std::string& command = args[1];
    if (command == "version" || command == "--version" || command == "-v") {
        printLine(u"v8toolkit " + v8::base::fromUtf8(std::string(v8::base::kVersion)));
        printLine(u"Платформа: " + v8::base::fromUtf8(v8::base::platformInfo()));
        printLine(u"Компилятор: " + v8::base::fromUtf8(v8::base::compilerInfo()));
        return 0;
    }
    if (command == "help" || command == "--help" || command == "-h") {
        printUsage();
        return 0;
    }
    if (command == "1cd") {
        return runOneCd(args, paths);
    }
    if (command == "cf") {
        return runCf(args, paths);
    }
    if (command == "ext") {
        return runExternal(args);
    }
    if (command == "inspect") {
        if (args.size() < 3 || paths.size() < 3) {
            printError(u"Использование: v8tool inspect <проект> [--all]");
            return 2;
        }
        bool full = false;
        for (std::size_t i = 3; i < args.size(); ++i) {
            if (args[i] == "--all") {
                full = true;
                continue;
            }
            printError(u"Неизвестный параметр: " + v8::base::fromUtf8(args[i]));
            return 2;
        }
        return runInspect(paths[2], full);
    }
    if (command == "form") {
        if (args.size() >= 3 && args[2] == "create") {
            return runFormCreate(args, paths);
        }
        if (args.size() >= 3 && args[2] == "create-db") {
            return runFormCreateDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "rename-db") {
            return runFormRenameDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "delete-db") {
            return runFormDeleteDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-field-db") {
            return runFormAddFieldDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "remove-field-db") {
            return runFormRemoveFieldDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "move-field-db") {
            return runFormMoveFieldDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "set-field-db") {
            return runFormSetFieldDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "set-item-db") {
            return runFormSetItemDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "set-events-db") {
            return runFormSetEventsDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "set-header-db") {
            return runFormSetHeaderDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "module-db") {
            return runFormModuleDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "payload-db") {
            return runFormPayloadDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "set-module-db") {
            return runFormSetModuleDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-group-db") {
            return runFormAddGroupDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "move-field-group-db") {
            return runFormMoveFieldGroupDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "move-field-in-group-db") {
            return runFormMoveFieldInGroupDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "move-field-out-group-db") {
            return runFormMoveFieldOutGroupDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "rename-group-db") {
            return runFormRenameGroupDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "remove-group-db") {
            return runFormRemoveGroupDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-button-db") {
            return runFormAddButtonDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-decoration-db") {
            return runFormAddDecorationDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-pages-db") {
            return runFormAddPagesDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-page-db") {
            return runFormAddPageDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "remove-item-db") {
            return runFormRemoveItemDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "move-item-db") {
            return runFormMoveItemDb(args, paths);
        }
        if (args.size() >= 3 && args[2] == "add-button") {
            return runFormAddButton(args, paths);
        }
        if (args.size() >= 4 && args[2] == "set-form") {
            return runFormSetForm(args, paths);
        }
        if (args.size() < 4 || args[2] != "set") {
            printError(u"Использование: v8tool form set <Form.xml> <id> "
                       u"[--name имя] [--title текст] [--visible true|false] "
                       u"[--width N] [--height N]\n"
                       u"           v8tool form add-button <Form.xml> <id-родителя> <имя> "
                       u"[--title текст] [--command команда] [--default]");
            return 2;
        }
        return runFormSet(args, paths);
    }
    if (command == "xml") {
        if (args.size() < 4 || paths.size() < 4 || args[2] != "check") {
            printError(u"Использование: v8tool xml check <файл.xml>");
            return 2;
        }
        return runXmlCheck(paths[3]);
    }
    if (command == "mxl") {
        // Отдельный файл макета, а не макет из контейнера. Разбор аргументов и
        // сам вывод живут в mxl_command.cpp: его же проверяют тесты.
        ConsoleMxlOutput output;
        return v8::cli::runMxlCommand(args, &output);
    }

    if (command != "check" && command != "lex" && command != "run") {
        printError(u"Неизвестная команда: " + v8::base::fromUtf8(command));
        printUsage();
        return 2;
    }
    if (args.size() < 3 || paths.size() < 3) {
        printError(u"Не указан файл модуля.");
        printUsage();
        return 2;
    }

    const std::filesystem::path& path = paths[2];
    if (command == "check") {
        return runCheck(path);
    }
    if (command == "lex") {
        return runLex(path);
    }
    return runModule(path);
}

} // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    setupConsole();
    std::vector<std::string> args;
    std::vector<std::filesystem::path> paths;
    args.reserve(static_cast<std::size_t>(argc));
    paths.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.push_back(toUtf8(argv[i]));
        paths.emplace_back(argv[i]);
    }
    return runCli(args, paths);
}
#else
int main(int argc, char** argv) {
    setupConsole();
    std::vector<std::string> args;
    std::vector<std::filesystem::path> paths;
    args.reserve(static_cast<std::size_t>(argc));
    paths.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i]);
        paths.emplace_back(argv[i]);
    }
    return runCli(args, paths);
}
#endif

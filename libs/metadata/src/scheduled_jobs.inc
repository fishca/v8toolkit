namespace {

/// Коллекция «Регламентные задания» (замер 8.3.27.1989, платформа 8.3.27).
constexpr char16_t kScheduledJobsClass[] = u"11bdaf85-d5ad-4d91-bb24-aa0eee139052";

/// Дата и время платформы в расписании — 14 цифр `ГГГГММДДЧЧММСС`;
/// незаполненная дата — `0001-01-01`, время — `00:00:00`.
constexpr char16_t kDefaultDateDigits[] = u"00010101";
constexpr char16_t kDefaultTimeDigits[] = u"000000";

bool isDigitString(std::u16string_view text) {
    if (text.empty()) {
        return false;
    }
    for (const char16_t ch : text) {
        if (ch < u'0' || ch > u'9') {
            return false;
        }
    }
    return true;
}

bool readSmallInt(std::u16string_view text, int* value) {
    const std::u16string trimmed = v8::base::trim(text);
    if (!isDigitString(trimmed)) {
        return false;
    }
    int result = 0;
    for (const char16_t ch : trimmed) {
        result = result * 10 + static_cast<int>(ch - u'0');
        if (result > 100000000) {
            return false;
        }
    }
    *value = result;
    return true;
}

/// Разбирает дату `ГГГГ-ММ-ДД` (допускается и слитная запись) в восемь цифр,
/// которые платформа держит в расписании.  Пустая строка — `0001-01-01`.
bool packScheduleDate(std::u16string_view value, std::u16string_view field,
                      std::u16string* packed, std::u16string* error) {
    std::u16string text = v8::base::trim(value);
    if (text.empty()) {
        *packed = kDefaultDateDigits;
        return true;
    }
    text.erase(std::remove(text.begin(), text.end(), u'-'), text.end());
    if (text.size() != 8 || !isDigitString(text)) {
        setError(error, u"Дата «" + std::u16string(field) + u"» должна иметь вид ГГГГ-ММ-ДД");
        return false;
    }
    int year = 0;
    int month = 0;
    int day = 0;
    if (!readSmallInt(std::u16string_view(text).substr(0, 4), &year) ||
        !readSmallInt(std::u16string_view(text).substr(4, 2), &month) ||
        !readSmallInt(std::u16string_view(text).substr(6, 2), &day) || month < 1 || month > 12 ||
        day < 1 || day > 31) {
        setError(error, u"Дата «" + std::u16string(field) + u"» вне допустимого диапазона");
        return false;
    }
    *packed = text;
    return true;
}

/// Разбирает время `ЧЧ:ММ[:СС]` (допускается и слитная запись) в шесть цифр.
/// Пустая строка — `00:00:00`.
bool packScheduleTime(std::u16string_view value, std::u16string_view field,
                      std::u16string* packed, std::u16string* error) {
    std::u16string text = v8::base::trim(value);
    if (text.empty()) {
        *packed = kDefaultTimeDigits;
        return true;
    }
    text.erase(std::remove(text.begin(), text.end(), u':'), text.end());
    if (text.size() == 4) {
        text += u"00";
    }
    if (text.size() != 6 || !isDigitString(text)) {
        setError(error, u"Время «" + std::u16string(field) + u"» должно иметь вид ЧЧ:ММ:СС");
        return false;
    }
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (!readSmallInt(std::u16string_view(text).substr(0, 2), &hour) ||
        !readSmallInt(std::u16string_view(text).substr(2, 2), &minute) ||
        !readSmallInt(std::u16string_view(text).substr(4, 2), &second) || hour > 23 ||
        minute > 59 || second > 59) {
        setError(error, u"Время «" + std::u16string(field) + u"» вне допустимого диапазона");
        return false;
    }
    *packed = text;
    return true;
}

/// `ГГГГ-ММ-ДД` из восьми цифр; `0001-01-01` — незаполненная дата.
std::u16string unpackScheduleDate(std::u16string_view packed) {
    if (packed.size() != 8 || !isDigitString(packed)) {
        return {};
    }
    if (packed == kDefaultDateDigits) {
        return {};
    }
    return std::u16string(packed.substr(0, 4)) + u"-" + std::u16string(packed.substr(4, 2)) +
           u"-" + std::u16string(packed.substr(6, 2));
}

/// `ЧЧ:ММ:СС` из шести цифр; `00:00:00` — незаполненное время.
std::u16string unpackScheduleTime(std::u16string_view packed) {
    if (packed.size() != 6 || !isDigitString(packed)) {
        return {};
    }
    if (packed == kDefaultTimeDigits) {
        return {};
    }
    return std::u16string(packed.substr(0, 2)) + u":" + std::u16string(packed.substr(2, 2)) +
           u":" + std::u16string(packed.substr(4, 2));
}

/// Проверяет поля расписания перед записью: наборы дней и месяцев, диапазоны
/// счётчиков.  Даты и времена проверяются при упаковке.
bool validateScheduleFields(const ScheduledJobSchedule& schedule, std::u16string* error) {
    for (const int day : schedule.weekDays) {
        if (day < 1 || day > 7) {
            setError(error, u"День недели расписания должен быть от 1 до 7");
            return false;
        }
    }
    for (const int month : schedule.months) {
        if (month < 1 || month > 12) {
            setError(error, u"Месяц расписания должен быть от 1 до 12");
            return false;
        }
    }
    if (schedule.weekDayInMonth < 0 || schedule.weekDayInMonth > 5) {
        setError(error, u"Неделя месяца расписания должна быть от 1 до 5 (0 — любая)");
        return false;
    }
    if (schedule.dayInMonth < 0 || schedule.dayInMonth > 31) {
        setError(error, u"День месяца расписания должен быть от 1 до 31 (0 — любой)");
        return false;
    }
    if (schedule.weeksPeriod < 0 || schedule.daysRepeatPeriod < 0 ||
        schedule.completionInterval < 0 || schedule.repeatPeriodInDay < 0 ||
        schedule.repeatPause < 0) {
        setError(error, u"Счётчики расписания не могут быть отрицательными");
        return false;
    }
    return true;
}

std::u16string joinInts(const std::vector<int>& values) {
    std::u16string out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) {
            out += u",";
        }
        out += v8::base::fromUtf8(std::to_string(values[i]));
    }
    return out;
}

bool allDaysOfWeek(const std::vector<int>& days) {
    return days.size() == 7 && days[0] == 1 && days[1] == 2 && days[2] == 3 && days[3] == 4 &&
           days[4] == 5 && days[5] == 6 && days[6] == 7;
}

bool allMonths(const std::vector<int>& months) {
    if (months.size() != 12) {
        return false;
    }
    for (std::size_t i = 0; i < months.size(); ++i) {
        if (months[i] != static_cast<int>(i) + 1) {
            return false;
        }
    }
    return true;
}

/// Собирает файл `<uuid>.0` расписания.  Порядок полей измерен на 8.3.27
/// (ADR-0102): пять дат-времён, интервал завершения, повтор и пауза, дни
/// недели, неделя и день месяца, месяцы, период в неделях и днях.
bool buildScheduledJobScheduleText(const ScheduledJobSchedule& schedule,
                                   std::u16string* text, std::u16string* error) {
    if (!validateScheduleFields(schedule, error)) {
        return false;
    }
    std::u16string beginDate;
    std::u16string endDate;
    std::u16string beginTime;
    std::u16string endTime;
    std::u16string completionTime;
    if (!packScheduleDate(schedule.beginDate, u"начала", &beginDate, error) ||
        !packScheduleDate(schedule.endDate, u"окончания", &endDate, error) ||
        !packScheduleTime(schedule.beginTime, u"начала", &beginTime, error) ||
        !packScheduleTime(schedule.endTime, u"окончания", &endTime, error) ||
        !packScheduleTime(schedule.completionTime, u"завершения", &completionTime, error)) {
        return false;
    }
    std::u16string result = u"{" + beginDate + u"000000," + endDate + u"000000," +
                            std::u16string(kDefaultDateDigits) + beginTime + u"," +
                            std::u16string(kDefaultDateDigits) + endTime + u"," +
                            std::u16string(kDefaultDateDigits) + completionTime + u"," +
                            numberText(schedule.completionInterval) +
                            u"," + numberText(schedule.repeatPeriodInDay) + u"," +
                            numberText(schedule.repeatPause) + u"," +
                            numberText(schedule.weekDays.size());
    for (const int day : schedule.weekDays) {
        result += u"," + numberText(day);
    }
    result += u"," + numberText(schedule.weekDayInMonth) + u"," +
              numberText(schedule.dayInMonth) + u"," + numberText(schedule.months.size());
    for (const int month : schedule.months) {
        result += u"," + numberText(month);
    }
    result += u"," + numberText(schedule.weeksPeriod) + u"," +
              numberText(schedule.daysRepeatPeriod) + u",0}";
    *text = std::move(result);
    return true;
}

/// Разбирает файл `<uuid>.0`.  Отсутствие файла означает расписание по
/// умолчанию: платформа не создаёт его, пока расписание не меняли.
bool parseScheduledJobScheduleText(std::u16string_view text, ScheduledJobSchedule* schedule,
                                   std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 12) {
        setError(error, u"Не удалось разобрать расписание регламентного задания");
        return false;
    }
    const auto integerAt = [&](std::size_t index, int* value) {
        if (index >= root.children.size()) {
            return false;
        }
        bool ok = false;
        const std::int64_t number = root.children[index].toInteger(&ok);
        if (!ok || number < 0 || number > 100000000) {
            return false;
        }
        *value = static_cast<int>(number);
        return true;
    };
    const auto packedAt = [&](std::size_t index, std::u16string* date, std::u16string* time) {
        if (index >= root.children.size()) {
            return false;
        }
        const std::u16string value = root.children[index].scalar();
        if (value.size() != 14 || !isDigitString(value)) {
            return false;
        }
        *date = value.substr(0, 8);
        *time = value.substr(8, 6);
        return true;
    };

    std::u16string beginDateDigits;
    std::u16string beginTimeDigits;
    std::u16string endDateDigits;
    std::u16string endTimeDigits;
    std::u16string completionDateDigits;
    std::u16string completionTimeDigits;
    std::u16string unusedDigits;
    if (!packedAt(0, &beginDateDigits, &unusedDigits) ||
        !packedAt(1, &endDateDigits, &unusedDigits) ||
        !packedAt(2, &completionDateDigits, &beginTimeDigits) ||
        !packedAt(3, &completionDateDigits, &endTimeDigits) ||
        !packedAt(4, &completionDateDigits, &completionTimeDigits)) {
        setError(error, u"В расписании задания неверно записаны дата и время");
        return false;
    }

    ScheduledJobSchedule parsed;
    parsed.beginDate = unpackScheduleDate(beginDateDigits);
    parsed.endDate = unpackScheduleDate(endDateDigits);
    parsed.beginTime = unpackScheduleTime(beginTimeDigits);
    parsed.endTime = unpackScheduleTime(endTimeDigits);
    parsed.completionTime = unpackScheduleTime(completionTimeDigits);
    if (!integerAt(5, &parsed.completionInterval) ||
        !integerAt(6, &parsed.repeatPeriodInDay) || !integerAt(7, &parsed.repeatPause)) {
        setError(error, u"В расписании задания неверно записаны счётчики");
        return false;
    }
    std::size_t index = 8;
    int weekdayCount = 0;
    if (!integerAt(index++, &weekdayCount) || weekdayCount > 7) {
        setError(error, u"В расписании задания неверно записаны дни недели");
        return false;
    }
    parsed.weekDays.clear();
    for (int i = 0; i < weekdayCount; ++i) {
        int day = 0;
        if (!integerAt(index++, &day) || day < 1 || day > 7) {
            setError(error, u"В расписании задания неверно записаны дни недели");
            return false;
        }
        parsed.weekDays.push_back(day);
    }
    if (!integerAt(index++, &parsed.weekDayInMonth) ||
        !integerAt(index++, &parsed.dayInMonth)) {
        setError(error, u"В расписании задания неверно записаны день и неделя месяца");
        return false;
    }
    int monthCount = 0;
    if (!integerAt(index++, &monthCount) || monthCount > 12) {
        setError(error, u"В расписании задания неверно записаны месяцы");
        return false;
    }
    parsed.months.clear();
    for (int i = 0; i < monthCount; ++i) {
        int month = 0;
        if (!integerAt(index++, &month) || month < 1 || month > 12) {
            setError(error, u"В расписании задания неверно записаны месяцы");
            return false;
        }
        parsed.months.push_back(month);
    }
    if (!integerAt(index++, &parsed.weeksPeriod) ||
        !integerAt(index++, &parsed.daysRepeatPeriod)) {
        setError(error, u"В расписании задания неверно записаны период и повтор");
        return false;
    }
    *schedule = std::move(parsed);
    return true;
}

struct ParsedScheduledJob {
    ScheduledJobInfo info;
    std::u16string moduleUuid;
    std::u16string methodName;
};

std::u16string synonymFromNode(const cf::TextNode& node) {
    if (!node.isList()) {
        return {};
    }
    for (std::size_t i = 0; i + 1 < node.children.size(); ++i) {
        if (node.children[i].isString() &&
            v8::base::equalsIgnoreCase(node.children[i].value, u"ru")) {
            return node.children[i + 1].scalar();
        }
    }
    if (node.children.size() >= 3 && node.children[1].isString()) {
        return node.children[2].scalar();
    }
    return {};
}

bool parseScheduledJobText(std::u16string_view text, ParsedScheduledJob* parsed,
                           std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 2 ||
        !root.children[1].isList()) {
        setError(error, u"Не удалось разобрать регламентное задание");
        return false;
    }
    const cf::TextNode& object = root.children[1];
    if (object.children.size() < 10 || !object.children[1].isList()) {
        setError(error, u"Описатель регламентного задания имеет неверную структуру");
        return false;
    }
    const cf::TextNode& descriptor = object.children[1];
    if (descriptor.children.size() < 5 || !descriptor.children[1].isList() ||
        descriptor.children[1].children.size() < 3) {
        setError(error, u"В регламентном задании нет описателя свойств");
        return false;
    }
    parsed->info.uuid = descriptor.children[1].children[2].scalar();
    parsed->info.name = descriptor.children[2].scalar();
    parsed->info.synonym = synonymFromNode(descriptor.children[3]);
    parsed->info.comment = descriptor.children[4].scalar();
    parsed->info.key = object.children[2].scalar();
    parsed->info.description = object.children[3].scalar();
    int use = 0;
    int predefined = 0;
    if (!readSmallInt(object.children[4].scalar(), &use) ||
        !readSmallInt(object.children[5].scalar(), &predefined)) {
        setError(error, u"В регламентном задании неверно записаны флаги");
        return false;
    }
    parsed->info.use = use != 0;
    parsed->info.predefined = predefined != 0;
    parsed->moduleUuid = object.children[6].scalar();
    parsed->methodName = object.children[7].scalar();
    if (!readSmallInt(object.children[8].scalar(), &parsed->info.restartCountOnFailure) ||
        !readSmallInt(object.children[9].scalar(), &parsed->info.restartIntervalOnFailure)) {
        setError(error, u"В регламентном задании неверно записаны счётчики повторов");
        return false;
    }
    parsed->info.method = parsed->methodName;
    if (!parsed->moduleUuid.empty() &&
        parsed->moduleUuid != u"00000000-0000-0000-0000-000000000000") {
        parsed->info.method = u"#" + parsed->moduleUuid;
        if (!parsed->methodName.empty()) {
            parsed->info.method += u"." + parsed->methodName;
        }
    }
    return true;
}

std::u16string buildScheduledJobText(const ScheduledJobInfo& info,
                                     const std::u16string& moduleUuid,
                                     const std::u16string& method) {
    const std::u16string crlf = u"\r\n";
    const std::u16string zero = u"00000000-0000-0000-0000-000000000000";
    std::u16string text = u"{1," + crlf + u"{2," + crlf + u"{3," + crlf + u"{1,0," + info.uuid +
                          u"}," + quoteString(info.name) + u"," + crlf +
                          localizedList(info.synonym) + u"," + quoteString(info.comment) +
                          u",0,0," + zero + u",0}," + quoteString(info.key) + u"," +
                          quoteString(info.description) + u"," + (info.use ? u"1" : u"0") + u"," +
                          (info.predefined ? u"1" : u"0") + u"," + moduleUuid + u"," +
                          quoteString(method) + u"," +
                          v8::base::fromUtf8(std::to_string(info.restartCountOnFailure)) + u"," +
                          v8::base::fromUtf8(std::to_string(info.restartIntervalOnFailure)) +
                          u"},0}";
    return text;
}

/// UUID общих модулей из шапки их описателей: `{1,0,<uuid>}`.  Нужен, чтобы
/// отличать модуль задания от остальных объектов при поиске по имени.
const FileRow* findScheduledJobFile(const std::vector<FileRow>& rows, std::u16string_view name,
                                    const FileRow** objectRow, std::u16string* objectText,
                                    DescriptorSpans* spans, std::u16string* error) {
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return nullptr;
    }
    (void)configRow;
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kScheduledJobsClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return nullptr;
    }
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans candidate;
        if (!locateDescriptor(*text, uuid, candidate, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidate.name, name)) {
            continue;
        }
        *objectRow = row;
        *objectText = *text;
        *spans = std::move(candidate);
        return row;
    }
    setError(error, u"Регламентное задание «" + std::u16string(name) +
                        u"» не найдено в применённой конфигурации");
    return nullptr;
}

bool scheduledJobNameTaken(const std::vector<FileRow>& rows,
                           const std::vector<std::u16string>& uuids,
                           std::u16string_view name, std::u16string_view exceptUuid) {
    for (const std::u16string& uuid : uuids) {
        if (!exceptUuid.empty() && v8::base::equalsIgnoreCase(uuid, exceptUuid)) {
            continue;
        }
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans spans;
        if (locateDescriptor(*text, uuid, spans, nullptr) &&
            v8::base::equalsIgnoreCase(spans.name, name)) {
            return true;
        }
    }
    return false;
}

bool resolveScheduledJobMethod(const std::vector<FileRow>& rows, std::u16string_view value,
                               std::u16string* moduleUuid, std::u16string* method,
                               std::u16string* canonical, std::u16string* error) {
    std::u16string target = v8::base::trim(value);
    if (target.empty()) {
        setError(error, u"Не указан метод регламентного задания");
        return false;
    }
    const auto strip = [&](std::u16string_view prefix) {
        if (target.size() >= prefix.size() &&
            v8::base::equalsIgnoreCase(std::u16string_view(target).substr(0, prefix.size()),
                                       prefix)) {
            target = v8::base::trim(std::u16string_view(target).substr(prefix.size()));
            return true;
        }
        return false;
    };
    if (!strip(u"CommonModule.")) {
        (void)strip(u"ОбщийМодуль.");
    }
    const std::size_t dot = target.find(u'.');
    if (dot == std::u16string::npos) {
        setError(error, u"Метод задания должен иметь вид CommonModule.<модуль>.<метод>");
        return false;
    }
    const std::u16string moduleName =
        v8::base::trim(std::u16string_view(target).substr(0, dot));
    const std::u16string methodName =
        v8::base::trim(std::u16string_view(target).substr(dot + 1));
    if (moduleName.empty() || methodName.empty()) {
        setError(error, u"Метод задания должен иметь вид CommonModule.<модуль>.<метод>");
        return false;
    }
    const FileRow* moduleRow = findCommonModuleFile(rows, moduleName, error);
    if (moduleRow == nullptr) {
        return false;
    }
    const std::optional<std::u16string> moduleText = decodePayload(moduleRow->stored, error);
    if (!moduleText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> actualName = commonModuleName(*moduleText);
    if (!actualName.has_value()) {
        setError(error, u"Не удалось прочитать имя общего модуля «" + moduleName + u"»");
        return false;
    }
    *moduleUuid = moduleRow->name;
    *method = methodName;
    *canonical = u"CommonModule." + *actualName + u"." + methodName;
    return true;
}

/// Добавляет или обновляет записи `versions` для файлов задания: описатель и
/// расписание платформа версионирует по отдельности.
std::optional<std::u16string> touchScheduledJobVersions(
    std::u16string_view versionsText, const std::vector<std::u16string>& names, bool remove,
    std::u16string* error) {
    VersionsFile versions;
    if (!readVersions(versionsText, versions, error)) {
        return std::nullopt;
    }
    for (const std::u16string& name : names) {
        auto entry = std::find_if(versions.files.begin(), versions.files.end(),
                                  [&](const auto& item) {
                                      return v8::base::equalsIgnoreCase(item.first, name);
                                  });
        if (remove) {
            if (entry != versions.files.end()) {
                versions.files.erase(entry);
            }
            continue;
        }
        const std::u16string version = v8::base::Guid::generate().toString();
        if (entry != versions.files.end()) {
            entry->second = version;
        } else {
            versions.files.emplace_back(name, version);
        }
    }
    std::sort(versions.files.begin(), versions.files.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    versions.configurationVersion = v8::base::Guid::generate().toString();
    return writeVersions(versions);
}

bool resolveScheduledJobModuleName(const std::vector<FileRow>& rows,
                                   std::u16string_view moduleUuid, std::u16string* moduleName) {
    const FileRow* moduleRow = findFile(rows, moduleUuid);
    if (moduleRow == nullptr) {
        return false;
    }
    const std::optional<std::u16string> moduleText = decodePayload(moduleRow->stored, nullptr);
    if (!moduleText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> name = commonModuleName(*moduleText);
    if (!name.has_value()) {
        return false;
    }
    *moduleName = *name;
    return true;
}

/// Читает расписание задания из `<uuid>.0`; отсутствие файла — расписание по
/// умолчанию (платформа его не пишет, пока расписание не меняли).
bool readScheduledJobScheduleRow(const std::vector<FileRow>& rows,
                                 std::u16string_view uuid, ScheduledJobSchedule* schedule,
                                 bool* present, std::u16string* error) {
    *present = false;
    *schedule = defaultScheduledJobSchedule();
    const FileRow* row = findFile(rows, std::u16string(uuid) + u".0");
    if (row == nullptr) {
        return true;
    }
    const std::optional<std::u16string> text = decodePayload(row->stored, error);
    if (!text.has_value()) {
        return false;
    }
    if (!parseScheduledJobScheduleText(*text, schedule, error)) {
        return false;
    }
    *present = true;
    return true;
}

std::u16string scheduledJobMethod(const std::vector<FileRow>& rows,
                                  const ParsedScheduledJob& parsed) {
    if (parsed.moduleUuid.empty() ||
        parsed.moduleUuid == u"00000000-0000-0000-0000-000000000000") {
        return parsed.methodName;
    }
    std::u16string moduleName;
    if (resolveScheduledJobModuleName(rows, parsed.moduleUuid, &moduleName)) {
        return u"CommonModule." + moduleName + u"." + parsed.methodName;
    }
    return u"#" + parsed.moduleUuid + u"." + parsed.methodName;
}

void fillScheduledJobInfo(const std::vector<FileRow>& rows, const ParsedScheduledJob& parsed,
                          const ScheduledJobSchedule& schedule, ScheduledJobInfo* info) {
    info->uuid = parsed.info.uuid;
    info->name = parsed.info.name;
    info->synonym = parsed.info.synonym;
    info->comment = parsed.info.comment;
    info->key = parsed.info.key;
    info->description = parsed.info.description;
    info->use = parsed.info.use;
    info->predefined = parsed.info.predefined;
    info->restartCountOnFailure = parsed.info.restartCountOnFailure;
    info->restartIntervalOnFailure = parsed.info.restartIntervalOnFailure;
    info->method = scheduledJobMethod(rows, parsed);
    info->schedule = schedule;
}

} // namespace

ScheduledJobSchedule defaultScheduledJobSchedule() {
    ScheduledJobSchedule schedule;
    schedule.weekDays = {1, 2, 3, 4, 5, 6, 7};
    schedule.months = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    schedule.weeksPeriod = 1;
    schedule.repeatPeriodInDay = 1800;
    return schedule;
}

std::u16string scheduledJobScheduleText(const ScheduledJobSchedule& schedule) {
    std::u16string text;
    const auto append = [&text](const std::u16string& part) {
        if (!text.empty()) {
            text += u", ";
        }
        text += part;
    };
    if (!schedule.beginDate.empty()) {
        append(u"с " + schedule.beginDate);
    }
    if (!schedule.endDate.empty()) {
        append(u"по " + schedule.endDate);
    }
    if (!schedule.beginTime.empty() || !schedule.endTime.empty()) {
        std::u16string window = u"с " + (schedule.beginTime.empty() ? u"00:00:00"
                                                                    : schedule.beginTime);
        window += u" по " + (schedule.endTime.empty() ? u"00:00:00" : schedule.endTime);
        append(window);
    }
    if (schedule.dayInMonth > 0) {
        append(u"день " + v8::base::fromUtf8(std::to_string(schedule.dayInMonth)));
    }
    if (schedule.weekDayInMonth > 0) {
        append(u"неделя " + v8::base::fromUtf8(std::to_string(schedule.weekDayInMonth)));
    }
    const bool dayRestricted = schedule.dayInMonth > 0 || schedule.weekDayInMonth > 0;
    if (!dayRestricted && allDaysOfWeek(schedule.weekDays)) {
        if (schedule.repeatPeriodInDay == 0) {
            append(u"ежедневно");
        }
    } else if (!allDaysOfWeek(schedule.weekDays) && !schedule.weekDays.empty()) {
        append(u"дни " + joinInts(schedule.weekDays));
    }
    if (!schedule.months.empty() && !allMonths(schedule.months)) {
        append(u"месяцы " + joinInts(schedule.months));
    }
    if (schedule.repeatPeriodInDay > 0) {
        append(u"повтор " + v8::base::fromUtf8(std::to_string(schedule.repeatPeriodInDay)) +
               u" с");
    }
    if (schedule.repeatPause > 0) {
        append(u"пауза " + v8::base::fromUtf8(std::to_string(schedule.repeatPause)) + u" с");
    }
    if (schedule.weeksPeriod > 1) {
        append(u"каждые " + v8::base::fromUtf8(std::to_string(schedule.weeksPeriod)) +
               u" нед.");
    }
    if (schedule.daysRepeatPeriod > 1) {
        append(u"каждые " + v8::base::fromUtf8(std::to_string(schedule.daysRepeatPeriod)) +
               u" дн.");
    }
    if (text.empty()) {
        return u"по умолчанию";
    }
    return text;
}

bool addScheduledJob(v8::storage::DatabaseEditor& editor, const ScheduledJobDraft& draft,
                     ScheduledJobResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, nullptr)) {
        setError(error, u"Недопустимое имя регламентного задания: «" + name +
                            u"» (разрешены буквы, цифры и _, первым символом не цифра)");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> existing =
        classListUuids(configText, kScheduledJobsClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    if (scheduledJobNameTaken(rows, existing, name, {})) {
        setError(error, u"Регламентное задание «" + name + u"» уже есть в конфигурации");
        return false;
    }
    std::u16string moduleUuid;
    std::u16string methodName;
    std::u16string method;
    if (!resolveScheduledJobMethod(rows, draft.method, &moduleUuid, &methodName, &method,
                                   error)) {
        return false;
    }
    const ScheduledJobSchedule schedule = draft.schedule;
    std::u16string scheduleText;
    if (!buildScheduledJobScheduleText(schedule, &scheduleText, error)) {
        return false;
    }
    ScheduledJobInfo info;
    info.uuid = v8::base::Guid::generate().toString();
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    info.key = draft.key;
    info.description = draft.description;
    info.use = draft.use;
    info.predefined = draft.predefined;
    info.restartCountOnFailure = draft.restartCountOnFailure;
    info.restartIntervalOnFailure = draft.restartIntervalOnFailure;
    info.method = method;
    info.schedule = schedule;
    const std::u16string descriptor = buildScheduledJobText(info, moduleUuid, methodName);
    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, kScheduledJobsClass, info.uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText =
        decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions = touchScheduledJobVersions(
        *versionsText, {info.uuid, info.uuid + u".0"}, false, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, info.uuid, u"0",
                       numberText(descriptorPayload.size()), u"0",
                       v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    const std::vector<std::uint8_t> schedulePayload = encodePayload(scheduleText);
    if (!appendFileRow(editor, kConfigTable, info.uuid + u".0", u"0",
                       numberText(schedulePayload.size()), u"0",
                       v8::storage::deflateStored(schedulePayload), error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = info.uuid;
        result->name = info.name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool readScheduledJob(const std::filesystem::path& databasePath, std::u16string_view name,
                      ScheduledJobInfo* info, std::u16string* error) {
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (findScheduledJobFile(rows, name, &row, &text, &spans, error) == nullptr) {
        return false;
    }
    (void)row;
    ParsedScheduledJob parsed;
    if (!parseScheduledJobText(text, &parsed, error)) {
        return false;
    }
    ScheduledJobSchedule schedule;
    bool schedulePresent = false;
    if (!readScheduledJobScheduleRow(rows, parsed.info.uuid, &schedule, &schedulePresent,
                                     error)) {
        return false;
    }
    (void)schedulePresent;
    fillScheduledJobInfo(rows, parsed, schedule, info);
    return true;
}

bool listScheduledJobs(const std::filesystem::path& databasePath,
                       std::vector<ScheduledJobInfo>* jobs, std::u16string* error) {
    jobs->clear();
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kScheduledJobsClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, error);
        if (!text.has_value()) {
            return false;
        }
        ParsedScheduledJob parsed;
        if (!parseScheduledJobText(*text, &parsed, error)) {
            return false;
        }
        ScheduledJobSchedule schedule;
        bool schedulePresent = false;
        if (!readScheduledJobScheduleRow(rows, parsed.info.uuid, &schedule, &schedulePresent,
                                         error)) {
            return false;
        }
        (void)schedulePresent;
        ScheduledJobInfo info;
        fillScheduledJobInfo(rows, parsed, schedule, &info);
        jobs->push_back(std::move(info));
    }
    return true;
}

bool updateScheduledJob(v8::storage::DatabaseEditor& editor,
                        const ScheduledJobUpdate& update, ScheduledJobResult* result,
                        std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (findScheduledJobFile(rows, update.name, &row, &text, &spans, error) == nullptr) {
        return false;
    }
    ParsedScheduledJob existing;
    if (!parseScheduledJobText(text, &existing, error)) {
        return false;
    }
    ScheduledJobSchedule schedule;
    bool schedulePresent = false;
    if (!readScheduledJobScheduleRow(rows, existing.info.uuid, &schedule, &schedulePresent,
                                     error)) {
        return false;
    }
    const FileRow* scheduleRow = findFile(rows, existing.info.uuid + u".0");
    const bool writeSchedule = update.updateSchedule || schedulePresent;
    ScheduledJobInfo next = existing.info;
    next.schedule = schedule;
    if (!update.newName.empty()) {
        next.name = v8::base::trim(update.newName);
        if (!isValidCatalogName(next.name, nullptr)) {
            setError(error, u"Недопустимое имя регламентного задания: «" + next.name +
                                u"» (разрешены буквы, цифры и _, первым символом не цифра)");
            return false;
        }
        if (!v8::base::equalsIgnoreCase(next.name, existing.info.name)) {
            std::u16string listError;
            const std::vector<std::u16string> uuids =
                classListUuids(configText, kScheduledJobsClass, &listError);
            if (!listError.empty()) {
                setError(error, listError);
                return false;
            }
            if (scheduledJobNameTaken(rows, uuids, next.name, existing.info.uuid)) {
                setError(error, u"Регламентное задание «" + next.name +
                                    u"» уже есть в конфигурации");
                return false;
            }
        }
    }
    if (update.updateSynonym) {
        next.synonym = update.synonym;
    }
    if (update.updateComment) {
        next.comment = update.comment;
    }
    if (update.updateKey) {
        next.key = update.key;
    }
    if (update.updateDescription) {
        next.description = update.description;
    }
    if (update.updateUse) {
        next.use = update.use;
    }
    if (update.updatePredefined) {
        next.predefined = update.predefined;
    }
    if (update.updateRestart) {
        next.restartCountOnFailure = update.restartCountOnFailure;
        next.restartIntervalOnFailure = update.restartIntervalOnFailure;
    }
    std::u16string moduleUuid = existing.moduleUuid;
    std::u16string methodName = existing.methodName;
    if (update.updateMethod) {
        std::u16string canonical;
        if (!resolveScheduledJobMethod(rows, update.method, &moduleUuid, &methodName, &canonical,
                                       error)) {
            return false;
        }
        next.method = canonical;
    }
    if (update.updateSchedule) {
        schedule = update.schedule;
    }
    std::u16string scheduleText;
    if (!buildScheduledJobScheduleText(schedule, &scheduleText, error)) {
        return false;
    }
    next.uuid = existing.info.uuid;
    const std::u16string descriptor = buildScheduledJobText(next, moduleUuid, methodName);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText =
        decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    std::vector<std::u16string> versionNames{next.uuid};
    if (writeSchedule) {
        versionNames.push_back(next.uuid + u".0");
    }
    const std::optional<std::u16string> updatedVersions =
        touchScheduledJobVersions(*versionsText, versionNames, false, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!replaceFileRow(editor, kConfigTable, *row,
                        v8::storage::deflateStored(descriptorPayload), descriptorPayload.size(),
                        error)) {
        return false;
    }
    if (writeSchedule) {
        const std::vector<std::uint8_t> schedulePayload = encodePayload(scheduleText);
        if (scheduleRow != nullptr) {
            if (!replaceFileRow(editor, kConfigTable, *scheduleRow,
                                v8::storage::deflateStored(schedulePayload),
                                schedulePayload.size(), error)) {
                return false;
            }
        } else if (!appendFileRow(editor, kConfigTable, next.uuid + u".0", u"0",
                                  numberText(schedulePayload.size()), u"0",
                                  v8::storage::deflateStored(schedulePayload), error)) {
            return false;
        }
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = next.uuid;
        result->name = next.name;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeScheduledJob(v8::storage::DatabaseEditor& editor, std::u16string_view name,
                        std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    (void)configRow;
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (findScheduledJobFile(rows, name, &row, &text, &spans, error) == nullptr) {
        return false;
    }
    ParsedScheduledJob parsed;
    if (!parseScheduledJobText(text, &parsed, error)) {
        return false;
    }
    const std::u16string uuid = parsed.info.uuid;
    const FileRow* scheduleRow = findFile(rows, uuid + u".0");
    if (!editor.deleteRecord(kConfigTable, row->record, error)) {
        return false;
    }
    if (scheduleRow != nullptr && !editor.deleteRecord(kConfigTable, scheduleRow->record, error)) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(configText, kScheduledJobsClass, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText =
        decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions = touchScheduledJobVersions(
        *versionsText, {uuid, uuid + u".0"}, true, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    return true;
}

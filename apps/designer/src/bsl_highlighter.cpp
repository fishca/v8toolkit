#include "bsl_highlighter.h"

#include "formui/form_theme.h"

#include <QColor>
#include <QFont>
#include <QSet>
#include <QStringList>
#include <QTextDocument>

namespace {

QTextCharFormat makeFormat(const QString& color, bool bold = false, bool italic = false) {
    QTextCharFormat format;
    format.setForeground(QColor(color));
    if (bold) {
        format.setFontWeight(QFont::Bold);
    }
    if (italic) {
        format.setFontItalic(true);
    }
    return format;
}

QSet<BslHighlighter*>& registry() {
    static QSet<BslHighlighter*> highlighters;
    return highlighters;
}

} // namespace

BslHighlighter::BslHighlighter(QTextDocument* document) : QSyntaxHighlighter(document) {
    registry().insert(this);
    buildFormats();
}

BslHighlighter::~BslHighlighter() {
    registry().remove(this);
}

void BslHighlighter::updatePaletteForAll() {
    for (BslHighlighter* highlighter : registry()) {
        highlighter->buildFormats();
        highlighter->rehighlight();
    }
}

void BslHighlighter::buildFormats() {
    rules_.clear();
    const bool dark = v8::formui::appearance() == v8::formui::Appearance::Dark;
    const QStringList keywords = {
        "Если",
        "Тогда",
        "ИначеЕсли",
        "Иначе",
        "КонецЕсли",
        "Пока",
        "Цикл",
        "КонецЦикла",
        "Для",
        "Каждого",
        "Из",
        "По",
        "Шаг",
        "Процедура",
        "КонецПроцедуры",
        "Функция",
        "КонецФункции",
        "Возврат",
        "Прервать",
        "Продолжить",
        "Перем",
        "Экспорт",
        "Знач",
        "И",
        "Или",
        "Не",
        "Истина",
        "Ложь",
        "Неопределено",
        "Null",
        "Новый",
        "Попытка",
        "Исключение",
        "КонецПопытки",
        "ВызватьИсключение",
        "If",
        "Then",
        "ElseIf",
        "Else",
        "EndIf",
        "While",
        "Do",
        "EndDo",
        "For",
        "Each",
        "In",
        "To",
        "Step",
        "Procedure",
        "EndProcedure",
        "Function",
        "EndFunction",
        "Return",
        "Break",
        "Continue",
        "Var",
        "Export",
        "Val",
        "And",
        "Or",
        "Not",
        "True",
        "False",
        "Undefined",
        "New",
    };

    const QString keywordPattern = QStringLiteral("\\b(?:%1)\\b").arg(keywords.join('|'));
    rules_.push_back(
        Rule{QRegularExpression(keywordPattern, QRegularExpression::CaseInsensitiveOption |
                                                    QRegularExpression::UseUnicodePropertiesOption),
             makeFormat(dark ? QStringLiteral("#82B1FF") : QStringLiteral("#1f4e79"), true)});

    rules_.push_back(Rule{QRegularExpression(QStringLiteral("\\b\\d+(?:\\.\\d+)?\\b")),
                          makeFormat(dark ? QStringLiteral("#B5E8A0")
                                          : QStringLiteral("#098658"))});
    rules_.push_back(Rule{QRegularExpression(QStringLiteral("'\\d{8}(?:\\d{6})?'")),
                          makeFormat(dark ? QStringLiteral("#D9A7F5")
                                          : QStringLiteral("#7a3e9d"))});

    stringPattern_ = QRegularExpression(QStringLiteral("\"(?:[^\"]|\"\")*\""));
    commentPattern_ = QRegularExpression(QStringLiteral("//[^\n]*"));
    stringFormat_ =
        makeFormat(dark ? QStringLiteral("#F2A3A3") : QStringLiteral("#a31515"));
    commentFormat_ =
        makeFormat(dark ? QStringLiteral("#7FBF8F") : QStringLiteral("#008000"), false, true);
}

void BslHighlighter::highlightBlock(const QString& text) {
    for (const Rule& rule : rules_) {
        auto matches = rule.pattern.globalMatch(text);
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            setFormat(static_cast<int>(match.capturedStart()),
                      static_cast<int>(match.capturedLength()), rule.format);
        }
    }

    auto strings = stringPattern_.globalMatch(text);
    while (strings.hasNext()) {
        const QRegularExpressionMatch match = strings.next();
        setFormat(static_cast<int>(match.capturedStart()), static_cast<int>(match.capturedLength()),
                  stringFormat_);
    }

    auto comments = commentPattern_.globalMatch(text);
    while (comments.hasNext()) {
        const QRegularExpressionMatch match = comments.next();
        setFormat(static_cast<int>(match.capturedStart()), static_cast<int>(match.capturedLength()),
                  commentFormat_);
    }
}

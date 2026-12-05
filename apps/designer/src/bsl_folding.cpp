#include "bsl_folding.h"

#include <QStringList>

namespace v8::bsl {
namespace {

struct LineCode {
    QString code;
    bool commentOnly = false;
};

LineCode stripLine(const QString& line) {
    LineCode result;
    result.code.reserve(line.size());
    bool inString = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (inString) {
            // В BSL кавычка внутри строки удваивается.
            if (ch == QLatin1Char('"')) {
                if (i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) {
                    ++i;
                    result.code += QLatin1Char(' ');
                    result.code += QLatin1Char(' ');
                    continue;
                }
                inString = false;
            }
            result.code += QLatin1Char(' ');
            continue;
        }
        if (ch == QLatin1Char('"')) {
            inString = true;
            result.code += QLatin1Char(' ');
            continue;
        }
        if (ch == QLatin1Char('/') && i + 1 < line.size() &&
            line.at(i + 1) == QLatin1Char('/')) {
            const QString prefix = result.code.trimmed();
            result.commentOnly = prefix.isEmpty();
            break;
        }
        result.code += ch;
    }
    if (inString) {
        // Незакрытая строка не должна «съедать» весь остаток модуля: для
        // сворачивания достаточно того, что уже разобрано.
    }
    return result;
}

bool startsWithWord(const QString& text, const QString& word) {
    if (!text.startsWith(word)) {
        return false;
    }
    if (text.size() == word.size()) {
        return true;
    }
    const QChar next = text.at(word.size());
    return !next.isLetterOrNumber() && next != QLatin1Char('_');
}

struct Frame {
    int startLine = 0;
    FoldKind kind = FoldKind::Region;
    QString title;
};

void closeFrame(QVector<Frame>* stack, FoldKind kind, int endLine,
                QVector<FoldRegion>* regions) {
    for (int i = stack->size() - 1; i >= 0; --i) {
        if ((*stack)[i].kind != kind) {
            continue;
        }
        const Frame frame = (*stack)[i];
        if (endLine > frame.startLine) {
            regions->push_back(FoldRegion{frame.startLine, endLine, frame.kind, frame.title});
        }
        stack->remove(i);
        return;
    }
}

} // namespace

QVector<FoldRegion> foldRegions(const QString& text) {
    QVector<FoldRegion> regions;
    QVector<Frame> stack;
    const QStringList lines = text.split(QLatin1Char('\n'));
    int commentStart = -1;
    int commentEnd = -1;
    QString commentTitle;

    const auto flushComment = [&]() {
        if (commentStart >= 0 && commentEnd > commentStart) {
            regions.push_back(
                FoldRegion{commentStart, commentEnd, FoldKind::Comment, commentTitle});
        }
        commentStart = -1;
        commentEnd = -1;
        commentTitle.clear();
    };

    for (int lineNumber = 0; lineNumber < lines.size(); ++lineNumber) {
        const LineCode line = stripLine(lines.at(lineNumber));
        const QString trimmed = line.code.trimmed();
        if (line.commentOnly) {
            if (commentStart < 0) {
                commentStart = lineNumber;
                commentTitle = lines.at(lineNumber).trimmed();
            }
            commentEnd = lineNumber;
            continue;
        }
        flushComment();
        if (trimmed.isEmpty()) {
            continue;
        }

        const QString lower = trimmed.toCaseFolded();
        if (startsWithWord(lower, QStringLiteral("#область"))) {
            stack.push_back(Frame{lineNumber, FoldKind::Region, trimmed});
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("#конецобласти"))) {
            closeFrame(&stack, FoldKind::Region, lineNumber, &regions);
            continue;
        }

        QString declaration = lower;
        if (startsWithWord(declaration, QStringLiteral("асинх"))) {
            declaration = declaration.mid(5).trimmed();
        }
        if (startsWithWord(declaration, QStringLiteral("процедура"))) {
            stack.push_back(Frame{lineNumber, FoldKind::Procedure, trimmed});
            continue;
        }
        if (startsWithWord(declaration, QStringLiteral("функция"))) {
            stack.push_back(Frame{lineNumber, FoldKind::Function, trimmed});
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("конецпроцедуры"))) {
            closeFrame(&stack, FoldKind::Procedure, lineNumber, &regions);
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("конецфункции"))) {
            closeFrame(&stack, FoldKind::Function, lineNumber, &regions);
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("если"))) {
            stack.push_back(Frame{lineNumber, FoldKind::Condition, trimmed});
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("конецесли"))) {
            closeFrame(&stack, FoldKind::Condition, lineNumber, &regions);
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("для")) ||
            startsWithWord(lower, QStringLiteral("пока"))) {
            stack.push_back(Frame{lineNumber, FoldKind::Loop, trimmed});
            continue;
        }
        if (startsWithWord(lower, QStringLiteral("конеццикла"))) {
            closeFrame(&stack, FoldKind::Loop, lineNumber, &regions);
            continue;
        }
    }
    flushComment();

    // Незакрытые блоки всё равно полезно свернуть до конца модуля: так
    // редактор не теряет возможность работать с недописанным кодом.
    const int lastLine = lines.isEmpty() ? 0 : lines.size() - 1;
    for (const Frame& frame : stack) {
        if (lastLine > frame.startLine) {
            regions.push_back(
                FoldRegion{frame.startLine, lastLine, frame.kind, frame.title});
        }
    }
    return regions;
}

} // namespace v8::bsl

#pragma once

#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QVector>

class BslHighlighter : public QSyntaxHighlighter {
public:
    explicit BslHighlighter(QTextDocument* document);
    ~BslHighlighter() override;

    /// Пересобирает цвета всех живых подсветок под текущую светлую/тёмную
    /// тему.  Документы редакторов не пересоздаются, поэтому подсветка
    /// должна уметь обновиться на месте.
    static void updatePaletteForAll();

protected:
    void highlightBlock(const QString& text) override;

private:
    void buildFormats();

    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };

    QVector<Rule> rules_;
    QRegularExpression stringPattern_;
    QRegularExpression commentPattern_;
    QTextCharFormat stringFormat_;
    QTextCharFormat commentFormat_;
};

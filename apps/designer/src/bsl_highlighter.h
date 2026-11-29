#pragma once

#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QVector>

class BslHighlighter : public QSyntaxHighlighter {
public:
    explicit BslHighlighter(QTextDocument* document);

protected:
    void highlightBlock(const QString& text) override;

private:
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

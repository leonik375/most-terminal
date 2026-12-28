#pragma once

#include <QObject>
#include <QList>
#include <QRegularExpression>
#include "Connection.h"

// ---------------------------------------------------------------------------
// ExpectEngine
//
// Receives terminal output via feedData(), checks it against a list of
// ExpectRules, and emits sendInput() when a rule matches.
//
// Lives on the GUI thread — no separate thread needed because QTermWidget
// emits receivedData() on the GUI thread already.  The optional delayMs is
// handled with a single-shot QTimer per match so it never blocks the event loop.
// ---------------------------------------------------------------------------

class ExpectEngine : public QObject
{
    Q_OBJECT
public:
    explicit ExpectEngine(QObject *parent = nullptr);

    void setRules(const QList<ExpectRule> &rules);
    void reset();   // clear buffer and compiled regexes

public slots:
    // Connect QTermWidget::receivedData(const QString&) to this slot.
    void feedData(const QString &data);

signals:
    // Emit the text that should be sent back to the terminal.
    void sendInput(const QString &text);

private:
    struct CompiledRule {
        ExpectRule        rule;
        QRegularExpression re;   // only valid when rule.isRegex == true
    };

    void tryMatch();

    QList<CompiledRule> m_rules;
    QString             m_buffer;

    // How many bytes to keep in the buffer (avoids unbounded growth)
    static constexpr int MAX_BUFFER = 8192;
};

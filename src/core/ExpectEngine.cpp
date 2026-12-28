#include "ExpectEngine.h"

#include <QTimer>
#include <QRegularExpressionMatch>

// Strip ANSI/VT escape sequences so patterns match plain text.
static QString stripAnsi(const QString &s)
{
    static const QRegularExpression ansiEsc(
        R"(\x1B(?:[@-Z\\-_]|\[[0-?]*[ -/]*[@-~]))"
    );
    QString out = s;
    out.remove(ansiEsc);
    return out;
}

ExpectEngine::ExpectEngine(QObject *parent) : QObject(parent) {}

void ExpectEngine::setRules(const QList<ExpectRule> &rules)
{
    m_rules.clear();
    for (const ExpectRule &r : rules) {
        if (!r.enabled) continue;
        CompiledRule cr;
        cr.rule = r;
        if (r.isRegex)
            cr.re = QRegularExpression(r.pattern, QRegularExpression::MultilineOption);
        m_rules.append(cr);
    }
}

void ExpectEngine::reset()
{
    m_buffer.clear();
}

void ExpectEngine::feedData(const QString &data)
{
    m_buffer += stripAnsi(data);

    // Keep buffer bounded
    if (m_buffer.size() > MAX_BUFFER)
        m_buffer = m_buffer.right(MAX_BUFFER);

    tryMatch();
}

void ExpectEngine::tryMatch()
{
    for (const CompiledRule &cr : m_rules) {
        bool matched = false;

        if (cr.rule.isRegex) {
            matched = cr.re.isValid() && m_buffer.contains(cr.re);
        } else {
            matched = m_buffer.contains(cr.rule.pattern, Qt::CaseSensitive);
        }

        if (matched) {
            // Clear buffer immediately so the same rule doesn't fire again
            // before the response is sent.
            m_buffer.clear();

            const QString response = cr.rule.response + "\n";
            const int delay        = cr.rule.delayMs;
            const bool oneShot     = cr.rule.oneShot;

            // Remove one-shot rules before emitting (iterator stays valid
            // because we return immediately after).
            if (oneShot) {
                int idx = static_cast<int>(&cr - m_rules.constData());
                m_rules.removeAt(idx);
            }

            if (delay <= 0) {
                emit sendInput(response);
            } else {
                QTimer::singleShot(delay, this, [this, response]() {
                    emit sendInput(response);
                });
            }
            return; // one rule fires per data chunk
        }
    }
}

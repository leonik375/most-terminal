#pragma once

#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>

// Keep secrets masked when a field is first shown or its page is reopened.
class PasswordField final : public QWidget
{
public:
    explicit PasswordField(QWidget *parent = nullptr) : QWidget(parent)
    {
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->addWidget(m_edit);
        row->addWidget(m_toggle);
        setFocusProxy(m_edit);
        m_edit->setEchoMode(QLineEdit::Password);
        m_toggle->setCheckable(true);
        m_toggle->setAutoDefault(false);
        connect(m_toggle, &QPushButton::toggled, this, [this](bool visible) {
            m_edit->setEchoMode(visible ? QLineEdit::Normal : QLineEdit::Password);
            m_toggle->setText(visible ? tr("Hide password") : tr("Show password"));
        });
        // QLineEdit accepts the line ending copied with a line of text. Only
        // normalize user edits, never credentials loaded from a profile.
        connect(m_edit, &QLineEdit::textEdited, this, [this](QString value) {
            if (!value.endsWith('\n') && !value.endsWith('\r')) return;
            value.chop(value.endsWith("\r\n") ? 2 : 1);
            if (!value.contains('\n') && !value.contains('\r'))
                m_edit->setText(value);
        });
    }

    QString text() const { return m_edit->text(); }
    void setText(const QString &value) { m_edit->setText(value); }

protected:
    void hideEvent(QHideEvent *event) override
    {
        m_toggle->setChecked(false);
        QWidget::hideEvent(event);
    }

private:
    QLineEdit *m_edit = new QLineEdit;
    QPushButton *m_toggle = new QPushButton(tr("Show password"));
};

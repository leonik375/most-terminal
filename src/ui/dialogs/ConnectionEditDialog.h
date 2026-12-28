#pragma once

#include <QDialog>
#include "core/Connection.h"

class ConnectionManager;
class DesktopBridge;
class McpApprovalTab;
class QLineEdit;
class PasswordField;
class QSpinBox;
class QComboBox;
class QCheckBox;
class QTextEdit;
class QTabWidget;
class QStackedWidget;
class QButtonGroup;
class QRadioButton;
class QDialogButtonBox;
class BaseMethod;

// ---------------------------------------------------------------------------
// ConnectionEditDialog — add / edit a connection
//
// Tabs:
//   General   — name, host, port, user, password, key
//   Method    — protocol-specific widget from BaseMethod::optionsWidget()
//   Expect    — automation rules
//   Pre/Post  — local commands run before/after connecting
//   Variables — per-connection key/value store
//   Terminal  — appearance (font, colours, scrollback)
//   Notes     — free-form text
// ---------------------------------------------------------------------------

class ConnectionEditDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ConnectionEditDialog(const Connection &conn,
                                  ConnectionManager *manager,
                                  QWidget *parent = nullptr);

#ifdef Q_OS_LINUX
    void setupMcpAccess(DesktopBridge *bridge);
#endif
    void saveMcpSettings() const;
    Connection connection() const { return m_conn; }

private slots:
    void onMethodChanged(int index);
    void onAccepted();

private:
    McpApprovalTab *m_mcp = nullptr;
    QWidget *makeGeneralTab();
    QWidget *makeTerminalTab();
    QWidget *makeNotesTab();

    void populate();
    void collect();
    void uploadPrivateKey();
    void reject() override;

    Connection         m_conn;
    ConnectionManager *m_manager = nullptr;
    QTabWidget        *m_tabs    = nullptr;
    QDialogButtonBox  *m_buttons = nullptr;

    // General tab widgets
    QLineEdit    *m_name       = nullptr;
    QComboBox    *m_group      = nullptr;
    QComboBox    *m_method     = nullptr;
    QLineEdit    *m_host       = nullptr;
    QSpinBox     *m_port       = nullptr;
    QLineEdit    *m_username   = nullptr;

    // Auth section
    QRadioButton  *m_rbPassword = nullptr;
    QRadioButton  *m_rbKey      = nullptr;
    QRadioButton  *m_rbAgent    = nullptr;
    QStackedWidget *m_authStack = nullptr;
    QCheckBox *m_tryDefaultKeys = nullptr;
    PasswordField *m_password  = nullptr;
    QString         m_passwordProviderId;
    QLineEdit      *m_passwordReference = nullptr;
    QLineEdit      *m_keyPath   = nullptr;
    QRadioButton   *m_useExternalKey = nullptr;
    QString         m_keyProviderId;
    QString         m_savedKeyReference;
    QString         m_originalKeyPath;
    bool            m_keyFileChanged = false;

    // Method options tab
    QStackedWidget *m_methodStack = nullptr;

    // Terminal tab
    QLineEdit *m_fontFamily   = nullptr;
    QSpinBox  *m_fontSize     = nullptr;
    QComboBox *m_colorScheme  = nullptr;
    QCheckBox *m_unlimitedSb  = nullptr;
    QSpinBox  *m_sbLines      = nullptr;

    // Notes
    QTextEdit *m_notes        = nullptr;
};

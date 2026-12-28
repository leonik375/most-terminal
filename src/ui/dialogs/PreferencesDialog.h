#pragma once

#include <QDialog>

class McpApprovalTab;
class ConnectionManager;
class DesktopBridge;
class QLineEdit;
class PasswordField;
class QComboBox;
class QSpinBox;
class QCheckBox;
class QTableWidget;
class QTabWidget;
class Database;

class PreferencesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PreferencesDialog(Database *db, QWidget *parent = nullptr);

#ifdef Q_OS_LINUX
    void setupMcpAccess(ConnectionManager *profiles, DesktopBridge *bridge, bool openTab);
#endif

private slots:
    void onAccepted();
    void onBrowseDb();
    void onAddVariable();
    void onDeleteVariable();

private:
    McpApprovalTab *m_mcp = nullptr;
    QWidget *makeGeneralTab();
    QWidget *makeTerminalTab();
    QWidget *makeNetworkTab();
    QWidget *makeDiagnosticsTab();
    QWidget *makeVariablesTab();
    QWidget *makeStubTab(const QString &text);

    void populate();
    void save();

    Database   *m_db = nullptr;
    QTabWidget *m_tabs = nullptr;

    // General
    QLineEdit *m_dbPath       = nullptr;
    QComboBox *m_tabPosition  = nullptr;
    QCheckBox *m_startMinimized = nullptr;

    QComboBox *m_logLevel = nullptr;

    // Terminal
    QComboBox *m_colorScheme  = nullptr;
    QLineEdit *m_fontFamily   = nullptr;
    QSpinBox  *m_fontSize     = nullptr;
    QCheckBox *m_unlimitedSb  = nullptr;
    QSpinBox  *m_sbLines      = nullptr;

    // Network
    QComboBox *m_proxyType    = nullptr;
    QLineEdit *m_proxyHost    = nullptr;
    QSpinBox  *m_proxyPort    = nullptr;
    QLineEdit *m_proxyUser    = nullptr;
    PasswordField *m_proxyPass    = nullptr;

    // Global Variables
    QTableWidget *m_varTable  = nullptr;
};

#pragma once

#include <QMainWindow>
#include "core/DiagnosticLog.h"

class ConnectionTree;
class TabManager;
class ConnectionManager;
class Database;
class ClusterManager;
class SessionManager;
class DesktopBridge;
struct SessionApproval;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr, const QString &logPath = DiagnosticLog::defaultPath());
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void openConnection(const QString &uuid);
    void onNewConnection();
    void onNewGroup();
    void onImportAsbru();
    void onPreferences();
    void onAbout();

private:
    void startConnection(const QString &uuid, const QUuid &retryId);
    void editConnection(const QString &uuid);
    void reviewRequest(const SessionApproval &request);
    void showPreferences(bool openMcp);
#ifdef Q_OS_LINUX
    DesktopBridge *m_bridge = nullptr;
#endif
    void setupMenuBar();
    void setupToolBar();
    void setupStatusBar();
    void restoreWindowState();
    void saveWindowState();

    DiagnosticLog m_log;
    Database          *m_db      = nullptr;
    ConnectionManager *m_manager = nullptr;
    SessionManager    *m_sessions = nullptr;
    ClusterManager    *m_cluster = nullptr;
    ConnectionTree    *m_tree    = nullptr;
    TabManager        *m_tabs    = nullptr;
};

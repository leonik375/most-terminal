#pragma once

#include <QWidget>

class QComboBox;
class QCheckBox;
struct Connection;
class QLabel;
class QTableWidget;
class QPushButton;
class ConnectionManager;
class DesktopBridge;

class McpApprovalTab final : public QWidget
{
public:
    explicit McpApprovalTab(const QString &profileId = {});
    void save() const;
#ifdef Q_OS_LINUX
    void addProfileAccess(const Connection &profile, DesktopBridge *bridge);
    void reviewProfile(const Connection &profile);
    void addAccess(ConnectionManager *profiles, DesktopBridge *bridge);
    bool applyAccess() const;
#endif

private:
#ifdef Q_OS_LINUX
    void populateAccess();
    QCheckBox *m_share = nullptr;
    QCheckBox *m_permanent = nullptr;
    QLabel *m_target = nullptr;
    QStringList m_identity;
    ConnectionManager *m_profiles = nullptr;
    DesktopBridge *m_bridge = nullptr;
    QTableWidget *m_access = nullptr;
    QLabel *m_empty = nullptr;
    QPushButton *m_clear = nullptr;
#endif
    void updateSummary();
    const QString m_id;
    QComboBox *m_connection;
    QComboBox *m_command;
    QLabel *m_summary;
};

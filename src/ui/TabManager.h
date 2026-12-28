#pragma once

#include <QTabWidget>
#include <QUuid>

class Session;
class SessionManager;

class TabManager : public QTabWidget
{
    Q_OBJECT
public:
    explicit TabManager(SessionManager *sessions, QWidget *parent = nullptr);
    void closeCurrentTab();
    Session *currentSession() const;

signals:
    void retryRequested(const QString &profileId, const QUuid &sessionId);

private:
    void attach(Session *session);
    void closeTab(int index);
    SessionManager *m_sessions;
};

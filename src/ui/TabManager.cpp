#include "TabManager.h"
#include "core/Session.h"
#include "core/SessionManager.h"

#include <QTabBar>
#include <QStyle>
#include <QToolButton>

TabManager::TabManager(SessionManager *sessions, QWidget *parent)
    : QTabWidget(parent), m_sessions(sessions)
{
    setTabsClosable(true);
    setMovable(true);
    setDocumentMode(true);
    connect(this, &QTabWidget::tabCloseRequested, this, &TabManager::closeTab);
    connect(sessions, &SessionManager::sessionAdded, this, &TabManager::attach);
    connect(sessions, &SessionManager::sessionRemoved, this, [this](Session *session) {
        removeTab(indexOf(session->terminalWidget()));
    });
    for (auto *session : sessions->sessions())
        attach(session);
}

void TabManager::attach(Session *session)
{
    auto *term = session->terminalWidget();
    auto tabTitle = [this, session] {
        auto title = session->title();
        if (m_sessions->isAgentControlled(session->id()))
            title = tr("[Agent] %1").arg(title);
        return title.replace('&', "&&");
    };
    auto updateStatus = [this, term, session, tabTitle](Session::State state) {
        const int index = indexOf(term);
        if (index < 0)
            return;
        using enum Session::State;
        QString label;
        switch (state) {
        case Created: label = tr("Created"); break;
        case Connecting: label = tr("Connecting"); break;
        case Authenticating: label = tr("Authenticating"); break;
        case Connected: label = tr("Connected"); break;
        case ProcessRunning: label = tr("External client running"); break;
        case Disconnected: label = tr("Disconnected"); break;
        case Failed: label = tr("Session failed"); break;
        case Closing: label = tr("Closing"); break;
        case Closed: label = tr("Closed"); break;
        }
        if (m_sessions->isAgentControlled(session->id()))
            label += tr("\nAgent control — %1").arg(m_sessions->controllerLabel(session->id()));
        setTabText(index, tabTitle());
        setTabToolTip(index, label + "\n" + session->id().toString(QUuid::WithoutBraces));
        if (state == Disconnected || state == Failed) {
            auto *bar = tabBar();
            bar->setTabTextColor(index, Qt::gray);
            const auto side = bar->style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, bar)
                == QTabBar::RightSide ? QTabBar::LeftSide : QTabBar::RightSide;
            if (bar->tabButton(index, side)) return;
            auto *retry = new QToolButton(bar);
            retry->setText(tr("Retry"));
            retry->setToolTip(tr("Reconnect using the latest saved settings"));
            retry->setAutoRaise(true);
            retry->adjustSize();
            connect(retry, &QToolButton::clicked, session, [this, session] {
                emit retryRequested(session->connection().uuid, session->id());
            });
            bar->setTabButton(index, side, retry);
        }
    };
    connect(session, &Session::stateChanged, this, updateStatus);
    connect(session, &Session::titleChanged, this, [session, updateStatus] {
        updateStatus(session->state());
    });
    connect(m_sessions, &SessionManager::controlChanged, term, [session, updateStatus](QUuid id) {
        if (id == session->id()) updateStatus(session->state());
    });
    setCurrentIndex(addTab(term, tabTitle()));
    updateStatus(session->state());
}

Session *TabManager::currentSession() const
{
    for (auto *session : m_sessions->sessions())
        if (session->terminalWidget() == currentWidget()) return session;
    return nullptr;
}

void TabManager::closeCurrentTab()
{
    closeTab(currentIndex());
}

void TabManager::closeTab(int index)
{
    auto *term = widget(index);
    if (!term)
        return;
    for (auto *session : m_sessions->sessions()) {
        if (session->terminalWidget() == term) {
            m_sessions->closeById(session->id());
            return;
        }
    }
}

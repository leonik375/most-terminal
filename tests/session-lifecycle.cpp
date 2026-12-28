#include "core/SessionManager.h"
#include "core/Session.h"
#include "core/DiagnosticLog.h"
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include "ui/TabManager.h"
#include "ui/TerminalWidget.h"

#include <QApplication>
#include <QTabBar>
#include <QEventLoop>
#include <QTimer>
#include <QKeyEvent>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    // Exercise the real backend without opening any remote connection.
    TerminalWidget local(Connection::makeNew());
    QEventLoop loop;
    bool exited = false;
    QObject::connect(&local, &TerminalWidget::finished, [&] {
        exited = true;
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
#ifdef Q_OS_WIN
    QString transcript;
    QObject::connect(&local, &TerminalWidget::receivedData, [&](const QString &text) {
        transcript += text;
    });
    if (!local.startProcess("cmd.exe", {"/d", "/q"}, {}))
        qFatal("Could not start ConPTY");
    local.sendText("set /a 2345+321\rexit\r");
#else
    local.startProcess("/bin/sh", {"-c", "exit 0"}, {});
#endif
    if (!exited)
        loop.exec();
    if (!exited)
        qFatal("Local process exit did not reach the terminal adapter");

#ifdef Q_OS_WIN
    if (!transcript.contains("2666"))
        qFatal("ConPTY did not return the result of the interactive command");
    std::unique_ptr<SessionOutput> detached;
    {
        TerminalWidget view(Connection::makeNew());
        detached = view.openOutput();
        QByteArray input;
        QObject::connect(&view, &TerminalWidget::input, [&](const QByteArray &bytes) {
            input += bytes;
        });
        QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
        QKeyEvent interrupt(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(view.focusProxy(), &up);
        QApplication::sendEvent(view.focusProxy(), &interrupt);
        if (input != "\033[A\003")
            qFatal("Windows terminal key encoding failed");
        view.resize(500, 300);
        view.show();
        app.processEvents();
        const auto initial = view.gridSize();
        view.resize(800, 600);
        app.processEvents();
        if (view.gridSize().width() <= initial.width() || view.gridSize().height() <= initial.height())
            qFatal("Windows terminal grid did not resize");
        detached->writeSome("\033]2;MOST fixture\007\033[41m    ");
        app.processEvents();
        if (view.title() != "MOST fixture")
            qFatal("Terminal title did not update");
        const auto color = view.grab().toImage().pixelColor(2, 2);
        if (color.red() <= color.green())
            qFatal("ANSI background did not render");
        QByteArray chunk(512 * 1024, 'x');
        const auto n = detached->writeSome(chunk);
        if (n <= 0 || n >= chunk.size() || detached->writeSome(chunk) != 0)
            qFatal("Terminal queue failed to apply backpressure");
    }
    if (detached->writeSome("late") != -1)
        qFatal("Output survived a closed terminal");
#endif

    // Check the renderer end of the SSH path with the actual PTY adapter.
    TerminalWidget display(Connection::makeNew());
    auto output = display.openOutput();
    QString rendered;
    QEventLoop renderLoop;
    QObject::connect(&display, &TerminalWidget::receivedData, &renderLoop, [&](const QString &text) {
        rendered += text;
        if (rendered.contains("fixture"))
            renderLoop.quit();
    });
    if (!output || output->writeSome("fixture") != 7)
        qFatal("Terminal output adapter rejected data");
    QTimer::singleShot(5000, &renderLoop, &QEventLoop::quit);
    if (!rendered.contains("fixture"))
        renderLoop.exec();
    if (!rendered.contains("fixture"))
        qFatal("PTY output did not reach terminal observers");

    QTemporaryDir logs;
    if (!logs.isValid())
        qFatal("Could not create log fixture");
    QFile records(logs.filePath("session.jsonl"));
    DiagnosticLog log(records.fileName(), DiagnosticLog::Level::Debug);
    SessionManager manager(nullptr, &log);
    TabManager tabs(&manager);
    auto profile = Connection::makeNew();
    profile.name = "Fixture";
    // Keep launch pending until the event loop runs. No network access.
    profile.preCommands.append(PrePostCommand{"exit 0"});
    manager.openSession(profile);
    manager.openSession(profile);
    if (manager.sessions().size() != 2 || tabs.count() != 2)
        qFatal("Opening the same profile twice must create independent sessions");

    QPointer<Session> first = manager.sessions().first();
    QPointer<Session> second = manager.sessions().last();
    using State = Session::State;
    if (first->id() == second->id() || manager.sessionById(first->id()) != first
        || first->lifecycle().owner().kind != SessionOwner::Kind::Human
        || first->state() != State::Connecting || first->isActive())
        qFatal("Session identity or startup state is incorrect");
    QPointer<QWidget> firstView = first->terminalWidget();
    tabs.tabBar()->moveTab(0, 1);
    tabs.setCurrentIndex(1);
    tabs.closeCurrentTab();
    if (first->state() != State::Closed || manager.sessionById(first->id()))
        qFatal("Closing during startup did not retire the session");
    manager.closeSession(first);
    if (manager.sessions() != QList<Session *>{second} || tabs.count() != 1
        || tabs.currentWidget() != second->terminalWidget())
        qFatal("Closing a reordered tab removed the wrong session");

    auto *terminal = qobject_cast<TerminalWidget *>(second->terminalWidget());
    if (!terminal)
        qFatal("Missing terminal adapter");
    int finishes = 0;
    QObject::connect(second, &Session::finished, [&] { ++finishes; });
    terminal->finished();
    terminal->finished();
    if (finishes != 1 || tabs.count() != 1 || second->isActive() || second->state() != State::Failed)
        qFatal("Finished sessions must retain scrollback and finish once");
    manager.closeSession(second);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (first || firstView || second || tabs.count() || !manager.sessions().isEmpty())
        qFatal("Closing sessions must release both sessions and their terminals");

    auto invalid = Connection::makeNew();
    invalid.port = 0;
    invalid.password = "sensitive-password";
    invalid.username = "sensitive-user";
    invalid.host = "sensitive-host.example";
    invalid.name = "sensitive-profile";
    QList<State> events;
    QEventLoop failureLoop;
    QObject::connect(&manager, &SessionManager::sessionStateChanged, &failureLoop,
                     [&](QUuid, State state) {
        events.append(state);
        if (state == State::Failed)
            failureLoop.quit();
    });
    manager.openSession(invalid, nullptr, {}, {SessionOwner::Kind::Agent, "fixture"});
    auto *failed = manager.sessions().first();
    const auto failedId = failed->id().toString(QUuid::WithoutBraces);
    QTimer::singleShot(5000, &failureLoop, &QEventLoop::quit);
    if (failed->state() != State::Failed)
        failureLoop.exec();
    if (events != QList<State>{State::Connecting, State::Failed}
        || failed->lifecycle().failure().code != Session::Error::Transport
        || failed->lifecycle().failure().message.isEmpty()
        || failed->lifecycle().owner().id != "fixture" || failed->isActive()
        || tabs.tabToolTip(0) != "Session failed\n" + failedId)
        qFatal("Invalid SSH settings did not produce a structured failure");
    manager.closeSession(failed);
    if (events != QList<State>{State::Connecting, State::Failed, State::Closing, State::Closed})
        qFatal("Unexpected shutdown notifications");

    if (!records.open(QIODevice::ReadOnly))
        qFatal("Missing session diagnostics");
    QStringList logged;
    while (!records.atEnd()) {
        const auto line = records.readLine();
        const auto row = QJsonDocument::fromJson(line).object();
        if (row.isEmpty() || line.contains("sensitive-") || line.contains("fixture"))
            qFatal("Invalid or sensitive session record");
        if (row.value("session_id").toString() == failedId)
            logged.append(row.value("state").toString());
    }
    if (logged != QStringList{"Created", "Connecting", "Failed", "Closing", "Closed"})
        qFatal("Incomplete session diagnostics");
    records.close();
    events.clear();
    manager.openSession(invalid);
    QPointer<Session> canceled = manager.sessions().first();
    QEventLoop shutdown;
    QObject::connect(canceled, &QObject::destroyed, &shutdown, &QEventLoop::quit);
    manager.closeSession(canceled);
    if (!canceled || canceled->state() != State::Closing || tabs.count())
        qFatal("Native close should detach the tab while waiting for worker completion");
    QTimer::singleShot(5000, &shutdown, &QEventLoop::quit);
    shutdown.exec();
    if (canceled || events != QList<State>{State::Connecting, State::Closing, State::Closed})
        qFatal("Late native failure overrode user cancellation");

    QObject::connect(&manager, &SessionManager::sessionAdded,
                     &manager, &SessionManager::closeSession);
    manager.openSession(profile);
    if (!manager.sessions().isEmpty() || tabs.count())
        qFatal("Immediate cancellation must prevent startup");
}

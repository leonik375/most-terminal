#include "core/LibsshSession.h"
#include "ui/SftpBrowser.h"
#include "core/Session.h"
#include "core/SessionManager.h"
#include "ui/TabManager.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include "ssh-fixture.h"

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir dir(QDir::home().filePath(".most-sftp-XXXXXX"));
    QProcess server;
    Connection profile;
    if (int result = startFixture(dir, server, profile, true)) return result;
    const auto remote = dir.filePath("remote");
    const QByteArray payload = QByteArray("abc\0xyz", 7).repeated(20000);
    if (!writeFile(dir.filePath("input"), payload)) return 1;
    LibsshSession worker(profile, {}, {}, {}, {});
    SftpBrowser browser;
    browser.attach(&worker);
    auto *files = browser.findChild<QTreeWidget *>();
    auto *location = browser.findChild<QLineEdit *>();
    const auto name = QStringLiteral("test э.bin");
    const auto file = remote + "/" + name;
    int step = 0;
    QObject::connect(&worker, &LibsshSession::failed, &app, [&](auto, const QString &error) {
        qWarning("%s", qPrintable(error));
        app.exit(1);
    });
    QObject::connect(&worker, &LibsshSession::fileOperationFinished, &app, [&](const QString &error) {
        const auto check = [&](bool ok) {
            if (!ok) {
                qWarning("SFTP step %d failed: %s", step, qPrintable(error));
                app.exit(1);
            }
            return ok;
        };
        switch (++step) {
        case 1:
            if (check(error.isEmpty() && location->text() == remote))
                worker.requestFiles({SftpRequest::Upload, file, dir.filePath("input")});
            break;
        case 2:
            if (check(error.isEmpty() && readFile(file) == payload))
                worker.requestFiles({SftpRequest::Upload, file, dir.filePath("config")});
            break;
        case 3:
            if (check(!error.isEmpty() && readFile(file) == payload)) {
                location->setText(remote);
                location->returnPressed();
            }
            break;
        case 4:
            if (check(error.isEmpty() && files->topLevelItemCount() == 1
                      && files->topLevelItem(0)->text(0) == name
                      && files->topLevelItem(0)->data(1, Qt::UserRole).toBool()))
                worker.requestFiles({SftpRequest::Download, file, dir.filePath("output")});
            break;
        case 5:
            if (check(error.isEmpty() && readFile(dir.filePath("output")) == payload))
                worker.requestFiles({SftpRequest::Download, file + ".missing", dir.filePath("output")});
            break;
        case 6:
            if (check(!error.isEmpty() && readFile(dir.filePath("output")) == payload)) app.exit(0);
            break;
        }
    });
    QTimer::singleShot(15000, &app, [&]{ app.exit(1); });
    worker.start();
    int result = app.exec();
    worker.cancel();
    worker.wait();
    if (!result) {
        SessionManager manager;
        TabManager tabs(&manager);
        manager.openSession(profile);
        auto *session = manager.sessions().first();
        auto *view = dynamic_cast<SftpBrowser *>(tabs.currentWidget());
        auto *tree = view ? view->findChild<QTreeWidget *>() : nullptr;
        QEventLoop loop;
        bool listed = false;
        if (tree) {
            QObject::connect(tree->model(), &QAbstractItemModel::rowsInserted, &loop, [&] {
                listed = session->state() == Session::State::Connected;
                QTimer::singleShot(0, &tabs, &TabManager::closeCurrentTab);
            });
            QObject::connect(session, &QObject::destroyed, &loop, &QEventLoop::quit);
            QTimer::singleShot(5000, &loop, &QEventLoop::quit);
            loop.exec();
        }
        if (!listed || tabs.count() || !manager.sessions().isEmpty()) {
            qWarning("SFTP tab did not connect, list and close");
            result = 1;
        }
    }
    server.terminate();
    server.waitForFinished();
    if (result) qWarning("%s", server.readAll().constData());
    return result;
}

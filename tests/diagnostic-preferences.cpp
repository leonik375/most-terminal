#include "core/DiagnosticLog.h"
#include "core/SessionManager.h"
#include "core/Session.h"
#include "ui/MainWindow.h"
#include "ui/dialogs/PreferencesDialog.h"

#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

static void chooseLevel(MainWindow &window, const QString &level, bool save)
{
    QTimer::singleShot(0, &window, [&window, level, save] {
        auto *dialog = window.findChild<PreferencesDialog *>();
        if (!dialog)
            qFatal("Preferences did not open");
        for (auto *combo : dialog->findChildren<QComboBox *>()) {
            if (combo->findData("Debug") < 0)
                continue;
            combo->setCurrentIndex(combo->findData(level));
            if (save)
                QMetaObject::invokeMethod(dialog, "onAccepted");
            else
                dialog->reject();
            return;
        }
        qFatal("Missing log level selector");
    });
    if (!QMetaObject::invokeMethod(&window, "onPreferences"))
        qFatal("Could not invoke Preferences");
}

int main(int argc, char **argv)
{
    QTemporaryDir home;
    if (!home.isValid())
        qFatal("Cannot isolate preferences");
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    qputenv("XDG_DATA_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    app.setOrganizationName("most-test");
    app.setApplicationName("diagnostic-preferences");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QSettings().setValue("database/path", home.filePath("fixture.db"));
    const auto path = home.filePath("diagnostics.jsonl");
    {
        MainWindow window(nullptr, path);
        chooseLevel(window, "Debug", false);
        if (DiagnosticLog::configuredLevel() != DiagnosticLog::Level::Info)
            qFatal("Cancel changed the log level");
        auto *manager = window.findChild<SessionManager *>();
        QObject::connect(manager, &SessionManager::sessionAdded, manager, &SessionManager::closeSession);
        chooseLevel(window, "Off", true);
        manager->openSession(Connection::makeNew());
        chooseLevel(window, "Debug", true);
        manager->openSession(Connection::makeNew());
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("No application log");
    QStringList events;
    while (!file.atEnd()) {
        const auto row = QJsonDocument::fromJson(file.readLine()).object();
        events.append(row.contains("state") ? row["state"].toString() : row["event"].toString());
    }
    if (events != QStringList{"Started", "Created", "Closing", "Closed", "Stopped"})
        qFatal("Log level changes did not apply to the running application");
}

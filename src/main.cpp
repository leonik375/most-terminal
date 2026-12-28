#include "ui/MainWindow.h"
#include "platform/Process.h"

#include <QApplication>
#include <QIcon>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QInputDialog>
#include <QTextStream>
#include <QTimer>

static int readKeyPassphrase()
{
    QInputDialog dialog;
    dialog.setWindowTitle("SSH private key");
    dialog.setLabelText("Enter the passphrase for the vault-backed SSH key.");
    dialog.setTextEchoMode(QLineEdit::Password);
#ifdef Q_OS_UNIX
    if (Platform::parentExited())
        return 1;
    QTimer parentMonitor;
    QObject::connect(&parentMonitor, &QTimer::timeout, &dialog, [&dialog] {
        if (Platform::parentExited())
            dialog.reject();
    });
    parentMonitor.start(250);
#endif
    if (dialog.exec() != QDialog::Accepted)
        return 1;
    QTextStream output(stdout);
    output << dialog.textValue() << Qt::endl;
    return output.status() == QTextStream::Ok ? 0 : 1;
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    if (argc == 2 && qEnvironmentVariable("BIFROST_KEY_ASKPASS") == "1")
        return readKeyPassphrase();
    app.setApplicationName("most-terminal");
    app.setApplicationDisplayName("MOST Terminal");
    app.setOrganizationName("most-terminal");
    app.setOrganizationDomain("most-terminal.local");
    app.setApplicationVersion(MOST_VERSION);
    app.setWindowIcon(QIcon(":/icon.png"));

    // QSettings uses org/app names set above — no path needed
    QSettings::setDefaultFormat(QSettings::IniFormat);

#ifdef Q_OS_UNIX
    const auto config = QFileInfo(QSettings().fileName()).absoluteDir();
    const auto parent = QFileInfo(config.absolutePath()).absolutePath();
    if (!config.exists() && (!QDir().mkpath(parent)
        || !QDir(parent).mkdir(config.dirName(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))) {
        QMessageBox::critical(nullptr, "MOST Terminal", "Could not create the private settings directory.");
        return 1;
    }
#endif

    MainWindow w;
    w.show();

    return app.exec();
}

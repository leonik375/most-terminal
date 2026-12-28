#pragma once

#include "core/Sftp.h"
#include <QPointer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class LibsshSession;

class SftpBrowser final : public QWidget
{
public:
    SftpBrowser();
    void attach(LibsshSession *worker);
    void stop(const QString &reason);

private:
    void submit(SftpRequest request);
    void showDirectory(const QString &path, const SftpEntries &entries);
    void updateActions();
    void download();
    QString remotePath(const QString &name) const;

    QPointer<LibsshSession> m_worker;
    QString m_path;
    QLabel *m_status;
    QLineEdit *m_location;
    QTreeWidget *m_files;
    QPushButton *m_up, *m_refresh, *m_upload, *m_download;
    bool m_busy = true;
    SftpRequest::Operation m_operation = SftpRequest::List;
};

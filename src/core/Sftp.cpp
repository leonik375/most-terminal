#include "LibsshSession.h"

#include <QFile>
#include <QSaveFile>
#include <fcntl.h>
#include <libssh/sftp.h>

namespace {
bool cancelled()
{
    return QThread::currentThread()->isInterruptionRequested();
}

QString remoteError(sftp_session session)
{
    switch (sftp_get_error(session)) {
    case SSH_FX_NO_SUCH_FILE: return QObject::tr("Remote path not found.");
    case SSH_FX_PERMISSION_DENIED: return QObject::tr("Permission denied.");
    case SSH_FX_FILE_ALREADY_EXISTS: return QObject::tr("The remote file already exists.");
    default: return QObject::tr("SFTP request failed (code %1).").arg(sftp_get_error(session));
    }
}

QString transfer(sftp_session session, const SftpRequest &request)
{
    const bool upload = request.operation == SftpRequest::Upload;
    QFile source(request.local);
    QSaveFile target(request.local);
    if (upload && !source.open(QIODevice::ReadOnly)) return source.errorString();
    if (!upload && !target.open(QIODevice::WriteOnly)) return target.errorString();

    const auto path = request.remote.toUtf8();
    auto file = sftp_open(session, path.constData(),
                          upload ? O_WRONLY | O_CREAT | O_EXCL : O_RDONLY, 0600);
    if (!file) return remoteError(session);

    QString error;
    char buffer[32768];
    while (!cancelled()) {
        const auto count = upload ? source.read(buffer, sizeof(buffer))
                                  : sftp_read(file, buffer, sizeof(buffer));
        if (count < 0) {
            error = upload ? source.errorString() : remoteError(session);
            break;
        }
        if (!count) break;
        qint64 offset = 0;
        while (offset < count) {
            const auto written = upload ? sftp_write(file, buffer + offset, count - offset)
                                        : target.write(buffer + offset, count - offset);
            if (written <= 0) {
                error = upload ? remoteError(session) : target.errorString();
                break;
            }
            offset += written;
        }
        if (!error.isEmpty()) break;
    }
    if (sftp_close(file) != SSH_OK && error.isEmpty()) error = remoteError(session);
    if (cancelled()) error = QObject::tr("Transfer cancelled.");
    if (upload && !error.isEmpty()) sftp_unlink(session, path.constData());
    if (!upload && error.isEmpty() && !target.commit()) error = target.errorString();
    return error;
}

QString listDirectory(sftp_session session, QString &path, SftpEntries &entries)
{
    auto *canonical = sftp_canonicalize_path(session, path.toUtf8().constData());
    if (!canonical) return remoteError(session);
    path = QString::fromUtf8(canonical);
    const bool valid = path.toUtf8() == canonical && path.startsWith('/');
    ssh_string_free_char(canonical);
    if (!valid) return QObject::tr("Invalid remote directory path.");
    auto dir = sftp_opendir(session, path.toUtf8().constData());
    if (!dir) return remoteError(session);
    while (!cancelled()) {
        auto attr = sftp_readdir(session, dir);
        if (!attr) break;
        const auto name = QString::fromUtf8(attr->name);
        if (!name.isEmpty() && name != "." && name != ".." && !name.contains('/')
            && name.toUtf8() == attr->name)
            entries.append({name, attr->size, attr->type == SSH_FILEXFER_TYPE_DIRECTORY,
                            attr->type == SSH_FILEXFER_TYPE_REGULAR});
        sftp_attributes_free(attr);
    }
    const auto error = sftp_dir_eof(dir) ? QString() : remoteError(session);
    sftp_closedir(dir);
    return error;
}
}

void LibsshSession::requestFiles(SftpRequest request)
{
    QMutexLocker lock(&m_mutex);
    m_request = std::move(request);
    m_response.wakeOne();
}

bool LibsshSession::runSftp(ssh_session ssh)
{
    std::unique_ptr<sftp_session_struct, decltype(&sftp_free)> session(sftp_new(ssh), sftp_free);
    if (!session || sftp_init(session.get()) != SSH_OK)
        return fail(ssh, tr("Could not start the SFTP subsystem."));

    std::unique_ptr<ssh_event_struct, decltype(&ssh_event_free)> events(ssh_event_new(), ssh_event_free);
    if (!events || ssh_event_add_session(events.get(), ssh) != SSH_OK)
        return fail(ssh, tr("Could not monitor the SFTP connection."));

    emit channelReady();
    std::optional<SftpRequest> request{SftpRequest{}};
    while (!isInterruptionRequested()) {
        if (request) {
            QString error;
            if (request->operation == SftpRequest::List) {
                SftpEntries entries;
                error = listDirectory(session.get(), request->remote, entries);
                if (error.isEmpty()) emit directoryReady(request->remote, entries);
            } else {
                error = transfer(session.get(), *request);
            }
            emit fileOperationFinished(error);
        }
        if (ssh_event_dopoll(events.get(), 0) == SSH_ERROR || !ssh_is_connected(ssh))
            return fail(ssh, tr("SFTP connection lost."));
        QMutexLocker lock(&m_mutex);
        if (!m_request && !isInterruptionRequested()) m_response.wait(&m_mutex, 250);
        request.swap(m_request);
        m_request.reset();
    }
    return true;
}

#include "SftpBrowser.h"
#include "core/LibsshSession.h"
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

SftpBrowser::SftpBrowser()
{
    auto *layout = new QVBoxLayout(this);
    auto *bar = new QHBoxLayout;
    layout->addLayout(bar);
    bar->addWidget(m_up = new QPushButton(tr("Up")));
    bar->addWidget(m_location = new QLineEdit, 1);
    m_location->setPlaceholderText(tr("Remote directory"));
    bar->addWidget(m_refresh = new QPushButton(tr("Refresh")));
    bar->addWidget(m_upload = new QPushButton(tr("Upload…")));
    bar->addWidget(m_download = new QPushButton(tr("Download…")));
    layout->addWidget(m_files = new QTreeWidget, 1);
    m_files->setHeaderLabels({tr("Name"), tr("Type"), tr("Size")});
    m_files->setRootIsDecorated(false);
    m_files->header()->setStretchLastSection(false);
    m_files->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    layout->addWidget(m_status = new QLabel(tr("Connecting to SFTP…")));
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    connect(m_up, &QPushButton::clicked, this, [this] {
        submit({SftpRequest::List, remotePath(".."), {}});
    });
    connect(m_refresh, &QPushButton::clicked, this, [this] {
        submit({SftpRequest::List, m_path.isEmpty() ? "." : m_path, {}});
    });
    connect(m_location, &QLineEdit::returnPressed, this, [this] {
        const auto text = m_location->text();
        submit({SftpRequest::List, text.startsWith('/') ? text : remotePath(text), {}});
    });
    connect(m_upload, &QPushButton::clicked, this, [this] {
        const auto local = QFileDialog::getOpenFileName(this, tr("Upload a new file"));
        if (!local.isEmpty()) submit({SftpRequest::Upload, remotePath(QFileInfo(local).fileName()), local});
    });
    connect(m_download, &QPushButton::clicked, this, &SftpBrowser::download);
    connect(m_files, &QTreeWidget::itemSelectionChanged, this, &SftpBrowser::updateActions);
    connect(m_files, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        if (item->data(0, Qt::UserRole).toBool())
            submit({SftpRequest::List, remotePath(item->text(0)), {}});
        else if (item->data(1, Qt::UserRole).toBool())
            download();
    });
    updateActions();
}

void SftpBrowser::download()
{
    const auto *item = m_files->currentItem();
    if (!item || !item->data(1, Qt::UserRole).toBool()) return;
    const auto name = item->text(0);
    const auto local = QFileDialog::getSaveFileName(this, tr("Download file"),
        QDir::home().filePath(QFileInfo(name).fileName()));
    if (!local.isEmpty()) submit({SftpRequest::Download, remotePath(name), local});
}

QString SftpBrowser::remotePath(const QString &name) const
{
    if (m_path.isEmpty()) return name;
    return m_path == "/" ? "/" + name : m_path + "/" + name;
}

void SftpBrowser::submit(SftpRequest request)
{
    if (!m_worker || m_busy) return;
    m_busy = true;
    m_operation = request.operation;
    updateActions();
    m_status->setText(m_operation == SftpRequest::List ? tr("Loading directory…")
                      : m_operation == SftpRequest::Upload ? tr("Uploading…") : tr("Downloading…"));
    m_worker->requestFiles(std::move(request));
}

void SftpBrowser::updateActions()
{
    m_location->setEnabled(!m_busy);
    m_up->setEnabled(!m_busy && !m_path.isEmpty() && m_path != "/");
    m_refresh->setEnabled(!m_busy);
    m_upload->setEnabled(!m_busy && !m_path.isEmpty());
    m_files->setEnabled(!m_busy);
    const auto *item = m_files->currentItem();
    m_download->setEnabled(!m_busy && item && item->data(1, Qt::UserRole).toBool());
}

void SftpBrowser::attach(LibsshSession *worker)
{
    m_worker = worker;
    connect(worker, &LibsshSession::directoryReady, this, &SftpBrowser::showDirectory);
    connect(worker, &LibsshSession::fileOperationFinished, this, [this](const QString &error) {
        m_busy = false;
        m_location->setText(m_path);
        updateActions();
        if (!error.isEmpty()) m_status->setText(error);
        else if (m_operation == SftpRequest::Upload) submit({SftpRequest::List, m_path, {}});
        else if (m_operation == SftpRequest::Download) m_status->setText(tr("Download complete."));
    });
}

void SftpBrowser::stop(const QString &reason)
{
    m_worker = nullptr;
    m_busy = true;
    updateActions();
    m_status->setText(reason);
}

void SftpBrowser::showDirectory(const QString &path, const SftpEntries &entries)
{
    m_path = path;
    m_files->clear();
    for (const auto &entry : entries) {
        auto *item = new QTreeWidgetItem(m_files);
        item->setText(0, entry.name);
        item->setData(0, Qt::UserRole, entry.directory);
        item->setData(1, Qt::UserRole, entry.regular);
        item->setText(1, entry.directory ? tr("Folder") : entry.regular ? tr("File") : tr("Other"));
        if (entry.regular) item->setText(2, locale().formattedDataSize(entry.size));
    }
    m_files->sortItems(0, Qt::AscendingOrder);
    m_status->setText(tr("%1 entries").arg(entries.size()));
}

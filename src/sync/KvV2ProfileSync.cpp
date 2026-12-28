#include "ProfileSyncPlugin.h"
#include "ProfileMerge.h"
#include "storage/KvV2Client.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QUrl>

namespace {
class SyncDialog final : public QDialog
{
public:
    SyncDialog(ProfileSyncContext &context, KvV2Client &client, QWidget *parent)
        : QDialog(parent), m_context(context), m_client(client)
    {
        setWindowTitle("Sync profiles with Vault / OpenBao");
        setMinimumWidth(420);

        m_location = new QLineEdit(QSettings().value("profileSync/kvV2Location").toString());
        m_location->setPlaceholderText("secret:bifrost/profiles");
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        m_start = buttons->button(QDialogButtonBox::Ok);
        m_cancel = buttons->button(QDialogButtonBox::Cancel);
        m_start->setText("Sync now");
        m_start->setEnabled(!m_location->text().trimmed().isEmpty());

        auto *layout = new QFormLayout(this);
        layout->addRow("KV v2 location:", m_location);
        layout->addRow(buttons);
        connect(m_location, &QLineEdit::textChanged, this, [this](const QString &text) {
            m_start->setEnabled(!text.trimmed().isEmpty());
        });
        connect(buttons, &QDialogButtonBox::accepted, this, [this] { start(); });
        connect(buttons, &QDialogButtonBox::rejected, this, &SyncDialog::reject);
    }

    void reject() override
    {
        if (m_start->isEnabled() || m_cancel->isEnabled())
            QDialog::reject();
    }

private:
    void start()
    {
        m_reference = m_location->text().trimmed();
        if (m_reference.isEmpty())
            return;

        const QUrl origin(qEnvironmentVariable("BIFROST_KV_ADDR").trimmed());
        m_target = "kv-v2|" + origin.toString(QUrl::StripTrailingSlash | QUrl::FullyEncoded)
                 + "|" + m_reference;
        QString error;
        m_local = m_context.readProfiles(error);
        if (m_local.isEmpty()) {
            fail(error);
            return;
        }
        m_state = m_context.readSyncState(m_target, error);
        if (m_state.isEmpty()) {
            fail(error);
            return;
        }

        m_start->setEnabled(false);
        m_cancel->setEnabled(false);
        m_location->setEnabled(false);
        m_start->setText("Syncing…");
        m_retries = 0;
        loadRemote();
    }

    void loadRemote()
    {
        await(m_client.request(m_reference, this), [this](const KvV2Result &result) {
            if (!result.error.isEmpty() && !result.missing) {
                fail(result.error);
                return;
            }
            if (result.missing && m_state != "{}") {
                fail("The previously synchronized profile entry is missing. Restore it on the server before syncing.");
                return;
            }
            const auto remote = result.data.value("connection_profiles").toString().toUtf8();
            if (!result.missing && (result.version <= 0 || remote.isEmpty())) {
                fail("The selected KV v2 entry does not contain a versioned Bifrost profile archive.");
                return;
            }

            const auto merged = mergeProfiles(m_local, remote, m_state,
                [this](const QString &kind, const QString &local, const QString &shared) {
                    return chooseConflict(kind, local, shared);
                });

            if (!merged.error.isEmpty()) {
                fail(merged.error);
                return;
            }
            if (merged.profiles.isEmpty()) {
                reset();
                return;
            }
            if (!merged.needsPublish) {
                apply(merged);
                return;
            }

            QString error;
            if (!m_context.applyProfiles(m_target, m_local, merged.profiles, merged.state, true, error)) {
                fail(error);
                return;
            }
            auto data = result.data;
            data.insert("connection_profiles", QString::fromUtf8(merged.profiles));
            await(m_client.request(m_reference, this, data, result.version),
                  [this, merged](const KvV2Result &published) {
                if (published.conflict && m_retries++ < 2)
                    loadRemote();
                else if (!published.error.isEmpty())
                    fail(published.error);
                else
                    apply(merged);
            });
        });
    }

    void await(const QFuture<KvV2Result> &future, std::function<void(const KvV2Result &)> finished)
    {
        auto *watcher = new QFutureWatcher<KvV2Result>(this);
        connect(watcher, &QFutureWatcher<KvV2Result>::finished, this, [this, watcher, finished] {
            watcher->deleteLater();
            if (watcher->isCanceled()) {
                reset();
            } else if (watcher->future().resultCount() != 1) {
                fail("The KV v2 request did not return a result.");
            } else {
                finished(watcher->result());
            }
        });
        watcher->setFuture(future);
    }

    std::optional<bool> chooseConflict(const QString &kind, const QString &local, const QString &shared)
    {
        QMessageBox dialog(QMessageBox::Question, "Resolve profile conflict",
                           QString("Both devices changed this %1.\n\nThis device: %2\nShared copy: %3")
                               .arg(kind, local.isNull() ? QStringLiteral("Deleted") : local,
                                    shared.isNull() ? QStringLiteral("Deleted") : shared),
                           QMessageBox::Cancel, this);
        dialog.setTextFormat(Qt::PlainText);
        auto *keepLocal = dialog.addButton("Keep this device's version", QMessageBox::AcceptRole);
        auto *keepShared = dialog.addButton("Keep shared version", QMessageBox::AcceptRole);
        dialog.setDefaultButton(QMessageBox::Cancel);
        dialog.exec();
        if (dialog.clickedButton() == keepLocal)
            return true;
        if (dialog.clickedButton() == keepShared)
            return false;
        return std::nullopt;
    }

    void apply(const ProfileMergeResult &result)
    {
        QString error;
        if (!m_context.applyProfiles(m_target, m_local, result.profiles, result.state, false, error)) {
            fail(error);
            return;
        }
        QSettings().setValue("profileSync/kvV2Location", m_reference);
        QMessageBox::information(this, "Sync complete", "Connection profiles are up to date.");
        accept();
    }

    void fail(const QString &error)
    {
        QMessageBox::warning(this, "Profile sync failed", error);
        reset();
    }

    void reset()
    {
        m_start->setText("Sync now");
        m_start->setEnabled(true);
        m_cancel->setEnabled(true);
        m_location->setEnabled(true);
    }

    ProfileSyncContext &m_context;
    KvV2Client &m_client;
    QLineEdit *m_location;
    QPushButton *m_start;
    QPushButton *m_cancel;
    QString m_reference;
    QString m_target;
    QByteArray m_local;
    QByteArray m_state;
    int m_retries = 0;
};
}

class KvV2ProfileSync final : public QObject, public ProfileSyncPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID BIFROST_PROFILE_SYNC_IID)
    Q_INTERFACES(ProfileSyncPlugin)

public:
    QString id() const override { return "org.bifrost-cm.kv-v2"; }
    QString displayName() const override { return "Vault / OpenBao…"; }

    void synchronize(ProfileSyncContext &context, QWidget *parent) override
    {
        SyncDialog dialog(context, m_client, parent);
        dialog.exec();
    }

private:
    KvV2Client m_client;
};

#include "KvV2ProfileSync.moc"

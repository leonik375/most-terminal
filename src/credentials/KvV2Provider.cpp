#include "CredentialProvider.h"
#include "storage/KvV2Client.h"

#include <QSettings>
#include <QUuid>

class KvV2Provider final : public QObject, public CredentialProvider, public PrivateKeyProvider
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID BIFROST_CREDENTIAL_PROVIDER_IID)
    Q_INTERFACES(CredentialProvider PrivateKeyProvider)

public:
    QString id() const override { return "org.bifrost-cm.kv-v2"; }
    QString displayName() const override { return "Vault / OpenBao"; }
    QString referencePlaceholder() const override { return "secret:bifrost/example"; }

    QFuture<CredentialResult> readPassword(const QString &reference, QWidget *parent) override
    {
        return m_client.request(reference, parent).then([](const KvV2Result &result) -> CredentialResult {
            if (!result.error.isEmpty())
                return {{}, result.error};
            const QString password = result.data.value("password").toString();
            if (password.isEmpty())
                return {{}, "The secret needs a nonempty password field."};
            return {password, {}};
        });
    }

    QFuture<PrivateKeyResult> readPrivateKey(const QString &reference, QWidget *parent) override
    {
        return m_client.request(reference, parent).then([](const KvV2Result &result) -> PrivateKeyResult {
            if (!result.error.isEmpty())
                return {{}, result.error};
            const auto key = result.data.value("private_key").toString().toUtf8();
            if (key.isEmpty())
                return {{}, "The secret needs a private_key field containing an SSH private key."};
            return {key, {}};
        });
    }

    QFuture<PrivateKeyUploadResult> createPrivateKey(const QByteArray &privateKey,
                                                    QWidget *parent) override
    {
        const auto profiles = QSettings().value("profileSync/kvV2Location", "secret:bifrost/profiles")
                                  .toString().trimmed();
        const auto mountEnd = profiles.indexOf(':');
        const auto pathEnd = profiles.lastIndexOf('/');
        const auto prefix = profiles.left(qMax(mountEnd, pathEnd) + 1);
        const auto reference = prefix + "keys/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        return m_client.request(reference, parent, {{"private_key", QString::fromUtf8(privateKey)}})
            .then([reference](const KvV2Result &result) -> PrivateKeyUploadResult {
                if (result.conflict)
                    return {{}, "The key path is already in use. Try saving again."};
                if (!result.error.isEmpty())
                    return {{}, result.error};
                return {reference, {}};
            });
    }

private:
    KvV2Client m_client;
};

#include "KvV2Provider.moc"

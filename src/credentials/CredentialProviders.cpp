#include "CredentialProviders.h"
#include "CredentialProvider.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonObject>
#include <QPluginLoader>
#include <QSet>

const QList<CredentialProvider *> &credentialProviders()
{
    static const auto providers = [] {
        QList<CredentialProvider *> result;
        QSet<QString> ids;
        const QDir directory(QCoreApplication::applicationDirPath() + "/credential-providers");
        for (const QFileInfo &file : directory.entryInfoList(QDir::Files, QDir::Name)) {
            auto *loader = new QPluginLoader(file.absoluteFilePath(), QCoreApplication::instance());
            if (loader->metaData().value("IID").toString() != BIFROST_CREDENTIAL_PROVIDER_IID) {
                delete loader;
                continue;
            }

            auto *provider = qobject_cast<CredentialProvider *>(loader->instance());
            if (!provider || provider->id().isEmpty() || ids.contains(provider->id())) {
                qWarning("Could not register credential provider: %s", qPrintable(file.fileName()));
                delete loader;
                continue;
            }

            ids.insert(provider->id());
            result.append(provider);
        }
        return result;
    }();
    return providers;
}

CredentialProvider *credentialProvider(const QString &id)
{
    for (auto *provider : credentialProviders()) {
        if (provider->id() == id)
            return provider;
    }
    return nullptr;
}

PrivateKeyProvider *privateKeyProvider(CredentialProvider *provider)
{
    return qobject_cast<PrivateKeyProvider *>(dynamic_cast<QObject *>(provider));
}

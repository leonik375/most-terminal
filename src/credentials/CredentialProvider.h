#pragma once

#include <QByteArray>
#include <QFuture>
#include <QString>
#include <QtPlugin>

class QWidget;

struct CredentialResult {
    QString password;
    QString error;
};

class CredentialProvider
{
public:
    virtual ~CredentialProvider() = default;

    // Stable identifier persisted with each connection. Use a reverse-DNS name.
    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual QString referencePlaceholder() const = 0;

    // Called on the GUI thread. Complete the future with one result. A provider
    // may use parent for authentication prompts. Error text must be safe to display.
    // reference is an opaque locator that may be persisted and must contain no secret.
    virtual QFuture<CredentialResult> readPassword(const QString &reference,
                                                   QWidget *parent) = 0;
};

#define BIFROST_CREDENTIAL_PROVIDER_IID "org.bifrost-cm.CredentialProvider/1.0"
Q_DECLARE_INTERFACE(CredentialProvider, BIFROST_CREDENTIAL_PROVIDER_IID)


// Optional capability for credential modules that store exportable SSH keys.
struct PrivateKeyResult {
    QByteArray privateKey;
    QString error;
};

struct PrivateKeyUploadResult {
    QString reference;
    QString error;
};

class PrivateKeyProvider
{
public:
    virtual ~PrivateKeyProvider() = default;
    virtual QFuture<PrivateKeyResult> readPrivateKey(const QString &reference, QWidget *parent) = 0;

    // Allocate a new entry and return its opaque reference, or a display-safe error.
    virtual QFuture<PrivateKeyUploadResult> createPrivateKey(const QByteArray &privateKey,
                                                            QWidget *parent) = 0;
};

#define BIFROST_PRIVATE_KEY_PROVIDER_IID "org.bifrost-cm.PrivateKeyProvider/2.0"
Q_DECLARE_INTERFACE(PrivateKeyProvider, BIFROST_PRIVATE_KEY_PROVIDER_IID)

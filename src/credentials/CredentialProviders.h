#pragma once

#include <QList>

class QString;
class CredentialProvider;
class PrivateKeyProvider;

// Instances are owned by Qt's plugin loaders for the lifetime of the app.
const QList<CredentialProvider *> &credentialProviders();
CredentialProvider *credentialProvider(const QString &id);
PrivateKeyProvider *privateKeyProvider(CredentialProvider *provider);

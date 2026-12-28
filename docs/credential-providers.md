# Credential providers

Launch MOST Terminal with BIFROST_KV_ADDR set to your Vault or OpenBao HTTPS
origin, such as https://vault.example.com:8200. Use a certificate trusted
by Qt.

## Existing external password profiles

A saved external password profile resolves its secret reference when you
open an SSH or SFTP session. The KV v2 secret needs a string field named
"password", and your token needs read access to that path. The editor lets
you update the saved reference or switch the profile to a local password.

In the Ásbrú import dialog, clear **Import saved passwords into the local database**
to import metadata without copying passwords from the source. Re-imports skip
existing connections that have an external credential reference.

## Vault-backed SSH keys

For an SSH or SFTP profile, select **Private key** and choose a key file.
**Keep key local** uses the file on this device. **Use external storage**
uploads the key when you save and stores only its reference in the profile.
MOST Terminal uses the saved profile sync location's KV v2 mount and folder, or
the default `secret:bifrost/keys/` path when sync is unset. The token needs
create and read access to that folder.

Run profile sync to use the reference on another device. Native SSH and SFTP
sessions import the key directly into libssh in memory. Passphrase-protected
keys prompt locally. For SSH profiles that require external OpenSSH, MOST
loads the key into an isolated agent through a pipe. The temporary agent
directory holds only its socket and a public identity file.

## Writing a plugin

Implement CredentialProvider from src/credentials/CredentialProvider.h, or use
the installed header under include/bifrost-cm. Build a Qt 6 module with a QObject
implementation that declares Q_OBJECT, Q_INTERFACES(CredentialProvider) and
Q_PLUGIN_METADATA(IID BIFROST_CREDENTIAL_PROVIDER_IID). The bundled KV v2 provider
is a working example.

Use a unique, stable provider ID. Complete readPassword asynchronously with one
CredentialResult. On failure return user-facing error text without secrets.
A canceled future indicates user cancellation. References may appear in an
unencrypted database, so use identifiers that contain no secrets.

Place the shared module in the credential-providers directory next to the MOST Terminal
executable and restart MOST Terminal. Build against a compatible Qt version and compiler
ABI. Install modules you trust because they run in the MOST Terminal process.

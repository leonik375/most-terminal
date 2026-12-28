# Sync connection profiles

Launch MOST Terminal with BIFROST_KV_ADDR set to your Vault or OpenBao HTTPS
origin. Open **File → Sync profiles → Vault / OpenBao…**, enter a KV v2
location such as "secret:bifrost/profiles", and select **Sync now**.
Use the same server and location on each device. The token needs read,
create, and update access to that entry.

MOST Terminal stores profiles in its built-in SQLite database for offline use.
Sync includes connections, folders, and their shared settings, including
references to [vault-backed SSH keys](credential-providers.md#vault-backed-ssh-keys).
App preferences, global variables, and local SSH key paths stay on each device.
Profiles can include saved passwords. Vault or OpenBao encrypts them at rest.

The plugin merges changes against the last successful sync. If both copies
change the same folder or connection, pick a version before continuing.
Deletions propagate, and profiles whose folder was deleted move to the root.
If the shared entry disappears after a successful sync, restore it on the
server so the plugin can compare it against the previous state.

## Plugin interface

Build a Qt module implementing the installed ProfileSyncPlugin.h interface.
Place it in profile-sync next to the MOST Terminal executable. The plugin owns the
sync UI and logic. The host offers a versioned connection archive and applies
profile updates and plugin state together in a SQLite transaction. Treat
archives as sensitive and install plugins from trusted sources.

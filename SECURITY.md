# Credential storage and agent access

## Local files and sync

MOST stores saved connection and proxy passwords in plaintext in SQLite.
The global proxy password is also stored in the user's settings file. Masking
the field only changes what appears on screen. On shared machines, keep the
configuration directory private to your account. Protect custom database
locations, SQLite journal files, backups and exports the same way.

The Ásbrú importer includes passwords by default. Clear **Import saved passwords
into the local database** to skip them. Check the target before opening imported
connections. Profiles may contain automation, forwarding rules and commands.
The [profile sync plugin](docs/profile-sync.md) includes saved passwords and
proxy passwords in the archive. Anyone with access to the Vault or OpenBao
entry can read them. [External credential references](docs/credential-providers.md)
let supported profiles keep the credential itself out of the database.

Native SSH verifies host keys before authentication. The external SSH
compatibility path can automatically accept an unknown host for a direct
connection and can respond to password-like terminal prompts. Verify the
host independently before using a saved password with that path.

## MCP

Sharing is off by default. Any process running as the same Linux user can see
the names, IDs and running session metadata of shared profiles. The displayed
process ID does not verify the identity of an AI agent. Keep both approvals
enabled unless you trust those processes. Automatic connection approval grants
access to live output. Automatic command approval permits commands with the
remote account's privileges.

Attaching to an existing tab always requires approval. Check the active program,
privileges and pending input before accepting. **Take over** revokes control of
the tab. Unshare the profile to block new requests. Neither action can recall
output already received or undo a command. See the [MCP guide](docs/mcp.md).

## Reporting problems

Please omit credentials, private keys, live terminal output, databases and
real profile exports from public reports. Use synthetic profiles and review
diagnostic logs before sharing them.

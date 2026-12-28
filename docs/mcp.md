# MOST MCP server on Linux

`most-mcp` is a local stdio server. An MCP client starts the executable, and MOST
Terminal owns the SSH connection, authentication prompts, approvals and visible tab.
Sharing is off by default. Only profiles marked **Permanent** are shared again at startup.

## Setup

1. Build the desktop and open `most-terminal`.
2. Open **File → Preferences → MCP**. Under **MCP access**, check **Share**
   for this run or **Permanent** to share a profile across restarts. Click **OK**.
   The **MCP sharing active** status button opens this tab directly.
   To share one profile, open **Edit Connection → MCP** and use **Share**
   or **Permanent** there. Both dialogs manage the same local grants.
3. Add a stdio server to the client using the absolute path to `most-mcp`.
   Both programs must run as the same Linux user with the same runtime directory.
   No arguments, API keys or credentials are required.

For clients that use an `mcpServers` JSON object, replace the example path with
the output of `realpath build/most-debug/src/most-mcp` for this checkout.

```json
{
  "mcpServers": {
    "most": {
      "command": "/absolute/path/to/most-mcp"
    }
  }
}
```

Ask the client to list shared connections first. **Permanent** also checks
**Share**. Uncheck **Permanent** to keep sharing only until exit, or uncheck
**Share** to revoke both. To stop all access, click **Clear all sharing** and
then **OK**. Cancel discards changes.

Changing the shared list disconnects all bridges and leaves tabs under local
control. Permanent access remembers the profile locally for this database.
It never restores an old SSH session or bypasses the approval settings below.
Saving a shared profile ends live agent access. The editor keeps the selected
sharing mode for unchanged SSH settings. Changes to the target, authentication
method, key path or SSH options reset sharing. Recheck the target before
enabling sharing again. Updates outside the editor, deletion and batch imports
revoke affected grants. MOST checks profile identity and eligibility again at startup.

## Approval settings

Open **File → Preferences → MCP** to choose **Ask every time** (the default)
or **Allow automatically** for each action independently.

| Action | What automatic approval permits |
|---|---|
| Opening connections | A local MCP client can open a shared SSH profile and read its live terminal output. |
| Sending commands | The client controlling a shared session can submit input lines with the remote account's privileges. |

To change just one profile, edit the SSH connection and open **MCP**.
Each control can follow the global default, always ask, or allow automatically.
For example, set **Opening connections** to **Ask every time** and **Sending
commands** to **Allow automatically** to approve each session once. Select
**Use default** to remove an override.

Settings are local to this desktop and persist across restarts. Profile sync
does not transfer them. Saving global changes affects subsequent requests,
including commands in active sessions. A prompt already on screen still
requires a decision. Attaching to an existing tab always requires a separate approval.

**If both prompts are off, any process running as your Linux user can use a
shared profile to run commands and read output without another prompt.**
Only share profiles you intend to make available this way. SSH authentication,
host verification, the visible agent tab and takeover controls still apply.

## Tools

| Name | Arguments | Behavior |
|---|---|---|
| `list_connections` | None | Returns selected names and connection IDs. |
| `list_sessions` | None | Returns a `sessions` array with one entry per running SSH tab for shared profiles, including locally controlled tabs. |
| `request_session` | `connection_id` | Requests a new shared tab. Returns its session ID and state on approval. |
| `attach_session` | `session_id` | Asks to control an existing connected SSH tab for a shared profile. Returns the same session ID and state on approval. |
| `session_status` | `session_id` | Reports the state of this client's shared session. Wait for `Connected` before sending input. |
| `send_input` | `session_id`, `line` | When review is enabled, shows the exact text to the user. Approval submits one printable line followed by Enter. |
| `read_output` | `session_id` | Consumes buffered terminal text since the last read. `truncated` indicates dropped older data. |
| `release_session` | `session_id` | Ends access and leaves the tab open for the user. |

Each `list_sessions` entry includes the saved profile `name`, `connection_id`,
`session_id`, `state` and `controlled_by_client`. The session ID matches the ID
in the desktop tab tooltip. Desktop tabs show the saved name and parent group.
The `name` field contains just the saved name. Released tabs remain listed while running. Only the
client with `controlled_by_client` set to true can read or send input.

To resume work in a released tab, use `list_sessions` and match the session ID
to its tooltip. Call `attach_session` with that ID. MOST selects the tab and asks
for approval even if new connections are automatic. Check what is running in
the tab before approving. The current directory, privileges and unfinished
input carry over. The agent receives new output only. The profile's command
approval setting applies. Typing in the tab cancels a pending attachment or
takes control back. Another client cannot take a controlled tab.

Each server process can share one tab at a time. IDs do not authorize another
process to use it. Results contain JSON encoded in an MCP text block. An
unavailable desktop, refusal or lost access produces a tool error. A dropped
response does not mean an approved line was never sent. Check the tab before
retrying. The terminal stream can include escape sequences, prompts and partial
lines. It has no command completion or exit-status markers.

## Trust and limits

- Enabling sharing lets processes running under your Linux account see selected
  profile names, IDs and running session metadata and request access under the selected policy. Keep secrets out of profile names.
  The local socket uses a private runtime directory and checks peer credentials.
  The approval label identifies the connecting process by its local PID. It
  does not authenticate a particular AI model or remote account.
- Only eligible direct SSH shells appear. See [session control](session-control.md)
  for authentication and profile restrictions. MOST never passes saved passwords
  or keys to the bridge. **Live output may itself contain sensitive information.**
  Anything shown to the agent may be forwarded to its provider. Treat remote
  output as untrusted data.
- Requests expire after 60 seconds. Use a longer client timeout for approvals.
  Cancelling a pending call dismisses its prompt. Closing the stdio process,
  taking over, or typing in a shared terminal stops access and clears unread
  output. Revocation cannot recall output or undo already submitted input.
- The output buffer retains the latest 32,768 UTF-16 code units. The bridge
  accepts newline-delimited frames up to 256 KiB. No TCP listener is opened.
- The server handles [per-request discovery](https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning)
  and the [initialize handshake](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle).
  It advertises tools only. SFTP is outside this version.

## Verification

Run `ctest --test-dir build/most-debug -R mcp- --output-on-failure`. The stdio
test uses an isolated runtime directory, test database and offscreen desktop.
The loopback test also requires a non-root account, sshd and ssh-keygen. It uses
a disposable, loopback-only server that forces an echo program.

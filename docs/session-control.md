# Session control in MOST

The desktop hosts an in-process C++ API on the Qt GUI thread. The Linux
[local MCP bridge](mcp.md) uses this API for supervised SSH sessions.

## Trusted desktop

Use `SessionManager::openSession` for local sessions. It returns a UUID per
attempt. `inspect()` returns the UUID, original owner, current state, error code,
active duration and whether an agent currently has control. The original owner
remains unchanged after takeover. Attaching an agent label to a human-created
session grants no permissions.

The desktop can use `interrupt(id)` for a connected native SSH shell,
`takeOver(id)` to revoke access while keeping the session, and `closeById(id)`
to remove the tab and cancel its worker. Interrupt sends Ctrl+C and denies
pending input. The remote foreground program decides how to handle Ctrl+C.
Revocation cannot undo input already submitted or recall output already shared.

## Adapter contract

Keep the manager, sessions, Qt widgets and approval methods inside the trusted
desktop. The host creates one `AgentSession` per supervised session using
`SessionManager::createAgent(label)`. The returned unique pointer is held by
the trusted adapter. Its identity determines access. Labels are for display
and can repeat. Each adapter must authenticate its own clients, bind each
client to its handle and release it on disconnect. C++ objects in this process
are not a sandbox for untrusted plugins.

The default handle requires human review. Only the local MCP bridge selects
`AgentSession::Review::McpPreferences` for explicitly shared profiles. Automatic
decisions use the same request IDs and session checks. The diagnostic events
`OpenAutoApproved` and `InputAutoApproved` distinguish them from manual approvals.

1. Connect the handle's `decided`, `stateChanged`, `output` and `released`
   signals before requesting access. Keep handlers short and on the GUI thread.
2. Call `requestOpen(profileId)` with a saved profile UUID or
   `requestAttach(sessionId)` with an existing connected SSH tab's ID.
   Attachment always requires an explicit decision. The host checks eligibility
   and exclusive control again at approval and records `AttachApproved`. A null UUID means
   the request was refused immediately. Any other UUID identifies a one-time
   review. Only one request per handle can be pending. Denial, a profile edit
   during review, or a 60-second timeout invalidates the request.
3. With connection review enabled, the desktop asks whether to open a fresh tab and share its live terminal
   output. A positive decision starts a connection attempt. Wait for
   `Connected` before submitting input. Authentication and host-key prompts
   stay in MOST. Output can include sensitive remote data and terminal escapes.
   Treat it as untrusted text. There is no access to scrollback or other tabs.
4. Call `requestLine(text)` for a single printable line of up to 1024 UTF-16
   code units. Manual review shows the target, session UUID and exact text. Approval
   queues that line followed by Enter. A positive decision reports submission,
   not command success. A single line may contain multiple shell operations.
5. Call `release()` or destroy the handle to stop sharing. Local terminal
   input also takes over. A released handle cannot be reused. Closing the tab,
   a failed connection or disconnect ends access and invalidates pending input.

Agent requests support saved, direct native SSH shell profiles with an explicit
username and host, local authentication and no hooks, Expect rules, forwarding,
proxy, jump host, custom SSH config file or external credential provider. MOST
ignores local SSH configuration when opening a dedicated agent tab. Attaching
to a running session preserves its existing SSH configuration. Human sessions retain
their existing connection methods, including SFTP and external clients.

Info-level diagnostics record approval, denial, release and interruption events
without input, terminal output, agent labels or remote addresses. These records
follow the user's logging settings and rotation policy.

## Tests

`session-control` checks the approval UI, policy and session teardown.
`control-loopback` runs on Linux as a non-root user with `sshd` and
`ssh-keygen`. Its disposable loopback server forces `/bin/cat` to echo test
data. It exercises one-time approval, output delivery, takeover, keyboard
input, revocation and log redaction.

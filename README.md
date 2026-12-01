# Orchestrator

A QtQuick (Qt 6, C++20) desktop app for agentic programming with **Claude Code** (`claude`), **Command Code** (`cmd`), **Cursor Agent** (`agent`), **Codex** (`codex`) and **OpenCode** (`opencode`). Run many agent sessions side by side. Let an **orchestrator** (Claude Code, Command Code, Codex, Cursor Agent or OpenCode) spin up workers and hold a two-way side dialogue with them. **Grab** sessions that are running in other terminals.

See [FEATURES.md](FEATURES.md) for the feature checklist and ideas backlog.

## Build & run

```sh
cmake --preset release        # = cmake -S . -B build -G Ninja (Release is also the default build type)
cmake --build build
./build/orchestrator          # the window; starts ./build/orchestrator-server if none runs
                              # --demo: sample agents in a private server (no CLIs are started)
ctest --test-dir build        # unit tests: no network, no model calls (a few seconds)
```

Two programs: `orchestrator-server` runs the agents (and everything else) and keeps running when the
window closes; `orchestrator` is the window. Closing it leaves the agents working — open the app again to
come back. "Quit Orchestrator" (command palette) stops the server and every agent, which "Resume all"
brings back next time. Server log: `$XDG_RUNTIME_DIR/orchestrator/server.log`.

Every build of `build/` also refreshes `dist/`, a runnable bundle (`./dist/orchestrator`: binaries, QML module,
launcher files; see `resources/dist/README.md`). Changed files are swapped in by rename, so an app running from
`dist/` keeps going and picks up the new build on its next start. Other build directories leave it alone.

Other presets: `debug`, `asan` (AddressSanitizer + UBSan), `dist` (no preview harnesses or tests, for `cmake --install`).
Options: `ORCH_SANITIZE`, `ORCH_PREVIEWS` (ship `--view cards` / `gallery/Gallery_Pages.qml`, default ON),
`ORCH_BUILD_TESTS` (default ON), `ORCH_DIST` (refresh `dist/`; default ON only in `build/`), `ORCH_DIST_DIR`.
Builds use `-Wall -Wextra`.

Requirements: Qt ≥ 6.8 (Quick, QuickControls2, Network, Svg, DBus, Concurrent; Test for the unit tests), libvterm,
git ≥ 2.41 recommended (older works, slower branch status), plus `claude`, `cmd`, `agent` (Cursor Agent, logged in), `codex` and/or `opencode` on `PATH`.

## Phone and tablet (Android)

`mobile/` is the Android app: inbox (answer permissions, questions, plans, proposed workers), agents,
chats, comms, usage, goals and backlogs, on the server running on your computer. It uses the same client
(`src/client`) and generated proxies as the window, over TCP. Turn remote access on in **Settings > Phone**
(it takes effect at once, and stays on), which also shows the computer's addresses, the 6-digit pairing PIN,
a "New pairing PIN" button and the phones connected (`App.remoteAccess`, `src/core/RemoteAccess`). From a
shell (applies when the server next starts): `orchestrator-server --remote-access on|off|status`,
`--new-pairing-code`; `orch-rtest remote on|off|status|new-code` switches a running server like the UI does.

While on, the server listens on port 7420 (setting `remote/port`; `--listen [addr:]port` for one run) and
answers LAN discovery on the same UDP port, so the app lists it under "On this network". The phone proves
it knows the PIN (HMAC over a per-connection challenge) without sending it; the PIN lives in
`~/.config/Orchestrator/remote-pairing-code` (mode 600). It is only typed once: the app remembers it and,
on launch, re-scans the local network to find the computer again (its address may have changed). The
traffic is not encrypted: use a network you trust, or a VPN such as Tailscale or WireGuard. A phone can
do what the window can, except quit the server.
Build and install instructions: [mobile/README.md](mobile/README.md). The app must be built from the same
source as the server (both check the interface hash).

## How it works

```
 orchestrator (QML window)                       orchestrator-server
   proxies: App, Agent, TranscriptModel, …  ◄──►   AppController + everything below
   (generated; a full local mirror)   $XDG_RUNTIME_DIR/orchestrator/server.sock
 QML UI ──► App (AppController) ──► Agent ─┬─ ClaudeAgent : claude -p --input-format stream-json --output-format stream-json
                                           │      stdin  ← user prompts, side-channel messages (injected mid-turn), control requests
                                           │      stdout → streamed text/thinking/tool events, can_use_tool permission prompts
                                           ├─ CmdAgent    : cmd -p --output-format json --resume <id> --mod orchestrator-mod.mjs
                                           │      one process per run; NDJSON events → transcript
                                           ├─ CursorAgent : agent -p --output-format stream-json --stream-partial-output --resume <id>
                                           │      one process per run; an orchestrator loads orch-bridge from the project's .cursor/mcp.json
                                           ├─ CodexAgent  : codex app-server (JSON-RPC over stdio, one process per agent)
                                           │      thread/start or thread/resume, then turn/start; team tools via MCP
                                           └─ OpenCodeAgent : opencode run --standalone --format json --session <id>
                                                  one process per run; OPENCODE_CONFIG_CONTENT injects orch-bridge as the MCP server "orchestrator"
            OrchestrationHub (QLocalServer, $XDG_RUNTIME_DIR/orchestrator/hub-<pid>.sock)
              ▲ Claude Code: `orch-bridge mcp` — stdio MCP server, passed per session via --mcp-config
              ▲ Cursor Agent orchestrator: the project's .cursor/mcp.json runs `orch-bridge mcp`; identity comes from the process environment
              ▲ Command Code: orchestrator-mod.mjs — registers the same tools, pushes messages
                with cmd.queueMessage({deliverAs: 'steer'}), routes permission prompts to the UI
              ▲ Codex: the same `orch-bridge mcp`, passed as an mcp_servers entry on the thread
```

- **Team tools** (served by the hub): orchestrators get `spawn_agent`, `wait_for_agents`, `get_agent_output`, `stop_agent`; every team member gets `send_message`, `ask` (blocks until answered), `reply`, `list_agents`.
- **Push, not poll.** Every message goes through `OrchestrationHub::post()`. If the recipient is blocked in `ask` / `wait_for_agents`, the message resolves that call. Otherwise it is pushed straight into the recipient's session: Claude Code injects stdin messages after the current tool result, and Command Code takes a steering message after the current tool batch. Cursor Agent can't take a message mid-run, so it stays queued until the next run (or resolves `wait_for_agents` if that call is blocking). An idle agent starts a new turn. A worker's end-of-turn report is forwarded to its orchestrator automatically. Messages to an agent the user has stopped are held until it is resumed.
- **Permissions.** Claude Code prompts arrive as `can_use_tool` control requests. Command Code runs with `--yolo`, and the mod gates edits/shell (modes `ask` / `accept-edits`) by asking the app. Both show up as permission cards in the UI. Claude Code can't switch to bypass live unless launched in it, so that switch relaunches the process with `--resume` on the same session. Workers inherit their orchestrator's mode.
- **Grabbing sessions.** `SessionScanner` finds interactive sessions via `~/.claude/sessions/<pid>.json` and `command-code` processes with a TTY, matched to their transcripts. *Take over* ends the terminal process (SIGTERM) and resumes the session in the app. *Fork* resumes a copy and leaves the original running. Recent transcripts can be resumed too.
- **Nothing global is modified.** MCP config, mod and prompts are passed per process (a Cursor orchestrator writes only that project's `.cursor/mcp.json` and `.cursor/cli.json`, plus its own approval id — not `~/.cursor/mcp.json`). Session-scoped variables from a parent Claude Code session (`CLAUDECODE`, `CLAUDE_CODE_SESSION_ID`, …) are stripped from agent environments.
- **Claude's entrypoint on the host.** Without basebox, a Claude Code the app starts in `-p` mode would reach the API tagged as an `sdk-cli`; `ClaudeProxy` runs every one behind `orch-bridge run` and a pass-through `BoxGateway` (the BoxGateway.h rewrite, credentials untouched) that sends the User-Agent and the messages entrypoint as the `cli` an interactive session sends. A launch that already names its own `ANTHROPIC_BASE_URL` is left alone.
- **basebox boxes** (`src/core/Boxes`, `BoxFs`, `BoxGateway`; with [basebox](../basebox) installed). Every agent runs
  in its project's basebox project box, never on the host: the box (its private home, the project folder, what you allowed
  it) is the project's trust domain, and the server stays on the host and controls the boxes. An agent's box is fixed when
  it is created and inherited by everything it causes (workers, side questions, titles, file summaries, git, its terminal);
  nothing an agent says or a box writes moves it. The helper and the builders, which work on the app, use the app's own
  private box `orchestrator`. Projects without a box get one from a dialog (the folder attached, no shared folders).
  - **Sealed.** Everything runs as `basebox project run <box> --net none …`: a network namespace of its own with only
    loopback, whatever the box allows your own terminal in it. `orch-bridge run` (copied, static, into the box's
    read-only service directory `/run/basebox/services/orchestrator`) relays a loopback port to the box's gateway socket
    there and starts the CLI with `ANTHROPIC_BASE_URL` and `HTTPS_PROXY` pointing at it. `BoxGateway` sends API requests on
    to the Anthropic API with your Claude OAuth token or Anthropic API key (Settings → Boxes, stored 0600 on the host).
    When no credential is saved, the gateway uses the host’s `ANTHROPIC_API_KEY` environment variable. Set it before
    starting Orchestrator (or its server). Local Claude launches also inherit this variable. Boxes
    only ever have a placeholder. Other destinations are CONNECT tunnels to the hosts allowed for that box, never this
    computer or the local network; refusals are listed with an Allow button.
  - **The hub per box.** Each box has its own hub socket in its service directory; a connection's box is the socket it
    came on, and only agents placed in that box may say hello there (never on the host socket). Messages, teams and
    workers stay within the box; changes that reach beyond it (experts, workflows, other projects, products, model
    settings, screen capture) always ask you, whatever the approval policy or bypass mode. Per box, "Work without asking"
    starts its agents in bypass mode.
  - **Files.** A box controls everything below its folders. The server reads them only through `BoxFs` (`openat2` with
    `RESOLVE_BENEATH`: no `..` or link out of the box, regular files only, never blocking on a FIFO, capped), runs git
    only inside the box (a repository it can write could make host git run anything), keeps worktrees of a box's
    repository inside it (`.orchestrator/worktrees/`, which ignores itself) and reads its agents' transcripts from the box's
    home. Paths agents give are as the box sees them.
  - For now only Claude Code runs in boxes (installed as basebox software `claude-code`, Settings → Boxes); the other
    engines, Grab of host sessions and host MCP servers are not available there.
- **Cursor Agent** loads MCP servers only from `~/.cursor/mcp.json` or the project's `.cursor/mcp.json` (there is no per-run MCP flag). An orchestrator writes a secret-free `orchestrator` entry in the project's `.cursor/mcp.json` (`${env:ORCH_SOCKET}`, `${env:ORCH_AGENT_ID}`, `${env:ORCH_TOKEN}`), approves that expanded server, and allow-lists `Mcp(orchestrator:*)` in the project's `.cursor/cli.json` (unioned with the global allow list, which is only read). The token stays in the process environment. Other Cursor sessions in that project don't have those variables, so the bridge does not serve them. Every Cursor session with the code index on (workers and standalone agents too) gets the same entry, started with its own variables, but is offered only the five code index tools, never team tools; their end-of-turn reports reach the orchestrator. A turn can't be interrupted: the orchestrator calls `wait_for_agents`, and anything that arrives meanwhile waits for the next run. `~/.cursor/mcp.json` is not modified. There are no permission prompts; the mode decides: `allowlist` (edits, only allow-listed shell commands, team tools allow-listed), `auto-review` (Cursor's classifier), `plan`, `force`. The app's instructions are sent ahead of a new chat's first prompt, since Cursor has no system-prompt flag. No effort setting (it is part of Cursor's model ids), no side questions or rewind, no compact.
- **Codex** is a long-lived `codex app-server` process. Turns, interrupts, steering, compact, rollback and permission approvals are JSON-RPC methods. The orchestrator MCP server is passed in the thread config, so a Codex agent can lead a team or be a worker. Modes map onto Codex approval and sandbox settings: `untrusted`, `on-failure`, `on-request`, `plan`, `bypass`. Effort is `low` / `medium` / `high` / `xhigh`. Conversation rewind uses `thread/rollback`; file rewind is not available. Recent sessions under `~/.codex/sessions` can be resumed. The CLI was not exercised here (no account yet).
- **OpenCode** (`opencode`) runs one process per turn: `opencode run --standalone --format json --thinking`, resuming with `--session <id>`. Every run gets a private server (so it never depends on a background session) and `OPENCODE_CONFIG_CONTENT` injects `orch-bridge mcp` as the MCP server `orchestrator`; its tools are named `mcp__orchestrator__<tool>`, as in Claude Code. Modes are `allow` (`--auto`) and `plan` (`--agent plan`). A message for a running turn waits for the next run, like Cursor Agent, but OpenCode still has the team tools. Free models (`*-free`, `big-pickle`) are marked **Free** in every model picker.
- The roster is saved (QSettings) and restored on start; agents come back stopped with their history and resume on demand.
- **Client/server split.** The window holds no core code: `App`, `Agent`, the models … are proxy classes that
  `orch-proxygen` generates from moc's description of the core classes (same names and API, so the QML is the
  same), backed by a mirror of the server's objects (`src/client`). The server (`src/server/ObjectServer`)
  serves any object reachable from the `AppController` generically by meta-object: properties are sent once,
  then whenever they change (coalesced, only what changed); other signals are forwarded; list models send
  their rows and every change (a streaming answer sends only the new text). Transcripts are fetched lazily
  but prefetched in the background, most recent first, so switching agents finds them already there. Reads
  are local; `void` methods are sent without waiting; methods that return something wait for the answer (a
  local-socket round trip; a few read-only queries are answered from a short-lived cache, and a few lookups
  from the mirror: `src/client/remote.json`); property writes (e.g. the current agent) show at once and the
  server confirms them. Both ends check an interface hash: the window starts the server it was built with
  when the running one is older or its binary was rebuilt (that one takes over live, see below), and every
  window reconnects in place — its proxies, and so the QML's references, survive, with a banner meanwhile.
- **Prompt-cache-stable sessions.** Tool definitions and the system prompt head every request's cached prefix, so
  nothing live goes into them (the backlog list comes from `list_backlogs`, usage from `usage_status`), and each
  conversation keeps the prompt, team tools and expert-skills snapshot it started with
  (`OrchestrationHub::sessionSystemPrompt`, saved under `<data>/prompt-prefixes/`). That matters most for Command Code,
  which runs a process per turn and fetches both on every run; Claude Code itself already keeps a resumed session's
  `--append-system-prompt`.
- **Code index** (`src/core/CodeIndex`, `CodeParse`, `CheapModel`). Agents working in a git project get five more tools
  from the hub: `code_search` (ranked definitions for a task: BM25 over names, paths, bodies and summaries, re-ranked by a
  personalised PageRank over the reference graph, with each hit's key lines inlined), `file_outline` (every definition
  of a file with its span, signature and one-liner), `find_references` (every line that uses a symbol, grouped by the
  enclosing definition; `direction: out` for what it uses; `depth` for the blast radius), `code_map` (directories,
  their main files, the most-referenced definitions; with a file, what it depends on and what depends on it; with a
  `query`, the files that make up a feature and how they connect) and `ask_files` (a cheap model reads files the agent hasn't loaded
  and answers its question; files it already read whole since its last compaction are answered with "it's in your
  context" and no model call). The structure is free: `CodeParse` extracts definitions, line spans, signatures,
  bare-name references (a function only where it is called, so a variable that shares its name isn't a use; no edges
  from code into tests or from C++ into QML) and imports without grammars (statement/brace scanning for C-family, JS/TS, QML, Go, Rust,
  Swift, Kotlin, Java, C#, PHP, shell; indentation for Python, `end` for Ruby/Lua; Markdown headings), off the main
  thread, from git's view of each work tree (worktrees get their own index), refreshed by a size/mtime check before
  queries and after agents' turns, cached under `<data>/code-index/` (nothing is written into the project).
  Summaries — a few sentences per file, one line per definition, and the 2–8 "crux" lines that search inlines, copied
  as text so they survive line drift — come from the cheap model chosen in Settings → Code index (Claude Code with its
  own system prompt replaced, ~600 tokens of overhead a call, or Command Code), several small files per call. The user
  starts them per project (Code map → Summarize); after that a file is summarized again automatically only when an
  agent's turn rewrote at least `codeIndex/bigChangePercent` (default 50%) of its lines since its summary, or created
  it (lines without letters or digits don't count). Smaller edits keep the summary; answers mark outdated ones.
  Vendored code (`third_party/`, `vendor/`, `external/`, `deps/`) is searchable but not summarized. A usage limit
  pauses summaries until the user resumes them; a call that fails outright (CLI missing or mid-update, API down) keeps
  its files queued and backs off (30 s … 15 min, one call at a time) instead of burning through the queue; a file the
  model's reply leaves out twice is listed as failed (Retry). The Code map shows what is running (files, elapsed time),
  progress, time left, errors and the latest results. The cheap model is told every word costs the reader tokens:
  summaries under ~60 words, one-liners under ~15, answers without preamble. Answers carry no savings note; each call is still tallied (chars / 4 of the whole files it points into, minus its own size, priced at the agent's input rate once its engine has reported prices). Totals per agent (inspector)
  and project (Code map, Settings) next to the cheap model's own spend. The tool descriptions and the prompt section
  are fixed text, so they don't disturb the prompt cache. The prompt section maps questions to tools (graft's
  "one call, the tool that fits"); a new conversation also starts with a ~2 KB `# Project map` (main directories and
  their most-used files, from the index, frozen with the rest of its prompt); and the five tools carry
  `_meta["anthropic/alwaysLoad"]`, so Claude Code never defers them behind ToolSearch (agents skipped deferred tools
  and grepped instead). `orch-itest codeuse <work tree> [model] [question]` asks an agent a plain question and prints
  which tools it reached for. **Code map** (sidebar Library, project menu, palette): the
  project's files as a graph — directories as circles, dots sized by how many files use them, lines for references and
  imports — with search, and per file its summary, definitions, imports, uses and users.
- **Search all chats** (Ctrl+Shift+F, sidebar, palette). One call to the server searches every agent's transcript (case-insensitive; this project or all projects), returns hits grouped by agent with a highlighted snippet and the turn, capped at 200; clicking a hit opens that agent scrolled to the row.
- **Cost dashboard** (sidebar Library, palette, Mission Control). The server appends every agent turn's cost and tokens to a ledger that outlives agents and restarts (400 days kept). The page shows today / 7 days / 30 days / all time for this project or all projects: spend, tokens, turns, a per-day chart, breakdowns by project, engine and model, and the top agents. Only Claude reports USD; Command Code, Cursor and Codex show as "tokens only" and are never priced. Goals and backlogs show what they spent; Settings has an optional daily spend alert (one notification and a Mission Control banner; agents keep running).
- **Client API** (`src/core/ClientApi`, protocol: [../heoagent/PROTOCOL.md](../heoagent/PROTOCOL.md)). Programs outside the app
  (heoagent first) run agents through the server: JSON lines over `$XDG_RUNTIME_DIR/orchestrator/client.sock` (0600; the
  server opens it, `--demo` and private servers don't) and, per basebox box, `client.sock` in the box's service directory.
  A connection's scope is its socket: a box's programs see their box's projects (others by name only), run sessions in
  its folders and Claude Code only, and read only its agents. `create_session` makes an ordinary standalone agent owned
  by the client's stable id, with the client's tools and prompt saved with the roster and frozen in its session prefix;
  the hub offers those tools next to its own (orch-bridge MCP, the Command Code mod) and routes calls to the client as
  `tool_call` events (no client connected: the agent is told at once). `spawn` starts a task agent or orchestrator the
  client watches (`turn_finished`, a second one with `teamBusy: false` when an orchestrator's team goes idle). From a box,
  `spawn` outside it asks you first (approval category `client-spawn`, never answered by a bypass mode nor by the box).
- **Live handover between instances.** Starting the app while another instance runs (e.g. a newer build) takes over everything without a restart: the running instance answers its blocking tool calls, saves, and passes its state plus the open pipes of every agent process and every hub connection over `$XDG_RUNTIME_DIR/orchestrator/control.sock` (SCM_RIGHTS), then exits on the spot; the new one adopts them, so sessions keep running mid-turn, permission prompts stay open, and the prompt cache is untouched. If the two builds' handover protocol differs, the old one quits normally instead and the new one resumes every session. Servers do this (the window starts a newer one when it finds an older
  server — or the single-process app of earlier versions, whose sessions, settings and data carry over), so a
  rebuilt server takes over without the agents noticing and open windows reconnect. `--no-takeover` starts
  alongside instead; `--demo` / `--screenshot` runs never take over (demo: a private server that ends with the
  window; screenshots: the running server if any, else a private one).

## Layout

| Path | What |
|---|---|
| `src/core/` | integration layer: agents, models, hub, session scanner |
| `src/core/CodeIndex.*`, `CodeParse.*`, `CheapModel.*` | the code index: structure extraction, ranking, agent tools, summaries and one-shot cheap-model calls; `qml/codeindex/` is the Code map page |
| `src/core/UsageLedger.*` | the usage ledger: append-only JSONL of every agent turn's cost/tokens and its aggregation for the Cost page (`qml/cost/`) |
| `src/bridge/bridge_main.cpp` | `orch-bridge`, the stdio↔socket MCP relay (plain POSIX) |
| `resources/integration/orchestrator-mod.mjs` | Command Code mod (embedded; written to the runtime dir at start) |
| `src/server/` | `orchestrator-server`: runs the core, `ObjectServer` serves it to windows |
| `src/remote/Wire.*` | the wire protocol (framing, messages, value types) |
| `src/client/` | the window's side: `RemoteClient` (connection + mirror), proxy base classes, local answers (`LocalImpl.cpp`), `Backend` (QML singleton: find / start / replace the server, reconnect) |
| `tools/proxygen/` | `orch-proxygen`: generates the proxies (`build/remote_gen/RemoteTypes.*`) and the interface hash from the core's moc data |
| `src/ui/`, `qml/`, `assets/` | front end |
| `mobile/` | the Android app (own CMake project; `Link`: pairing, connection; `Store.qml`: server data or demo data) |
| `tests/itest.cpp` | headless integration driver (`orch-itest`) |
| `tests/unit/` | QtTest unit tests, run by `ctest` (`tst_app` drives the hub over its socket; no CLI is started) |
| `tests/remote/` | `tst_remote` (ctest: the window's mirror of a demo server) and `orch-rtest`, a headless client for live tests |

## Integration tests (live, cheap models only)

`orch-itest` drives real sessions headlessly and auto-approves permissions. Tests pin `haiku` (Claude Code), the free `stealth/space-bunny-alpha` (Command Code) and `gemini-3.7-flash-low` (Cursor Agent).

```sh
./build/orch-itest cc      /tmp/t1               # permissions + mid-turn injection
./build/orch-itest cmd     /tmp/t2               # mod permissions + steering + resume
./build/orch-itest orch    /tmp/t3 claude cmd    # orchestrator ⇄ worker ask/reply/report
./build/orch-itest orch    /tmp/t4 cmd claude nowait   # idle orchestrator woken by pushes
./build/orch-itest native  /tmp/t5 claude|cmd    # titles, slash commands, usage, compact
./build/orch-itest askuser /tmp/t6               # answering AskUserQuestion
./build/orch-itest restore /tmp/t1               # roster restore + resume (after `cc`)
./build/orch-itest grab    <dir> takeover|fork   # take over a terminal session in <dir>
./build/orch-itest scan    /tmp/t7               # list grab-able sessions
./build/orch-itest rewind  /tmp/t8 claude|cmd     # change a file twice, rewind code + conversation
./build/orch-itest housekeeping /tmp/t9           # per-project defaults + merged worktree cleanup (no model calls)
./build/orch-itest cmdusage /tmp/t10              # read Command Code /usage in a hidden terminal (no model calls)
./build/orch-itest commssave /tmp/t11 && ./build/orch-itest commsload /tmp/t11   # comms feed across restarts
./build/orch-itest quitmid /tmp/t12 && ./build/orch-itest resumeall /tmp/t12 [each|send]  # quit mid-task, then Resume all / each agent's Resume / a message
./build/orch-itest goalquit /tmp/t13 && ./build/orch-itest goalresume /tmp/t13   # a goal carries on after a restart
./build/orch-itest goalpar /tmp/t14 claude|cmd    # parallel-blocks goal: lead + fresh workers per todo (cache report)
./build/orch-itest automode /tmp/t15              # Claude auto permission mode (uses Sonnet: Haiku doesn't support it) + Haiku fallback
./build/orch-itest poweroff /tmp/t16              # power off when finished — dry run (never powers off; --demo is always a dry run too)
./build/orch-itest bypass /tmp/t17 claude|cmd     # switch a running chat to bypass / yolo mid-turn (CC: relaunch on the same session, cache check)
./build/orch-itest inherit /tmp/t18               # workers inherit / follow the orchestrator's permission mode (no model calls)
./build/orch-itest cursor /tmp/t19                # Cursor Agent: edit + shell, a message queued mid-run, resume, transcript reload
./build/orch-itest cursorworker /tmp/t20          # Claude orchestrator spawning a Cursor Agent worker
./build/orch-itest clear /tmp/t21 claude|cmd|cursor   # /clear settles at once and starts a new session
./build/orch-itest prefixcache /tmp/t24 backlog|context [load] [cmd]   # backlogs / project context change mid-conversation: next turn still reads it all from cache
./build/orch-itest codeindex /tmp/t25 [claude|cmd] [model]   # summaries by the cheap model, then a Haiku agent using code_search / ask_files (savings, spend)
# live handover (isolated runtime dir): agents mid-task in A, taken over by B (optionally via a relay that hands over again)
export XDG_RUNTIME_DIR=$(mktemp -d) XDG_DATA_HOME=$(mktemp -d)
./build/orch-itest handover-a /tmp/t22 &           # wait until it shows two pending prompts, then:
./build/orch-itest handover-b /tmp/t22             # (or handover-relay /tmp/t22 & first, then handover-b)
```

Client/server: `orch-rtest` is a headless window (the same proxies) for a running server —
`status`, `approve` (pending prompts), `wait` (until no agent is busy, approving prompts), `create <engine> <model> <cwd> <prompt>`,
`send <agent> <text>`, `setting <key>`, `quit`; `--server <socket>` (default: the user's). E.g. importing a live
single-process instance (isolated runtime / data / config dirs as above):

```sh
./build/orch-itest handover-a /tmp/t23 &   # agents mid-task in the current core, prompts pending
./build/orchestrator &                     # starts orchestrator-server, which takes them over live
./build/orch-rtest wait --timeout 240      # approves the prompts through the new server; all finish in their sessions
```

`ORCH_REMOTE_STATS=1 ./build/orchestrator` prints the window's blocking calls on exit (count / time per method);
`ORCH_REMOTE_TRACE=1` logs every message from the server.

Other scenarios (`btw`, `context`, `wfbuild`, `worktree`, `branches`, `policy`, `confirm`, `backlog`, `backlogpropose`, `aiexpert`, `dispatch`,
`helper`, `efforts`, `effortrestart`, `goal`, `agile`, `usage`, `load`) are listed in `tests/itest.cpp`.

UI smoke check (no screenshots needed): `QT_QPA_PLATFORM=offscreen ./build/orchestrator --demo --view <name>` opens a
screen or dialog (`--view` names are listed in `qml/Main.qml`); QML errors go to stderr.

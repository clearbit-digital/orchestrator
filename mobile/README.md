# Orchestrator for Android

Phone and tablet front end for Orchestrator. Your agents keep running on the computer, in
`orchestrator-server`; this app mirrors that server over the network and lets you answer the agents. It is a
separate CMake project that builds for Android without the desktop app's dependencies (libvterm, DBus). It
compiles the desktop window's client (`src/client`, `src/remote`) and the proxies `orch-proxygen` generates
in a desktop build, so it shows the same `App`, `Agent` and `TranscriptModel`.

## Connecting

1. On the computer, turn on Settings > Phone > Remote access. The tab shows the computer's addresses, the
   port (7420) and the 6-digit pairing PIN. (From a shell: `orchestrator-server --remote-access on`, which
   applies when Orchestrator next starts, and prints the same details.)
2. In the app, pick the computer under "On this network" (LAN discovery, UDP broadcast on port 7420) or type
   its address, enter the PIN and tap Connect. That is the only time you type the PIN: the app remembers it,
   reconnects by itself when the network or the server goes away for a while (a banner says so; the last state
   stays on screen), and re-scans on launch to find the computer even if its address changed.

The phone proves it knows the PIN without sending it. The traffic itself is not encrypted, so use a network
you trust, or a VPN such as Tailscale (type the computer's Tailscale address; discovery only covers the local
network). "Try it with sample data" (or `--demo`) shows built-in sample data instead of a server.

The app and the server must come from the same source: the server refuses a client whose interface hash
differs ("different version of Orchestrator"). Rebuild and reinstall the app after changing the core's
QML-facing API.

## Layout

| Width | Navigation | Agents |
|---|---|---|
| < 600 dp (phones) | bottom navigation | chat opens full screen |
| 600–900 dp (tablet portrait, small foldables) | navigation rail | chat opens full screen |
| ≥ 900 dp (tablet landscape, phone landscape, unfolded) | navigation rail | agent list and chat side by side |

- **Inbox:** everything waiting on you, answerable where it appears: permission requests (Allow / Deny),
  Claude's questions (AskUserQuestion), questions between agents, plans, proposed workers (tick, change model
  or effort, accept), and app-change approvals. Answers are sent when the snackbar's Undo has gone (about 4 s)
  or when the app goes to the background. Also shows headline stats, agents to resume, requests waiting in
  other projects, and agents that just finished.
- **Agents:** team tree per project, with filters (Needs you / Working / Idle / Stopped). Tap to open,
  long-press for actions. The New agent button opens a sheet.
- **Chat:** the live transcript (markdown, tool calls you can expand, side-channel messages, inline permission,
  plan and question cards). The composer has permission-mode, model and effort chips, `+` for attachments (gallery / file picker, uploaded to the computer; `@` suggests project files) and
  slash commands, and steers mid-turn while the agent is working.
- **Comms:** messages between agents. Answer open questions inline, or message any agent.
- **More:** connection, usage, Goals, Backlogs, Settings, and the rest of the desktop's screens:
  Workflows, Experts and Products (read only: tap to expand; editing and running them stays on the
  computer), Grab a terminal session and Recent sessions (take over, fork or resume a Claude / Command Code
  session from the computer into the app) and Ask Orchestrator (the help agent, opened as a chat). Screenshots
  are files on the computer, which the phone can't fetch yet, so that row only says so.

## Code

- `src/Link.*`: QML singleton `Link`. Pairing (host, port, 6-digit PIN and the computer's name, kept in
  QSettings), connecting in the background (`RemoteClient::connectToHost`), reconnecting with back-off,
  discovery (on launch too: a matching name lets a changed address fix itself), app lifecycle.
- `qml/Store.qml`: what every screen reads and does. With a server it builds its lists from `Link.app`
  (the `AppController` proxy) and calls the server; in demo mode it uses `qml/Mock.qml`. Lists are only
  replaced when their contents change, so views keep their scroll position while agents stream.
- `qml/pages/ConnectPage.qml`: the pairing screen.
- `qml/transcript/TxDelegate.qml` renders `TranscriptModel` rows (the sample transcripts have the same roles).

Calls that return something (creating an agent, the model lists) wait for the server's answer on the UI
thread, like in the desktop window; everything else is sent without waiting.

## Build and preview on the desktop

The desktop build has to exist first: the app compiles its generated proxies (`build/remote_gen`).

```sh
cmake --preset release && cmake --build build                     # the desktop app (and remote_gen)
cmake -S mobile -B build-mobile -G Ninja && cmake --build build-mobile
./build-mobile/orchestrator-mobile                                 # 412×915 phone window; pairing screen
./build-mobile/orchestrator-mobile --demo --size 1280x800          # sample data, tablet landscape (split view)
./build-mobile/orchestrator-mobile --server 127.0.0.1:7420 --code 482913   # pair from the command line
```

Testing options: `--demo`, `--server host[:port] --code <PIN>`, `--tab inbox|agents|comms|more`,
`--agent <id>` (demo: `a1`…`a11`), `--page goals|backlogs|settings|grab|recent|workflows|experts|products`,
`--sheet project|new|menu|details|team|usage|mode|model|effort|attach|power`, `--screenshot out.png` (saves
after `--delay` ms, then exits) and `--script harness.qml` (a QML object with a `win` property that drives the
live UI). For headless runs, set `QT_QPA_PLATFORM=offscreen`. Point `ORCH_REMOTE_GEN_DIR` at another desktop
build's `remote_gen` if yours isn't in `build/`.

To try it against a real server without touching your running instance, start a second server with its own
runtime and data directories and remote access on another port:

```sh
XDG_RUNTIME_DIR=/tmp/orch-rt XDG_DATA_HOME=/tmp/orch-data XDG_CONFIG_HOME=/tmp/orch-cfg \
    ./build/orchestrator-server --no-takeover --listen 127.0.0.1:7421
XDG_CONFIG_HOME=/tmp/orch-cfg ./build/orchestrator-server --remote-access status   # its pairing PIN
```

## Android

You need Qt for Android (arm64-v8a, the same Qt version as the host), the Android SDK and NDK, and JDK 17+.

```sh
~/Qt/6.11.2/android_arm64_v8a/bin/qt-cmake -S mobile -B build-android -G Ninja \
    -DQT_HOST_PATH=/usr -DANDROID_SDK_ROOT=/opt/android-sdk -DANDROID_NDK_ROOT=<ndk> \
    -DORCH_REMOTE_GEN_DIR=$PWD/build/remote_gen
cmake --build build-android --target apk
adb install build-android/android-build/build/outputs/apk/debug/android-build-debug.apk
```

`mobile/build-android.sh` does the whole release path: configures with `qt-cmake` (Release),
builds the `apk` target, zipaligns and signs it with `~/.android/orchestrator-release.jks` (alias
`orchestrator`, password from `~/.android/orchestrator-release.pass`), then installs and launches it
on the connected device. Paths, keystore and package are all overridable by environment variable
(`QT_ANDROID_DIR`, `ORCH_ANDROID_SDK`, `ORCH_ANDROID_KEYSTORE`, `ORCH_ANDROID_KEY_ALIAS`, …). If the
signed release build can't replace an installed build signed with another key, it says so and
suggests `adb uninstall dev.orchestrator.mobile`; pass `ORCH_ANDROID_UNINSTALL=1` to do that
automatically (this clears the app's stored pairing).

The app draws edge to edge (`Qt.ExpandedClientAreaHint` + `SafeArea` margins) and uses a dark color
scheme, so the system bar icons are light. Back closes the open sheet, then the current page, then
returns to the Inbox. Qt's default manifest is used (no custom icon yet); Qt Network adds the INTERNET and
ACCESS_NETWORK_STATE permissions. Raw TCP isn't affected by Android's cleartext-HTTP policy.

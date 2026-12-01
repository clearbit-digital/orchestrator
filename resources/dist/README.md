# Orchestrator — runnable bundle

Refreshed by every build of `build/` (`cmake/dist.cmake`; this text: `resources/dist/README.md`).

Keep the whole folder together; the binaries look for the server, the bridge and the QML module
in their own directory.

- `orchestrator` — the UI window. Start this.
- `orchestrator-server` — the backend (agents, sessions, hub). The window starts it from
  this same folder, so it must sit next to `orchestrator`; closing the window leaves it running.
- `orch-bridge` — the MCP relay the agents launch. Also found next to the binaries.
- `Orchestrator/` — the QML module the window loads at startup (its `qmldir` and `qml/`). Required.
- `orchestrator.desktop`, `orchestrator.svg` — for installing a launcher entry (optional).

## Run

```sh
./orchestrator
```

Useful flags: `--demo` (sample data, nothing saved), `--view mission|agent|settings`,
`--screenshot out.png --delay 2000` (grab and exit), `--zoom <factor>`.

## Requirements

Uses the system Qt 6.8+ (Core, Gui, Qml, Quick, QuickControls2, Network, Svg, Concurrent, DBus)
and `libvterm.so.0` — the same dependencies the build tree has. To run on a machine without Qt
installed, bundle those libraries and Qt's QML modules too (not done here).

State is created on first run, not shipped: `~/.config/Orchestrator/` (settings and
`remote-pairing-code`) and the XDG data/runtime directories.

## Version match

This bundle is from the same build as `build/` (interface hash `@ORCH_INTERFACE_HASH@`), so it matches a
phone that was built against the same source. The window and its server also check the hash against
each other; a phone built against a different source reports "a different version of Orchestrator".

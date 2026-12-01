# agentkit

The part of Orchestrator and heoagent that drives agent CLIs, as a Qt static library (`Qt6::Core`, `Qt6::Network`) with no
dependency on either app. Use it with `add_subdirectory(<path>/agentkit)` and link `agentkit`.

| | |
|---|---|
| `EngineSession` / `ClaudeSession` | one conversation with an agent CLI run as a child process: `send`, `interrupt`, `stop`, `respondPermission`, `answerQuestion`; the transcript comes out as JSON rows (`RowLog`) and the state as a map. Claude Code, and Ollama as Claude Code on a local model, so far (`EngineSession::create`); Codex and Cursor Agent are to come on the same interface. |
| `ToolHub` | serves an app's own tools to the CLI as an MCP server on 127.0.0.1 (streamable HTTP); one URL per session, each `tools/call` is a callback |
| `Credentials` | keys/tokens in 0600 files, mapped to the environment variables each CLI signs in with |
| `EngineCatalog` | the engines, their models, efforts and permission modes, and finding the CLI on PATH |
| `AgentProcess`, `AgentRuntime`, `ToolText` | process wrapper (also adoptable across a live handover), private runtime files, how tool calls read in a UI |

Orchestrator uses `AgentProcess`, `AgentRuntime` and `ToolText` today (through `AgentUtil.h`); moving its own agents onto the
sessions is future work. Tests: `cmake -S agentkit -B build && cmake --build build && ctest --test-dir build` (a stand-in
`claude` in `tests/fake_claude.py`).

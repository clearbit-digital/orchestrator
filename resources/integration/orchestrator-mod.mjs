// Orchestrator ⇄ Command Code bridge.
//
// Loaded per session by the Orchestrator app (`cmd --mod <this file>`); it is
// never installed into the user's Command Code config. It connects to the
// app's local socket (ORCH_SOCKET) and:
//   • registers the orchestration tools the app exposes for this agent
//     (spawn_agent, send_message, ask, reply, …),
//   • injects side-channel messages pushed by the app straight into the
//     running agent loop (steering — delivered after the current tool batch),
//   • routes permission prompts for mutating tools to the app's UI.
import net from 'node:net';

// Gating is an allow-list: in "ask" mode every tool except these needs approval;
// in "accept-edits" mode file edits are allowed too. Unknown/new tools are gated.
const READ_ONLY_TOOLS = new Set([
	'read_file', 'read_directory', 'glob', 'grep', 'web_search', 'web_fetch', 'vision', 'get_diagnostics',
	'todo_write', 'task_create', 'task_get', 'task_list', 'task_update', 'task_output', 'agent_output',
	'shell_output', 'shell_tasks', 'monitor_events', 'activate_skill', 'read_taste_file', 'plan_review',
	'cron_list', 'ask_user_question', 'enter_plan_mode', 'exit_plan_mode',
]);
const EDIT_TOOLS = new Set(['edit_file', 'write_file', 'edit_taste_file', 'write_taste_file']);

// The text blocks of a message, trimmed.
function textBlocks(msg) {
	if (!msg) return [];
	const c = msg.content;
	if (typeof c === 'string') return [c.trim()];
	if (Array.isArray(c)) return c.filter(b => b && b.type === 'text').map(b => String(b.text ?? '').trim());
	return [];
}

export default async function (cmd) {
	const sockPath = process.env.ORCH_SOCKET;
	const agentId = process.env.ORCH_AGENT_ID;
	const token = process.env.ORCH_TOKEN ?? '';
	if (!sockPath || !agentId) return;

	let sock;
	let buf = '';
	let seq = 0;
	let runEnded = false;
	const pending = new Map(); // request id -> resolve
	const queued = new Map(); // side-channel msgId -> text (handed to the steering queue, not yet in context)
	// The app passes the mode in the environment too, so gating works even if the socket fails.
	// Without one, fail closed: ask for everything.
	let mode = process.env.ORCH_PERMISSION_MODE || 'ask';
	const launchMode = mode; // Command Code only enforces plan mode when the run was launched with --plan
	const ownTools = new Set();
	let compactAfterRun = process.env.ORCH_COMPACT === '1';
	// A side question ("btw") run on the session: the same tools and system prompt as its runs, so the prompt cache
	// holds, but no tool may run and the app doesn't treat this as the agent's connection.
	const btw = process.env.ORCH_BTW === '1';

	const send = obj => {
		try {
			if (sock && !sock.destroyed) sock.write(JSON.stringify(obj) + '\n');
		} catch {}
	};
	// The socket is unref'd so it never keeps a finished run alive — but while we
	// are waiting on the app (permission answer, blocking ask/wait) it must hold
	// the event loop open, or Node would exit mid-run.
	const holdOpen = () => {
		if (!sock || sock.destroyed) return;
		if (pending.size > 0) sock.ref();
		else sock.unref();
	};
	const request = obj => {
		const id = ++seq;
		const promise = new Promise(resolve =>
			pending.set(id, msg => {
				resolve(msg);
				queueMicrotask(holdOpen);
			}),
		);
		holdOpen();
		send({...obj, id});
		return {id, promise};
	};

	const onLine = line => {
		let msg;
		try {
			msg = JSON.parse(line);
		} catch {
			return;
		}
		if (msg.type === 'response') {
			const resolve = pending.get(msg.id);
			if (resolve) {
				pending.delete(msg.id);
				resolve(msg);
			}
			return;
		}
		if (msg.type === 'compact') {
			compactAfterRun = true;
			return;
		}
		if (msg.type === 'mode') {
			mode = msg.permissionMode ?? mode;
			return;
		}
		if (msg.type === 'deliver') {
			if (runEnded) {
				send({type: 'rejected', msgIds: [msg.msgId]});
				return;
			}
			queued.set(msg.msgId, String(msg.text ?? ''));
			cmd.queueMessage({content: String(msg.text ?? ''), deliverAs: 'steer'});
			send({type: 'queued', msgIds: [msg.msgId]});
		}
	};

	const connected = await new Promise(resolve => {
		sock = net.createConnection(sockPath);
		sock.setEncoding('utf8');
		sock.once('connect', () => resolve(true));
		// Keep a listener for the socket's whole life: an 'error' without one throws and kills the run.
		// ('close' follows every error and fails whatever is pending.)
		sock.on('error', () => resolve(false));
		sock.on('data', chunk => {
			buf += chunk;
			let nl;
			while ((nl = buf.indexOf('\n')) >= 0) {
				const line = buf.slice(0, nl).trim();
				buf = buf.slice(nl + 1);
				if (line) onLine(line);
			}
		});
		sock.on('close', () => {
			for (const resolve of pending.values()) resolve({ok: false, text: 'Orchestrator app disconnected', allow: false});
			pending.clear();
		});
	});
	let hello = {ok: false};
	if (connected) {
		// Never keep the headless process alive just for this socket.
		sock.unref();
		hello = await request({type: 'hello', client: btw ? 'btw' : 'mod', agentId, token, pid: process.pid}).promise;
	}
	const appReachable = connected && !!hello.ok;
	if (!appReachable)
		cmd.ui.notify('Orchestrator app not reachable — team tools disabled; tools that need approval are blocked', 'warning');

	mode = hello.permissionMode ?? mode;
	const needsApproval = name => {
		if (ownTools.has(name) || READ_ONLY_TOOLS.has(name)) return false;
		if (mode === 'yolo') return false;
		if (mode === 'plan') return launchMode !== 'plan'; // plan is enforced by Command Code when launched with --plan
		if (mode === 'accept-edits') return !EDIT_TOOLS.has(name);
		return true; // ask, and any mode we don't know
	};

	for (const tool of appReachable ? (hello.tools ?? []) : []) {
		ownTools.add(tool.name);
		cmd.addTool({
			schema: {name: tool.name, description: tool.description, input_schema: tool.input_schema},
			readOnly: !!tool.readOnly,
			run: async ({input, signal}) => {
				const {id, promise} = request({type: 'call', tool: tool.name, args: input ?? {}});
				const onAbort = () => {
					send({type: 'cancel', callId: id});
					// Resolve locally right away so the interrupted run can wind down.
					const resolve = pending.get(id);
					if (resolve) {
						pending.delete(id);
						resolve({ok: false, text: 'Cancelled'});
					}
				};
				signal?.addEventListener?.('abort', onAbort, {once: true});
				const res = await promise;
				signal?.removeEventListener?.('abort', onAbort);
				return res.ok ? {ok: true, content: [{type: 'text', text: String(res.text ?? '')}]} : {ok: false, error: String(res.text ?? 'failed')};
			},
		});
	}

	// A queued message counts as delivered once a recent user message has it as one of its text
	// blocks. Short texts ("ok", "stop") must match a block exactly, or they would match anything.
	const markConsumed = state => {
		if (!queued.size || !state?.messages) return;
		const recent = state.messages.slice(-12).filter(m => m && m.role === 'user').flatMap(textBlocks);
		const consumed = [];
		for (const [id, text] of queued) {
			const needle = text.trim();
			if (recent.some(t => t === needle || (needle.length >= 24 && t.includes(needle)))) consumed.push(id);
		}
		for (const id of consumed) queued.delete(id);
		if (consumed.length) send({type: 'consumed', msgIds: consumed});
	};

	cmd.hooks({
		appendSystemPrompt: async () => hello.systemPrompt || undefined,
		beforeToolCall: async ({toolCallId, toolName, input}) => {
			if (btw) return {block: true, additionalContext: 'This is a side question: answer from what you already know, without tools.'};
			if (!needsApproval(toolName)) return undefined;
			if (!appReachable)
				return {block: true, additionalContext: 'Blocked: this tool needs the user\'s approval, but the Orchestrator app is unreachable.'};
			const res = await request({type: 'permission', toolCallId, tool: toolName, input}).promise;
			if (res.allow) return res.input ? {input: res.input} : undefined;
			return {block: true, additionalContext: res.message || 'The user denied this tool call.'};
		},
		onTurnStart: async ({state}) => {
			markConsumed(state);
			return state;
		},
		onTurnEnd: async ({state}) => {
			markConsumed(state);
			return state;
		},
		onRunEnd: async e => {
			markConsumed(e?.state);
			runEnded = true;
			if (queued.size) send({type: 'unconsumed', msgIds: [...queued.keys()]});
			queued.clear();
			if (compactAfterRun) {
				compactAfterRun = false;
				sock?.ref();
				try {
					await cmd.sessions.compact();
					send({type: 'compacted', ok: true});
				} catch (err) {
					send({type: 'compacted', ok: false, error: String(err?.message ?? err)});
				}
				sock?.unref();
			}
		},
	});
}

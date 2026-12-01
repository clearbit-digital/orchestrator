pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Standalone harness for qml/experts, qml/backlogs, qml/gallery and qml/products (not used by the app).
// Load it as the root object (initial properties: scene, startZoom) with --demo data and a throwaway
// XDG_DATA_HOME / XDG_CONFIG_HOME: it seeds sample experts, backlogs, products and screenshots.
// Scenes: experts-empty | experts | experts-skills | experts-ai | backlogs-empty | backlogs | backlogs-new |
//         backlogs-propose | backlogs-item | screenshots-empty | screenshots | lightbox | ask-shots |
//         products-empty | products | product-editor | dispatch | dispatch-chip
ApplicationWindow {
    id: win
    property string scene: "experts"
    property real startZoom: 1
    width: 1440
    height: 900
    visible: true
    color: Theme.bg
    title: "UI3 gallery — " + scene
    font.family: Theme.fontSans
    font.pixelSize: 13

    readonly property string home: App.homePath()
    readonly property string acme: home + "/projects/acme-web"
    readonly property string game: home + "/projects/forest-game"
    readonly property bool isEmptyScene: scene.endsWith("-empty")
    readonly property string section: scene.split("-")[0] === "lightbox" || scene === "ask-shots" ? "screenshots"
                                    : scene === "goal-panel" ? "goalpanel"
                                    : scene.startsWith("dispatch") || scene === "product-editor" ? "products"
                                    : scene.split("-")[0]

    function agentNamed(n) {
        for (let i = 0; i < App.agents.count; ++i)
            if (App.agents.at(i).name === n) return App.agents.at(i)
        return null
    }

    // ---- sample data (only ever written to the harness' own data dir) --------------------------
    // Guard: only touch a throwaway data dir (shot3.sh points XDG_DATA_HOME into the scratchpad).
    readonly property bool sandboxed: App.workspace.screenshotDir(home + "/x").indexOf("/scratchpad/") >= 0
    function wipe() {
        // the lists are live views of the C++ property: snapshot the ids before deleting
        for (const id of App.workspace.experts.map(e => e.id)) App.workspace.deleteExpert(id)
        for (const id of App.backlogs.backlogs.map(b => b.id)) App.backlogs.deleteBacklog(id)
        for (const id of App.workspace.products.map(p => p.id)) App.workspace.deleteProduct(id)
    }
    property var ids: ({})
    function seedExperts() {
        App.setFavouriteModels("claude", ["opus", "sonnet", "haiku"])
        App.setFavouriteModels("cmd", ["deepseek/deepseek-v4-pro", "moonshotai/kimi-k3"])
        App.setModelTier("claude", "opus", "god")
        App.setModelTier("claude", "sonnet", "great")
        App.setModelTier("claude", "haiku", "ok")
        App.setModelTier("cmd", "deepseek/deepseek-v4-pro", "great")
        App.setModelTier("cmd", "moonshotai/kimi-k3", "medium")
        App.setModelTier("cmd", "deepseek/deepseek-v4-flash", "bad")
        const out = {}
        out.prop = App.workspace.saveExpert({
            name: "Low-poly prop modeller", description: "Builds stylised low-poly props in Blender and exports .glb into assets/models",
            isolation: "worktree",
            prompt: "You are a **3D prop artist** who works in Blender through its Python API (`blender --background --python`).\n\n"
                  + "## What you produce\n- One `.glb` per prop in `assets/models/props/`, named `snake_case`\n- A 512×512 preview render next to it (`<name>.png`)\n\n"
                  + "## Conventions\n- Low-poly: under **1,500 triangles**, flat shading, one material using the shared palette texture\n"
                  + "- Origin at the base centre, +Y up, real-world scale (1 unit = 1 m)\n\n## Definition of done\n- The prop loads in `tools/glb-check` without warnings\n- The preview render is committed",
            skills: [
                { name: "blender-modelling", description: "Use when modelling a prop from a brief with Blender's Python API",
                  body: "## Workflow\n1. Block out with primitives (`bpy.ops.mesh.primitive_*`)\n2. Bevel silhouette edges only\n3. Apply all transforms: `bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)`\n4. Decimate to the triangle budget\n\n```python\nimport bpy\nbpy.ops.object.select_all(action='SELECT')\n```" },
                { name: "glb-export", description: "Use when exporting a finished prop to .glb for the game",
                  body: "Export with `bpy.ops.export_scene.gltf(filepath=..., export_format='GLB', export_apply=True)`.\nThen run `tools/glb-check <file>` and fix every warning." },
                { name: "prop-review", description: "Use before reporting a prop as done",
                  body: "- [ ] Triangle count under budget\n- [ ] Palette material only\n- [ ] Preview render saved\n- [ ] Screenshot saved to the gallery" }
            ]
        })
        out.tex = App.workspace.saveExpert({
            name: "Texture enhancer", description: "Upscales and cleans textures in assets/textures, keeping names and formats",
            isolation: "",
            prompt: "You improve game textures without changing how they're referenced.\n\n- Keep file names, formats and dimensions powers of two\n- Never touch `assets/textures/ui/`",
            skills: [
                { name: "upscale-textures", description: "Use when a texture is blurry or below 1024px", body: "Run `tools/upscale.sh <file> 2x` and compare side by side." },
                { name: "pbr-maps", description: "Use when a material is missing normal or roughness maps", body: "Generate maps with `materialize-cli`." }
            ]
        })
        out.tests = App.workspace.saveExpert({
            name: "Test writer", description: "Adds focused unit tests for one module at a time and runs them",
            isolation: "",
            prompt: "Write focused, fast unit tests. Run `pnpm test -- --run <file>` before reporting.",
            skills: [{ name: "vitest-patterns", description: "Use when writing Vitest tests", body: "Prefer `describe.each` for tables." }]
        })
        out.sec = App.workspace.saveExpert({
            name: "Security reviewer", description: "Reviews one area for auth, injection and secrets issues — read-only",
            isolation: "",
            prompt: "Review only. Report findings with file:line, severity and a suggested fix.",
            skills: [
                { name: "owasp-checklist", description: "Use when reviewing web endpoints", body: "Check authn, authz, input validation, output encoding." },
                { name: "secrets-scan", description: "Use when a change touches config or env files", body: "Run `gitleaks detect --no-git`." },
                { name: "dependency-audit", description: "Use when package manifests change", body: "Run `pnpm audit --prod`." }
            ]
        })
        out.notes = App.workspace.saveExpert({
            name: "Release notes writer", description: "Turns merged PRs into user-facing release notes",
            isolation: "",
            prompt: "Write concise, user-facing release notes grouped by Added / Changed / Fixed.", skills: []
        })
        return out
    }

    function seedBacklogs() {
        const out = {}
        const add = (id, list) => App.backlogs.addItems(id, list.map(x => ({ title: x[0], details: x[2] || "" })))
        const mark = (id, list) => {
            const items = App.backlogs.items(id)
            for (let i = 0; i < list.length; ++i)
                if (list[i][1] !== "todo" && list[i][1] !== "running") App.backlogs.updateItem(id, items[i].id, { status: list[i][1] })
        }
        const props = [
            ["Mossy boulder", "done", "Rounded granite boulder, moss on the north side.\n\n- under 800 tris\n- palette: stone + moss greens"],
            ["Wooden signpost", "done", "Two arrow boards: “Village” and “Old mill”."],
            ["Campfire with logs", "running", "Ring of stones, three crossed logs, ember material for the centre."],
            ["Broken cart wheel", "running", ""],
            ["Lantern on a post", "todo", "Wrought-iron lantern on a 2 m wooden post. Emissive glass."],
            ["Stack of crates", "todo", "3 crates, one with an open lid."],
            ["Fallen log bridge", "failed", "Spans a 4 m gap, flattened top so the player can walk on it."],
            ["Mushroom cluster", "todo", ""],
            ["Well with bucket", "todo", "Stone well, wooden roof, rope + bucket."],
            ["Picket fence segment", "skipped", ""],
            ["Hay bale", "done", ""],
            ["Tree stump with axe", "done", ""]
        ]
        out.props = App.backlogs.createBacklog({ name: "3D props", description: "Low-poly props for the forest level (assets/models/props)",
                                                 projectPath: game, expertId: ids.prop, mode: "fresh", concurrency: 2 })
        add(out.props, props); mark(out.props, props)
        const tex = [["Bark atlas", "done"], ["Grass blades", "done"], ["Cobblestone path", "done"], ["Roof shingles", "todo"], ["Water caustics", "todo"], ["Lava rock", "todo"]]
        out.tex = App.backlogs.createBacklog({ name: "Texture enhancement", description: "Upscale and clean the 512px textures",
                                               projectPath: game, expertId: ids.tex, mode: "single", concurrency: 1 })
        add(out.tex, tex); mark(out.tex, tex)
        const api = [["GET /api/projects", "done"], ["POST /api/projects", "done"], ["Auth refresh flow", "failed"], ["Billing webhooks", "done"],
                     ["Rate limiter", "todo"], ["File uploads", "todo"], ["Team invites", "done"], ["Audit log export", "todo"], ["Search endpoint", "todo"]]
        out.api = App.backlogs.createBacklog({ name: "API tests", description: "One test file per endpoint group",
                                               projectPath: acme, expertId: ids.tests, mode: "fresh", concurrency: 3 })
        add(out.api, api); mark(out.api, api)
        const sec = [["Session cookies"], ["Password reset"], ["Upload validation"], ["Admin routes"]].map(x => [x[0], "todo"])
        out.sec = App.backlogs.createBacklog({ name: "Security sweep", description: "Read-only review, one area per item",
                                               projectPath: acme, expertId: ids.sec, mode: "fresh", concurrency: 1 })
        add(out.sec, sec)
        return out
    }
    // Simulate a running backlog for screenshots (starting it for real would spawn agents).
    function fakeRunning(blId) {
        const be = agentNamed("backend"), fe = agentNamed("frontend"), docs = agentNamed("docs-site")
        const results = {
            "Mossy boulder": "Exported **assets/models/props/mossy_boulder.glb** (612 tris) and `mossy_boulder.png`.\n\n`tools/glb-check` passes. Moss uses palette swatch 14.",
            "Wooden signpost": "Exported `wooden_signpost.glb` (388 tris). Text is baked into the palette texture.",
            "Fallen log bridge": "Blender exited with code 1:\n\n```\nRuntimeError: Operator bpy.ops.object.modifier_apply.poll() failed, context is incorrect\n```\nThe boolean modifier was applied in edit mode.",
            "Hay bale": "Exported `hay_bale.glb` (240 tris).",
            "Tree stump with axe": "Exported `tree_stump_axe.glb` (904 tris). The axe is a separate mesh so it can be removed."
        }
        const items = App.backlogs.items(blId).map((it, i) => {
            const c = Object.assign({}, it)
            if (c.title === "Campfire with logs" || c.title === "Broken cart wheel") { c.status = "running"; c.attempts = 1 }
            if (c.status !== "todo" && c.status !== "skipped") {
                const a = [be, fe, docs][i % 3]
                if (a) c.agentId = a.id
                c.attempts = c.title === "Fallen log bridge" ? 2 : 1
            }
            c.result = results[c.title] || c.result || ""
            c.updatedAt = new Date(Date.now() - (12 - i) * 7 * 60000)
            return c
        })
        const counts = { todo: 0, running: 0, done: 0, failed: 0, skipped: 0 }
        for (const it of items) counts[it.status]++
        backlogsPage.all = App.backlogs.backlogs.map(b => b.id === blId ? Object.assign({}, b, { running: true, counts: counts }) : b)
        const v = backlogsPage.view
        v.backlog = Object.assign({}, App.backlogs.backlog(blId), { running: true, counts: counts })
        v.items = items
        return items
    }

    function seedProducts() {
        const p = home + "/projects/"
        const out = {}
        out.acme = App.workspace.saveProduct({
            name: "Acme", description: "Project management app on web, iOS and Android",
            dispatchEngine: "claude", dispatchModel: "sonnet",
            subprojects: [
                { name: "backend", path: p + "acme-web", platform: "backend", description: "Node + Postgres API, server/routes" },
                { name: "web", path: p + "acme-site", platform: "web", description: "Next.js app" },
                { name: "ios", path: p + "acme-ios", platform: "ios", description: "SwiftUI" },
                { name: "android", path: p + "acme-android", platform: "android", description: "Jetpack Compose" }
            ]
        })
        out.forest = App.workspace.saveProduct({
            name: "Forest game", description: "Godot game, level tools and the marketing site",
            dispatchEngine: "", dispatchModel: "",
            subprojects: [
                { name: "game", path: p + "forest-game", platform: "desktop", description: "Godot 4" },
                { name: "site", path: p + "forest-site", platform: "web", description: "Astro" }
            ]
        })
        out.docs = App.workspace.saveProduct({
            name: "Docs platform", description: "",
            dispatchEngine: "cmd", dispatchModel: "deepseek/deepseek-v4-pro",
            subprojects: [
                { name: "docs", path: p + "docs", platform: "web" },
                { name: "legacy-api", path: p + "legacy-api", platform: "backend" },
                { name: "sdk", path: p + "acme-sdk", platform: "library" }
            ]
        })
        return out
    }

    function patchActiveGoal() {
        const fix = (g) => g.id === "g-map" ? Object.assign({}, g, { status: "active", statusReason: "" }) : g
        goalsPage.all = App.goals.goals.map(fix)
        const g = fix(App.goals.goal("g-map"))
        return g
    }

    // ---- selftest: exercises the data paths that don't start agents; logs PASS / FAIL ----------
    function check(name, ok) { console.log((ok ? "PASS " : "FAIL ") + name) }
    function selftest() {
        // experts: duplicate + save + delete, add skill + revert
        expertsPage.select(ids.tests)
        const before = App.workspace.experts.length
        expertsPage.duplicate()
        check("expert duplicate is a dirty draft", expertsPage.drafting && expertsPage.dirty)
        const newId = expertsPage.save()
        check("expert saved", newId !== "" && App.workspace.experts.length === before + 1)
        check("expert copy keeps skills", (App.workspace.expert(newId).skills || []).length === 1)
        expertsPage.addSkill()
        check("add skill makes it dirty", expertsPage.dirty)
        expertsPage.revert()
        check("revert clears dirty", !expertsPage.dirty)
        expertsPage.remove()
        check("expert removed", App.workspace.experts.length === before)
        // backlogs: reorder / skip / unskip / remove via the view
        const bl = App.backlogs.createBacklog({ name: "Selftest", projectPath: home + "/projects/acme-web", expertId: ids.tests })
        App.backlogs.addItems(bl, [{ title: "one" }, { title: "two" }, { title: "three" }])
        backlogsPage.select(bl)
        const v = backlogsPage.view
        v.act(v.items[0], "down")
        check("move down", v.items[0].title === "two" && v.items[1].title === "one")
        v.act(v.items[2], "top")
        check("move to top", v.items[0].title === "three")
        v.act(v.items[1], "skip")
        check("skip", v.items[1].status === "skipped" && v.counts.skipped === 1)
        v.act(v.items[1], "unskip")
        check("unskip", v.items[1].status === "todo")
        v.act(v.items[2], "remove")
        check("remove", v.items.length === 2)
        App.backlogs.deleteBacklog(bl)
        check("backlog deleted → selection moved", backlogsPage.selectedId !== bl)
        // goals: add todo + max turns through the panel's goal binding
        const gid = "g-ts"
        if (App.goals.goal(gid).id) {
            inspectorGoal.goalId = gid
            const n = inspectorGoal.todos.length
            App.goals.addTodo(gid, "Selftest todo")
            check("goal todo added (panel live)", inspectorGoal.todos.length === n + 1)
            App.goals.setMaxTurns(gid, 55)
            check("goal max turns (panel live)", inspectorGoal.maxTurns === 55)
        }
        // products: edit + save roundtrip
        if (ids.products) {
            productsPage.editProduct(ids.products.acme)
            Qt.callLater(() => {
                const ed = productsPage.editor
                ed.save()
                const p = App.workspace.products.find(x => x.id === ids.products.acme)
                check("product save roundtrip", p && p.subprojects.length === 4 && p.dispatchModel === "sonnet")
            })
        }
        // screenshots: caption roundtrip
        shotsPage.reload()
        if (shotsPage.shots.length > 0) {
            const sp = shotsPage.shots[0].path
            App.workspace.setScreenshotCaption(sp, "Selftest caption")
            check("caption saved", App.workspace.screenshots("").find(x => x.path === sp).caption === "Selftest caption")
        }
    }

    Component.onCompleted: {
        Store.demo = true
        if (startZoom > 0) Store.uiScale = startZoom
        if (!sandboxed) {
            console.warn("Gallery_Pages: not running in a scratch XDG_DATA_HOME — sample data disabled")
        } else {
            wipe()
            if (!isEmptyScene) ids = seedExperts()
            if (!isEmptyScene && (section === "products" || scene === "selftest")) ids = Object.assign({}, ids, { products: seedProducts() })
            if (!isEmptyScene && (section === "backlogs" || section === "screenshots")) {
                const b = seedBacklogs()
                ids = Object.assign({}, ids, { bl: b })
            }
        }
        Qt.callLater(setup)
    }

    function setup() {
        switch (scene) {
        case "experts":
            expertsPage.select(ids.prop)
            break
        case "experts-skills":
            expertsPage.select(ids.prop)
            expertsPage.tab = "skills"
            break
        case "backlogs":
            backlogsPage.select(ids.bl.props)
            Qt.callLater(() => {
                const items = fakeRunning(ids.bl.props)
                backlogsPage.view.toggle(items[6].id)   // the failed one, expanded
            })
            break
        case "backlogs-item":
            backlogsPage.select(ids.bl.props)
            Qt.callLater(() => {
                const items = fakeRunning(ids.bl.props)
                backlogsPage.view.toggle(items[0].id)
                backlogsPage.view.filter = "done"
            })
            break
        case "backlogs-new":
            backlogsPage.select(ids.bl.api)
            backlogsPage.newBacklog(home + "/orchestrator")
            break
        case "backlogs-edit":
            backlogsPage.select(ids.bl.tex)
            backlogsPage.editBacklog(ids.bl.tex)
            break
        case "backlogs-propose":
            backlogsPage.select(ids.bl.sec)
            Qt.callLater(() => backlogsPage.view.openPropose())
            break
        case "screenshots":
            break
        case "lightbox":
            shotsPage.reload()
            Qt.callLater(() => shotsPage.openLightbox(1))
            break
        case "ask-shots":
            shotsPage.selectProject(acme)
            shotsPage.askForScreenshots("")
            break
        case "product-editor":
            productsPage.editProduct(ids.products.acme)
            break
        case "dispatch":
            dispatchChip.openDispatch()
            break
        case "goals":
            Qt.callLater(() => { const g = patchActiveGoal(); goalsPage.select("g-map"); Qt.callLater(() => goalsPage.panel.goal = g) })
            break
        case "goals-new":
            goalsPage.newGoal(home + "/projects/forest-game", "")
            break
        case "goal-panel":
            Qt.callLater(() => { inspectorGoal.goal = patchActiveGoal() })
            break
        case "backlogs-drag":
            backlogsPage.select(ids.bl.api)
            dragProbe.start()
            break
        case "selftest":
            Qt.callLater(selftest)
            break
        case "experts-ai":
            expertsPage.select(ids.sec)
            expertsPage.editorMode = "split"
            expertsPage.refineWithAi()
            break
        }
    }

    // ---- pages ---------------------------------------------------------------------------------
    ExpertsPage {
        id: expertsPage
        anchors.fill: parent
        visible: win.section === "experts"
        onAgentStarted: (a) => console.log("agentStarted", a)
    }

    BacklogsPage {
        id: backlogsPage
        anchors.fill: parent
        visible: win.section === "backlogs"
        onAgentStarted: (a) => console.log("agentStarted", a)
        onOpenExpertRequested: (id) => console.log("openExpert", id)
    }

    ScreenshotsPage {
        id: shotsPage
        anchors.fill: parent
        visible: win.section === "screenshots"
        onOpenAgentRequested: (id) => console.log("openAgent", id)
    }

    ProductsPage {
        id: productsPage
        anchors.fill: parent
        visible: win.section === "products"
    }
    // agent-header mount preview for the dispatch chip
    Rectangle {
        visible: win.scene.startsWith("dispatch")
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 56
        color: Theme.bgSidebar
        border.color: Theme.border
        Row {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            spacing: 4
            Text { text: "Agent header preview:"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
            ChipButton { iconName: "folder"; text: "~/projects/acme-web"; mono: true; anchors.verticalCenter: parent.verticalCenter }
            ChipButton { iconName: "cpu"; text: "opus"; showChevron: true; anchors.verticalCenter: parent.verticalCenter }
            DispatchChip {
                id: dispatchChip
                agent: win.agentNamed("backend")
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    GoalsPage {
        id: goalsPage
        anchors.fill: parent
        visible: win.section === "goals"
        onOpenAgentRequested: (id) => console.log("openAgent", id)
    }
    // agent-view mount preview: GoalPanel at the top of the inspector
    Rectangle {
        anchors.fill: parent
        visible: win.section === "goalpanel"
        color: Theme.bg
        Text {
            anchors.centerIn: parent
            anchors.horizontalCenterOffset: -180
            text: "agent transcript…"
            color: Theme.textDisabled
            font.pixelSize: 14
        }
        Rectangle {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Theme.inspectorWidth
            color: Theme.bgSidebar
            border.color: Theme.border
            GoalPanel {
                id: inspectorGoal
                x: 12
                y: 12
                width: parent.width - 24
                goalId: "g-map"
            }
        }
    }

    Timer {
        id: dragProbe
        interval: 1500
        onTriggered: console.log("ORDER " + App.backlogs.items(win.ids.bl.api).map(t => t.title).join(" | "))
    }

    ToastHost {
        id: toasts
        z: 100
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 16
    }
    Connections {
        target: Store
        function onToast(title, body, agentId, level) { toasts.push(title, body, agentId, level) }
    }
}

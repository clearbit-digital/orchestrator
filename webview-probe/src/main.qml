import QtQuick
import QtWebEngine

Window {
    id: win
    width: 800; height: 600; visible: true
    property alias view: web

    WebEngineView {
        id: web
        anchors.fill: parent
        url: "data:text/html," + encodeURIComponent(`<body style="margin:0">
<button id=b style="position:absolute;left:100px;top:100px;width:200px;height:80px">btn</button>
<input id=i style="position:absolute;left:100px;top:300px;width:300px;height:40px">
<script>
for (const t of ['click','keydown','input'])
  addEventListener(t, e => console.log('EV', t, 'trusted=' + e.isTrusted, e.key||'', e.clientX||'', e.clientY||''), true);
</script></body>`)
        onJavaScriptConsoleMessage: (lvl, msg) => console.log("[page]", msg)
        onLoadingChanged: (r) => { console.log("loading status", r.status, r.errorString); if (r.status === WebEngineView.LoadSucceededStatus) backend.loaded() }
    }
    function run(js, cb) { web.runJavaScript(js, cb) }
}

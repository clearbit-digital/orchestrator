#pragma once

// Stops Qt Quick's editable text fields from reading the clipboard every time it changes.
// QQuickTextInput (TextField) re-reads the clipboard's whole text on each QClipboard::dataChanged to keep
// its canPaste property current. On Wayland the window is handed a new clipboard offer every time it gains
// keyboard focus (mouse-in with focus-follows-mouse), so every field read it over a pipe on the UI thread,
// up to a second each when the clipboard's owner is slow ("QWaylandDataOffer: timeout reading from pipe").
// Nothing reads canPaste (Qt's own Paste action doesn't either), and pasting reads the clipboard itself.
// Call once, before any QML is loaded: this handler has to run ahead of the fields' own.
void installClipboardGuard();

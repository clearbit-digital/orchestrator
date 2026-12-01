pragma Singleton
import QtQuick

// One shared low-rate clock for looping "busy" animations (spinners, status pulses, typing dots).
// Qt redraws the whole window on every animation frame, so smooth loops kept the GPU rendering at the
// display's full refresh rate whenever an agent was working. Driven from this tick they cost ~fps
// redraws a second instead; brief interaction animations (hover, open/close) still run at full rate.
// Users register through AmbientUse so the clock only runs while one of them is on screen.
QtObject {
    id: a
    readonly property int fps: 20
    property int users: 0
    property real t: 0                       // seconds; advances only while users > 0

    // position 0..1 within a repeating period (seconds), shifted by offset seconds
    function phase(period, offset) { return ((a.t + (offset || 0)) % period + period) % period / period }
    // 0..1..0 smooth (cosine) wave over the period
    function wave(period, offset) { return 0.5 - 0.5 * Math.cos(2 * Math.PI * phase(period, offset)) }

    property Timer _tick: Timer {
        interval: Math.round(1000 / a.fps)
        repeat: true
        running: a.users > 0
        onTriggered: a.t += interval / 1000
    }
}

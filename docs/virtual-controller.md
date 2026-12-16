# Virtual controller (experimental)

VenMirror attempts to create an Xbox-style UHID controller when a phone connects.
The game must support controllers. The controller mapping is active when the
existing game keymap is active; unbound inputs continue through the normal touch
keymap. A key bound to the controller is sent to the controller rather than to
both mappings. F1 and the keymap's mode-switch input remain reserved.

VenMirror checks Android version and whether the adb shell user can read and
write `/dev/uhid` before sending UHID messages. This check cannot guarantee
success: device policies or a subsequent error can still reject UHID, and the
scrcpy control protocol does not acknowledge controller creation. Controller
recognition and compatibility must be tested on the actual phone and game. If
UHID creation fails on the server it may terminate the control connection.
Camera mode does not use the controller.

## Layouts

The shipped initial mapping is `keymap/gamepad/xbox-default.json`. In the video
window, **Ctrl+Alt+L** imports a JSON layout. A successfully imported layout is
saved in the application's user-data directory and reused on later connections.
The import does not change the touch keymap. Use the controller icon in the
video toolbar (or **Ctrl+Alt+G**) to edit the active controller layout. Select
a control on the panel, then press its new key or mouse button; the clear and
cancel-capture buttons are below the panel. Save applies the layout without
changing the touch keymap.

The format is versioned and maps each controller control to an array of Qt key
names or mouse-button names. Multiple inputs can trigger one control, and an
input can trigger multiple controls. For example:

```json
{
  "version": 1,
  "bindings": {
    "A": ["Key_Space", "LeftButton"],
    "LX-": ["Key_A"], "LX+": ["Key_D"],
    "LY-": ["Key_W"], "LY+": ["Key_S"]
  }
}
```

The supported controller names are `A`, `B`, `X`, `Y`, `LB`, `RB`, `LT`,
`RT`, `Back`, `Start`, `Guide`, `L3`, `R3`, `DpadUp`, `DpadDown`,
`DpadLeft`, `DpadRight`, `LX-`, `LX+`, `LY-`, `LY+`, `RX-`, `RX+`,
`RY-` and `RY+`. An empty array leaves a control unbound. Mouse inputs are
`LeftButton`, `RightButton`, `MiddleButton`, `XButton1` and `XButton2`.
Keyboard names use Qt's `Key_` names; `Key_F1` is reserved. The touch
keymap's own switch input is not routed to the controller even if a layout
binds it.

Sticks ramp to full deflection over approximately 500 ms and return to centre
when released. Focus loss, opening the touch-map editor, changing maps, and
closing the window reset the controller state. The current implementation maps
right-stick directions to keys or mouse buttons; mouse-motion camera control
is not implemented yet.

# Virtual controller (experimental)

VenMirror attempts to create an Xbox-style UHID controller when a phone connects.
The game must support controllers. Controller bindings run when the existing
game keymap is active; unbound inputs continue through the touch keymap. An input
bound to the controller is sent to the controller rather than both mappings. F1
and the keymap's mode-switch input remain reserved.

VenMirror checks Android version and whether the adb shell user can read and
write `/dev/uhid` before sending UHID messages. This check cannot guarantee
success: device policies or a subsequent error can still reject UHID, and the
scrcpy control protocol does not acknowledge controller creation. Controller
recognition and compatibility must be tested on the actual phone and game. If
UHID creation fails on the server it may terminate the control connection.
Camera mode does not use the controller.

## Named keymap and controller presets

Use the existing keymap selector to choose and apply a preset. To add or change
its controller bindings, click the controller icon in the video toolbar (or
press **Ctrl+Alt+G**). Select a control, then press a key or mouse button; the
clear and cancel-capture buttons are below the panel. Save and enter a preset
name. The named preset appears in the same list as the touch keymaps and includes
both the active touch map and its controller layout. The same name updates the
active preset; a different name creates a copy (with overwrite confirmation).

Presets without controller bindings retain their touch mappings and do not
capture controller-bound inputs. Opening the mapper for such a preset starts
with the earlier standalone controller layout if one exists, otherwise the
shipped default `keymap/gamepad/xbox-default.json`. Save it under a preset name
to use it. The earlier standalone file is not deleted. Saving a touch-map edit
also preserves the preset's controller bindings.

In the video window, **Ctrl+Alt+L** imports a controller-only JSON layout into a
named copy of the active preset. The layout format maps controller controls to
arrays of Qt key names or mouse-button names:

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
binds it. Multiple inputs can trigger one control, and an input can trigger
multiple controls.

Sticks ramp to full deflection over approximately 500 ms and return to centre
when released. Focus loss, opening the touch-map editor, changing maps, and
closing the window reset the controller state. The current implementation maps
right-stick directions to keys or mouse buttons; mouse-motion camera control
is not implemented yet.

## Preset tips

Select and apply a preset, then click the lightbulb in the video toolbar or
press **Ctrl+Alt+T** to edit its descriptions. The touch tab edits each
control's existing `comment` field. When the preset has a virtual controller,
the controller tab shows a controller-shaped reference and lets you add tips
for each button or stick direction. Saving updates the same preset file without
changing its bindings.

Hold **F1** to display the touch labels and controller bindings/tips. Release
F1 to hide them. On small video windows some lines may not fit; enlarge the
window to see more.

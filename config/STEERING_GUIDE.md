# Wheel and gamepad steering

Press **Home → Controls → Steering / Wheel**.

- **Steering source**: Auto prefers a connected gamepad and otherwise uses the selected wheel; Gamepad forces
  the selected gamepad; Wheel uses the selected wheel and stays neutral if absent.
- **Gamepad Sensitivity** and **Wheel Sensitivity / Calibration** have independent
  settings. Sensitivity runs **25–400% in 1% steps**, with **100% linear**. Lower
  values soften the centre; higher values sharpen it. Every value retains centre
  and full left/right lock. Use Left/Right or the slider; no smoothing is added.
- **Centre deadzone** runs **0–25% in 0.25% steps**. Wheel defaults to 0.5%; gamepad
  to 3%. The default sensitivity is 130%. Calibrate first, then adjust response.

For a wheel, choose **Wheel Device** and **Steering Axis**. Watch **Raw / Game
Preview** while turning. Centre the wheel and select **Capture Centre**. Turn
fully left and select **Capture Full Left**, then fully right and select
**Capture Full Right**. Reversed axis direction is detected by the stop captures;
**Invert Steering** can override it. Changing wheel model or steering axis resets
calibration. If your wheel is not automatically identified, select it manually.

Optional Wheel Accelerator/Brake choices select raw axes. Their invert toggles
support reversed full-range axes. Leaving these on Gamepad / Keyboard retains
those pedal controls. Steering calibration applies to the steering axis.

Settings save locally in `steering.ini` under the existing app preferences.
The 16-bit SDL input is calibrated to the original game's steering range.
The stick and wheel use proportional travel. For keyboard and D-pad, tap for
a small steering correction or hold for full turn. The response starts quickly
and takes 400 ms of game time to build to full steering.

Verification: all 24,641,536 signed-16-bit/sensitivity combinations were checked
for monotonic output, centre/endpoints and all 256 output values. Real SDL virtual
wheel tests cover asymmetric and reversed calibration, saved profiles, pedals and
disconnects. These are input tests, not a physical wheel or Windows driving test.

## Physical wheel centering

Constant-force capable wheels use measured-position restoring force while the game
has focus. Left and right commands mirror each other; damping brakes motion through
centre. **Centering Strength** defaults to 35% and adjusts from 0–100%. Motor
commands expire after 100 ms without refresh and run at most 50 times per second.
Resting neutral, zero strength, focus loss, disconnect and exit stop the force.
Driver auto-centering and an explicit spring remain fallbacks for devices without
usable constant force. The Force Feedback status row identifies the active path.

The calibrated centre is the target for position feedback and the spring fallback;
driver auto-centering targets the driver's own physical centre. Gameplay sensitivity
and inversion do not change motor direction. Existing D21 calibration is preserved.
Choose WHEEL explicitly when a gamepad is also attached; Auto prefers gamepad.
Physical centering remains active for the selected connected wheel while focused,
independently of which steering source is used.

Mechanical/passive wheels cannot be moved by software. Actual position always
feeds steering. Gamepad sticks use their own mechanical return spring.

Automated tests cover motor commands, timeout/focus/cleanup/fallback and 162
simulated mechanical release/return cases through actual SDL virtual inputs.
The motor and driver are test fixtures. Physical return on your wheel and Windows
driving have not been verified. See STEERING_FIX.md for the current test scope.

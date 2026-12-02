# Agent Note: Pomodoro timer

Status: implemented — Session and gesture tests pass on the host. The app is not flashed on a robot.

## Problem

StackChan can show a face, move its head, and light its sides, but it has no way to keep a focus interval. The BMI270 task only publishes a hard shake. The magnetometer on the board is not read. A timer that ignores the body would feel like a phone widget stuck on the face.

## Decision

`AppPomodoro` is a Mooncake app named POMODORO. `PomodoroSession` owns a 25/5 cycle and a 15 minute break after 4 work rounds. It stores an absolute deadline. `onSleeping()` keeps calling `tick()` while the launcher or another app owns the screen, so the phase stays correct when the app is opened again. `onSleeping()` does not touch the avatar, servos, or LEDs.

While the app is open the face shows the phase: focused doubt and a still head for work, a happy face with a slow 8 degree yaw sway for a short break, and sleepy eyes for a long break. A bar across the top of the 320x240 screen fills through the phase. Four dots show completed work rounds. The clock sits above the eyes.

Gestures use gravity in the CoreS3 screen frame (+X right, +Y up, +Z toward the viewer). A nod toward the viewer, held, then returned upright, starts, pauses, or resumes. A lean onto the left side, held, then returned upright, skips the phase. A hard shake resets. The action commits on the return so the face is readable again. Fast motion is rejected because its magnitude is no longer one gravity. A tap on the face also starts or pauses. Head travel stays inside the upright bucket so the servos do not look like a nod.

## Alternatives considered

Upside down to pause. The screen is unreadable, and the robot does not sit that way. Lost.

Tilt to change the 25/5 lengths. The classic lengths are the behavior, and a duration editor fights the same axes used to start and skip. Lost.

Shake to skip. The existing detector already means a hard shake, and picking the robot up can trip it. Shake is the rare reset. Lost.

`lookAtNormalized` or `IdleMotionModifier` for the break. Those commands leave the IMU upright bucket and would swallow nods. Lost.

Driving servos and LEDs from `onSleeping()`. The launcher and the other apps own the body then. Lost.

## Consequences

Leaving POMODORO does not pause the deadline. Dance and EzData still warm-reboot, and that reboot drops the session. The session is not stored in the RTC.

The BMM150 is still unread. If a board's accelerometer is mirrored, the three axis constants at the top of `app_pomodoro.cpp` are the place to swap it. Host tests cover the session, the clock, and the nod and left-lean recognizer. They do not cover LVGL, the servos, or the LEDs. `WifiBoard::StartWifiConfigMode()` is virtual so the existing StackChan override compiles and routes setup through the app. The session has not been flashed.

# Agent Note: Pomodoro timer

Status: implemented — Host tests cover the session, gestures, and chimes.

## Problem

StackChan can show a face, move its head, and light its sides, but it has no way to keep a focus interval. The BMI270 task only publishes a hard shake. The magnetometer on the board is not read. A timer that ignores the body would feel like a phone widget stuck on the face.

## Decision

`AppPomodoro` is a Mooncake app named POMODORO. The launcher card is a tomato timer at 188 by 150, the same size as Setup and Dance. `PomodoroSession` owns a 25/5 cycle and a 15 minute break after 4 work rounds. It stores an absolute deadline. `onSleeping()` keeps calling `tick()` while the launcher or another app owns the screen, so the phase stays correct when the app is opened again. `onSleeping()` does not touch the avatar, servos, or LEDs.

While the app is open the face shows the phase: focused doubt and a still head for work, a happy face with a slow 8 degree yaw sway for a short break, and sleepy eyes for a long break. A bar across the top of the 320x240 screen fills through the phase. Four dots show completed work rounds. Skipping a work phase goes to the short break without a dot, so the long break needs four rounds that ran out. When a short break ends, the next focus round waits, paused at full length, for a nod or tap, because nobody may be at the desk. Skipping a break starts focus at once. A long break ends in Idle. The clock sits above the eyes.

Gestures use the gravity direction in the CoreS3 screen frame (+X right, +Y up, +Z toward the viewer). The BMI270 reports the opposite vector, specific force, so `screen_accel` negates all three axes. A desk-upright sample on this robot was `ny=+0.98` before that flip. A nod toward the viewer, held, then returned upright, starts, pauses, or resumes. A lean onto the left side, held, then returned upright, skips the phase. A hard shake resets. The action commits on the return so the face is readable again. Fast motion is rejected because its magnitude is no longer one gravity. A tap on the face also starts or pauses. Head travel stays inside the upright bucket so the servos do not look like a nod.

## Alternatives considered

Upside down to pause. The screen is unreadable, and the robot does not sit that way. Lost.

Tilt to change the 25/5 lengths. The classic lengths are the behavior, and a duration editor fights the same axes used to start and skip. Lost.

Shake to skip. The existing detector already means a hard shake, and picking the robot up can trip it. Shake is the rare reset. Lost.

`lookAtNormalized` or `IdleMotionModifier` for the break. Those commands leave the IMU upright bucket and would swallow nods. Lost.

Counting a skipped work round. A dot would no longer mean finished work, and four skips in a row would earn the long break. Lost.

Pre-encoded Ogg chimes through `Application::PlaySound()`. The launcher runs before the audio service is initialised, so the call faulted. A null check there would only silence the chime, and starting the audio service early pulls in the AI agent's stack. Lost.

Driving servos and LEDs from `onSleeping()`. The launcher and the other apps own the body then. Lost.

## Consequences

Leaving POMODORO does not pause the deadline. Dance and EzData still warm-reboot, and that reboot drops the session. The session is not stored in the RTC.

A timed phase that runs out sets `phase_ended` for that one tick. The app renders a short chime with `render_phase_chime()` at the speaker rate and plays it with `Hal::playPcm()`, including while another app is on screen. `playPcm()` writes to the board codec on a one-shot task. The Mooncake apps run before `Application::Initialize()` sets up the AI agent's audio service, so `Application::PlaySound()` would dereference a null codec there. A chime is dropped while the mic test or another chime holds the speaker. Skip and reset do not chime. Focus end rises. Break end climbs a little longer and lands higher, a send-off back to work. The long break ends with three notes.

While POMODORO is open, a line is logged when the pose or stage changes, and also when `nx ny nz` moves by 0.15 g. The fields are the stage (`wait`, `armed`, `holding`, `return`, `cooldown`), the pose (`upright`, `nod`, `left`, `unknown`), and the gravity-direction components. A committed nod or left lean adds `start` or `skip` on that line.

The BMM150 is still unread. If a board's accelerometer is mirrored, the three axis constants at the top of `app_pomodoro.cpp` are the place to swap it. After the specific-force flip, a bow toward the viewer prints `nz` above `+0.50`. Host tests cover the session, the clock, the nod and left-lean recognizer, and the chime shapes. They do not cover LVGL, the servos, or the LEDs.

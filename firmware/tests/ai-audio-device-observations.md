# AI.AGENT audio observations on one CoreS3 StackChan

## After #145, same-board comparison

On December 12 we tested `3d7f1a7` on the reporting CoreS3 using ESP-IDF 6.1. The owner opened AI.AGENT from the home screen. Both builds used the same Wi-Fi, voice, English prompt, diagnostics and 512-byte internal allocation setting. Only `STACKCHAN_AI_AUDIO_TRIAL` differed in the generated configuration. Both bench images blocked OTA writes to the factory app slot.

With the PR's normal microphone routing, the trial-off build entered MQTT listening, but we could not verify a long reply to the request. The trial-on build opened two WebSocket sessions. The first closed shortly after entering listening. In the second, the log showed an AES allocation failure followed by TLS send error `-132` and the owner saw a network error.

To get a spoken request through reliably enough to compare playback, we repeated both arms using the same **bench-only MIC2 input routing**. On this unit MIC2 picks up the external speaker. Both builds read the microphone from TDM slot 2, set gain on MIC2, and placed the microphone before the speaker reference (slot 1) in the input frames. Neither this routing change nor the OTA guard is part of the PR. The separate microphone error-reporting fix is in [#147](https://github.com/m5stack/StackChan/pull/147).

| Trial / transport | First reply, speaking state | Owner's listening report | Waits ≥60 ms / longest wait | Second reply, wake word at 3 s | Local abort to software drain |
|---|---:|---|---:|---|---:|
| Off / MQTT+UDP | 78.75 s | Words cut out | 369 / 768 ms | Interrupted | 0 ms |
| On / WebSocket | 74.11 s | Sounded natural | 1 / 67 ms | Interrupted | 90 ms |

Both first replies ended with a normal TTS stop. Of 626 packets received in the off reply, 626 reached the output function. The receiver counted 678 skipped sequence numbers. In the on reply, 1,229 packets reached the output function and none was dropped because the decode queue was full. WebSocket does not supply the equivalent sequence count. The waits are software measurements. We did not time the audible tail after interruption.

The PC played the same request twice in each arm. The first off transcript did not contain “train”; the first on transcript and both interruption requests did. The stories were generated separately. This is one long reply per setting on one board. The option changes transport, queue handling and buffer size together, so this comparison cannot establish which change helped.

## Before #145

On 2026-11-30, the board used to report issue #54 ran the per-reply instrumentation from `946515d`. Both comparison builds had `CONFIG_STACKCHAN_AI_AUDIO_METRICS=y`. A Windows PC speaker played the same recorded English prompt for both builds: “Tell me a story about a train journey in three sentences, in English.” The device stayed in English mode with its existing model, voice, volume and Wi-Fi settings. Each request generated a new reply. The PC recorded USB console events, including a boolean for whether speech recognition contained “train”.

### PR build opened from the launcher

The following WebSocket trial-on replies had a matching recognition result. The wake word was played three seconds after the device entered the speaking state for an interruption attempt.

| Reply ID | End | Received / codec writes | Decode queue drops / waits | Empty output waits / longest (ms) | Local abort to software drain (ms) |
|---|---|---:|---:|---:|---:|
| 1 | close | 59 / 59 | 0 / 0 | 26 / 162 | — |
| 3 | abort | 68 / 68 | 0 / 5 | 24 / 158 | 1,326 |
| 7 | close | 62 / 62 | 0 / 0 | 27 / 159 | — |
| 8 | close after wake attempt | 61 / 61 | 0 / 0 | 28 / 297 | — |

All four rows had zero packets dropped by the speaking-state check. Sequence holes are unavailable on WebSocket. For reply 3, the decode queue filled five times and all 68 accepted packets reached a codec-write call. The 1.326 s is measured from the device's local abort request. The actual audible tail was not measured. Replies ending in a transport close do not establish that the full story played. After a goodbye, the device opened a new WebSocket session, recognized the train request and entered speaking. The recording ended before the final per-reply row.

The trial-off build was also verified on flash. The launcher run did not produce agent state or a reply during the observation window. The next comparison used the same automatic launch path in both builds.

### Same-board comparison with automatic AI.AGENT startup

For these two bench builds the boot entry point immediately selected the existing `GetHAL().startXiaozhi()` path. This bypassed creating and destroying the graphical launcher on both arms. The audio, protocol and metrics code matched `946515d`. The startup override is confined to the bench images. Reply IDs restart at boot. A missing recognition match means the host played the prompt but the recognized input did not contain “train”. This prevents a matched-content listening comparison for that turn.

| Trial / transport | Reply / host action | “train” recognized | End | RX / writes | Sequence holes | Full drops / waits | Empty waits / max ms | Abort to drain, ms |
|---|---|---|---|---:|---:|---:|---:|---:|
| Off / MQTT+UDP | 1 / story | no | stop | 508 / 508 | 315 | 0 / 0 | 250 / 437 | — |
| Off / MQTT+UDP | 2 / story | no | stop | 99 / 99 | 69 | 0 / 0 | 61 / 496 | — |
| Off / MQTT+UDP | 3 / story, wake | no | abort | 33 / 33 | 34 | 0 / 0 | 21 / 470 | 20 |
| Off / MQTT+UDP | 4 / goodbye | n/a | stop | 15 / 15 | 12 | 0 / 0 | 7 / 293 | — |
| On / WS | 1 / story | yes | stop | 428 / 428 | n/a | 0 / 0 | 0 / 11 | — |
| On / WS | 2 / story | yes | stop | 483 / 483 | n/a | 0 / 0 | 0 / 32 | — |
| On / WS | 3 / story, wake attempted | yes | stop | 484 / 484 | n/a | 0 / 0 | 0 / 17 | — |
| On / WS | 4 / goodbye | n/a | stop | 31 / 31 | n/a | 0 / 0 | 0 / 11 | — |
| On / WS | 5 / story after reconnect | yes | stop | 381 / 381 | n/a | 0 / 0 | 0 / 45 | — |

After goodbye, the off build closed its audio channel at 114.00 s, opened a new MQTT session at 117.88 s and entered speaking after the next request. The collector timed out during this last reply before the closing metric. All four off rows reported zero speaking-state drops. MQTT/UDP sequence holes describe forward jumps at the receiver. They cannot distinguish lost, late or out-of-order datagrams, or identify which network hop was responsible.

In the on run the wake attempt during reply 3 produced no device abort. The story ended with a normal TTS stop. The goodbye closed the connection at 149.38 s, a new WebSocket session opened at 164.11 s, and the next recognized train request produced 381 completed writes and a normal stop. All five on rows had zero speaking-state drops.

The on run logged five task-watchdog warnings during the first three stories and still finished all five turns. The off run logged no such warning in its capture window. The filtered console did not identify the overdue task. The launcher and direct-start runs also had different outcomes with the same trial-on audio code. These observations justify keeping the trial opt-in. Comparing a second board with the same voice, synchronizing speaker audio with the counters and identifying the watchdog task would help establish which effects recur. Empty waits are software measurements and cannot establish audible gaps or hardware I²S underruns.

### Internal RAM during reply playback

The reporter opened AI.AGENT from the launcher on the same CoreS3 for both
runs. Both builds used the original task placement, the microphone fix, per-reply metrics, 80 ms I²S
buffers, the original 20-row RGB565 display buffer and dynamic Wi-Fi TX
buffers. The generated configurations differed in one value:
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`. The PC replayed the same prompts. The
server generated a new story each time.

| Launcher observation | 512 bytes (board default) | 128 bytes |
|---|---:|---:|
| Lowest reported free internal heap | 6,208 B | 19,112 B |
| First story | TTS stop, 448 packets | TTS stop, 403 packets |
| Second story | AES allocation error, TLS read error, connection closed after 41 packets | TTS stop, 381 packets |
| Wake word during the third story | Accepted, 272 ms to software drain | Accepted, 115 ms to software drain |
| Story after goodbye and reconnect | TTS stop, 359 packets | TTS stop, 406 packets |

All five 128-byte replies had zero full-queue drops. The second story had
one frame-length empty-output wait (111 ms). The reporter found the speech
and animation natural. Shrinking the display buffer to ten rows in a separate
experiment had made the animation visibly choppy, so the 128-byte profile uses
the original display configuration. Heap minima are for all internal memory.
These captures do not measure the largest DMA block at the time of failure
or establish a long-term error rate. The profile is opt-in.

The reporter subsequently heard consistent audio cuts during longer stories
with the same 128-byte setting and normal animation. On a fresh automatic
start, both stories reached a normal TTS stop. The first logged 1,139 packets
and codec writes, 533 frame-length empty-output waits (longest 213 ms), and
1,048 full decode-queue waits. The second logged 1,120 packets and writes,
596 empty waits (longest 317 ms), and 974 full-queue waits. Neither reply
logged an AES allocation failure, a full-queue drop or a task-watchdog
warning. The memory setting improved headroom but audible cutting persisted.

### Separating microphone feed, AFE fetch and Opus work

The microphone input task runs on CPU 0 and feeds the audio front end (AFE).
The AFE fetch task runs wake-word detection. The Opus task decodes replies and
encodes microphone frames. We compared their placement on the same dual-core
unit at the 128-byte setting, with automatic startup and unchanged priorities.
Each column of counts lists one value per story. Every story reached TTS stop.

| Opus / AFE fetch | Packets received and passed to a codec-write call | Frame-length output waits | Waits starting with compressed audio already queued | Task-watchdog warnings |
|---|---:|---:|---:|---:|
| Unpinned / unpinned | 1,428 | 6 | 0 | 0 |
| CPU 0 / unpinned | 1,376 | 170 | 170 | 0 |
| CPU 1 / unpinned | 1,183 / 1,053 | 7 / 1 | 0 / 0 | 12 total (CPU 0 idle) |
| CPU 1 / CPU 1 | 1,254 / 1,110 | 0 / 1 | 0 / 0 | 0 |

The last row leaves the microphone input on CPU 0. The reporter heard natural
speech during the long-story test. The single frame-length wait in its second
story lasted 209 ms. With Opus pinned to CPU 0, **all 170 waits began with
compressed audio from the same reply already in the decode queue**. That
identifies a local delay between receipt and playback in that run. The reporter
also described speech as natural during the CPU 0 comparison, so these counts
are not a count of audible gaps. In the unpinned instrumented control, all
1,428 decodes happened to finish on CPU 1. Core placement was not recorded in
the earlier 533/596-wait run.

We also built the CPU 1 / CPU 1 candidate with the normal launcher. The device
recognized the wake word and opened three WebSocket sessions. In each session
the PC played the same English question after listening began. No question
transcript appeared. The device entered speaking about 61–66 seconds after
entering listening and played 93, 86 and 95 packets, respectively. The reporter
also spoke a question directly and received no answer to it. Counting the
three TTS stops as successful answers would give a misleading result.

Immediately afterwards we repeated one question through the same launcher
using the original-placement 128-byte image that had previously recognized
the prompt, accepted an interruption and completed a story after reconnect.
It opened a WebSocket session and entered listening. In the next 65 seconds
after the prompt there was no transcript, speaking transition or logged
transport error. The same symptom across both placements prevents attributing
the failure to CPU affinity. This capture does not count outgoing microphone
frames or server-side recognition events.

The PR keeps the original task placement. The extra counters for the decode
core and queue contents at wait entry were confined to the comparison builds.
The listening test needs to pass through the launcher before this placement
can be proposed for regular use.

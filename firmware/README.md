
## Build

### Fetch Dependencies

```bash
python3 ./fetch_repos.py
```

### Tool Chains

[ESP-IDF v6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/index.html)

### Build

```bash
idf.py build
```

### Optional AI.AGENT playback trial (StackChan CoreS3)

If streamed replies cut out mid-word but music and local microphone playback are
smooth, the `STACKCHAN_AI_AUDIO_TRIAL` build option can help compare the two
playback configurations. It is disabled by default. In an ESP-IDF v6.1 shell,
run `idf.py menuconfig`, press `/`, search for `STACKCHAN_AI_AUDIO_TRIAL`,
enable it, save and run `idf.py build`. For a fresh build you can also set
`CONFIG_STACKCHAN_AI_AUDIO_TRIAL=y` in `sdkconfig.defaults.local`.

The trial prefers an offered WebSocket and lets its receive callback wait for
room in the decode queue. It keeps the existing MQTT receive behavior when
only MQTT is available. Both CoreS3 I2S rings use eight descriptors instead
of six (80 ms instead of 60 ms at 24 kHz, 240 frames per descriptor). It uses
more internal DMA memory. For comparisons, record time to first audio, missing
syllables during a reply, wake-up, interruption and reconnect behavior.
Public builds have limited StackChan World integration as described in
[issue #134](https://github.com/m5stack/StackChan/issues/134).

#### When the device logs an AES allocation failure

On one CoreS3, the AES driver logged `Failed to allocate memory` just before
a TLS receive error cut off a reply. The [128-byte test profile](tests/ai-audio-128.defaults)
keeps the 80 ms audio rings, 20-row display buffer and dynamic Wi-Fi transmit
buffers. It makes ordinary allocations of 129–512 bytes try PSRAM first,
leaving more internal RAM available for hardware that needs it.

To try the profile, set its three entries in `firmware/sdkconfig.defaults.local`.
Keep any other entries already there. From the firmware directory, use a new
configuration filename so an old value cannot take precedence:

```sh
idf.py -B build-audio-128 -DSDKCONFIG=sdkconfig.audio-128 build
```

Check that the generated configuration contains
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=128`. For a matched control, build with
512 and the same two audio options. The normal board default is 512.
Before #145, longer stories still sounded choppy on the reporting unit with the 128-byte
profile. See the [reply measurements](tests/ai-audio-device-observations.md)
for the size and frequency of the playback waits.

#### Measuring one reply

Enable `CONFIG_STACKCHAN_AI_AUDIO_METRICS=y` on **both** comparison builds.
It defaults off independently of the playback trial. Keep the voice, model,
volume, network and prompt fixed across trial off/on. Run the comparison
separately in English and Korean. Note the actual reply language and audible
mid-word cuts. For a bilingual voice, repeat with that one voice in both
languages. If the service requires different voices, record both voice names.

The serial console emits one `ReplyAudio` line for each TTS start, once a
stop, close, error or abort has been observed and the software playback queues and
in-flight work drain. An overlapping start ends the previous row as
`superseded`; exclude it from completed-reply comparisons.

| Field | What it measures |
|---|---|
| `rx`, `state_drop` | Reply packets observed after TTS start and before the first end signal. The second count is the subset ignored while the application was outside the speaking state. |
| `seq_missing` | MQTT/UDP forward sequence holes attached to accepted packets. Ignore the gap before the first packet of a reply. `-1` means unavailable (WebSocket or fewer than two observed MQTT packets). |
| `queue_full_drop`, `queue_full_wait` | Full decode queue at admission, with one packet dropped or one producer wait. Stop/reset cancellations and already queued audio cleared on interruption are excluded from the drop count. |
| `writes`, `starvation`, `max_empty_ms` | Completed codec-write calls for tagged reply PCM. Between consecutive writes of the same reply, count empty output-queue waits at least as long as the preceding PCM frame and record the longest empty wait. Initial buffering, idle time after the last frame, and local prompts are excluded. Hardware DMA underruns and audible gaps require separate measurement. |
| `end`, `abort_to_drain_ms` | End reason and milliseconds from the local abort request to observed software drain, or `-1` when unavailable. Buffered sound can continue at the speaker. |

For interruption, trigger the same supported button or wake-word action during
a long reply on each build and record the resulting state and drain time. For
reconnect, close the audio session, open a fresh one, and confirm another
question receives an audible reply. A new session ID without a subsequent reply
only establishes a connection. Repeat this procedure on a second physical unit
when available. Share the numeric lines with build options and listening notes.

The [single-board device observations](tests/ai-audio-device-observations.md)
include per-reply counters, interruption and reconnect results for this trial.

### Host-side tests

The motion coordinate helpers can be tested without ESP-IDF hardware:

```bash
cmake -S tests -B build-host-tests
cmake --build build-host-tests
ctest --test-dir build-host-tests --output-on-failure
```

### Flash

```bash
idf.py flash
```

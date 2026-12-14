#pragma once

#include <algorithm>
#include <cstdint>

namespace stackchan {

// Updated under the audio queue mutex. One observation window per server TTS reply.
struct ReplyAudioMetrics {
    uint32_t id             = 0;
    uint32_t received       = 0;
    uint32_t gated          = 0;
    bool saw_mqtt           = false;
    int64_t skipped         = -1;
    uint32_t full_drops     = 0;
    uint32_t full_waits     = 0;
    uint32_t writes         = 0;
    uint32_t starvations    = 0;
    int64_t longest_wait_us = 0;
    int64_t abort_us        = 0;
    const char* end         = nullptr;

    void observePacket(uint32_t missing_before, bool speaking)
    {
        ++received;
        if (!speaking) {
            ++gated;
        }
        if (missing_before != UINT32_MAX) {
            // A gap before the first MQTT packet may belong to the preceding reply.
            if (saw_mqtt) {
                skipped = std::max<int64_t>(0, skipped) + missing_before;
            }
            saw_mqtt = true;
        }
    }

    void observeEmptyWait(int64_t waited_us, int64_t frame_us)
    {
        longest_wait_us = std::max(longest_wait_us, waited_us);
        if (frame_us > 0 && waited_us >= frame_us) {
            ++starvations;
        }
    }
};

}  // namespace stackchan

#include "stackchan/reply_audio_metrics.h"

int main()
{
    stackchan::ReplyAudioMetrics reply;
    reply.observePacket(UINT32_MAX, false);
    reply.observePacket(UINT32_MAX, true);
    if (reply.received != 2 || reply.gated != 1 || reply.skipped != -1) return 1;

    reply = {};
    reply.observePacket(9, true);  // Cross-reply boundary.
    if (reply.skipped != -1) return 2;
    reply.observePacket(0, true);
    if (reply.skipped != 0) return 3;
    reply.observePacket(4, false);
    reply.observePacket(1, true);
    if (reply.skipped != 5 || reply.gated != 1) return 4;

    reply.observeEmptyWait(59999, 60000);
    reply.observeEmptyWait(60000, 60000);
    reply.observeEmptyWait(41000, 40000);
    if (reply.starvations != 2 || reply.longest_wait_us != 60000) return 5;
    return 0;
}

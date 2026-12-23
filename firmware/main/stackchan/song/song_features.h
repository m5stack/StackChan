// On-device log-mel feature extraction, bit-matched to the PC training pipeline
// (see ml/song-detector/scripts/gen_device_features.py, PARITY_OK verified).
#pragma once
#include <cstdint>

namespace song {

// pcm: SONG_WINDOW_SAMPLES (16000) int16 mono @16kHz.
// out: SONG_N_FRAMES*SONG_N_MELS (49*32=1568) int8, frame-major (t*32+m),
//      ready to copy straight into the model's int8 input tensor.
// Returns false if work buffers could not be allocated.
bool ExtractFeatures(const int16_t* pcm, int8_t* out);

}  // namespace song

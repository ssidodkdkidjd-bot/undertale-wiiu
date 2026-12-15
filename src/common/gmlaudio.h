/* Audio configuration state for the legacy audio builtins. Only the
   documented channel-count setting exists so far; there is no mixer and no
   playback. The count is real state: it is validated, stored, and read back
   through gml_audio_channels(), and future playback functions must enforce
   it (documented rule: sounds beyond the count evict lower-priority ones). */
#ifndef GMLAUDIO_H
#define GMLAUDIO_H

#include <stdint.h>

#define GML_AUDIO_DEFAULT_CHANNELS 128 /* documented default */
#define GML_AUDIO_MAX_CHANNELS 1024    /* runner bound, keeps state small */

typedef struct {
    int32_t channels;
} GmlAudio;

static inline GmlAudio gml_audio_init(void) {
    GmlAudio a = { GML_AUDIO_DEFAULT_CHANNELS };
    return a;
}

static inline int32_t gml_audio_channels(const GmlAudio *a) {
    return a->channels;
}

/* audio_channel_num(num): set how many sounds can play at once. Returns 0
   on success, -1 for a value outside the supported range. */
static inline int gml_audio_set_channels(GmlAudio *a, int32_t n) {
    if (n < 1 || n > GML_AUDIO_MAX_CHANNELS) return -1;
    a->channels = n;
    return 0;
}

#endif

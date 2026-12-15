#include <stdio.h>
#include "../src/common/gmlaudio.h"

int main(void) {
    GmlAudio a = gml_audio_init();
    int bad = 0;
    if (gml_audio_channels(&a) != 128) bad = 1;          /* documented default */
    if (gml_audio_set_channels(&a, 16)) bad = 1;
    if (gml_audio_channels(&a) != 16) bad = 1;           /* stored, readable */
    if (gml_audio_set_channels(&a, 200)) bad = 1;
    if (gml_audio_channels(&a) != 200) bad = 1;
    if (!gml_audio_set_channels(&a, 0)) bad = 1;         /* rejected */
    if (!gml_audio_set_channels(&a, -5)) bad = 1;
    if (!gml_audio_set_channels(&a, 5000)) bad = 1;      /* above runner bound */
    if (gml_audio_channels(&a) != 200) bad = 1;          /* unchanged */
    if (bad) { printf("FAIL gmlaudio state\n"); return 1; }
    printf("gmlaudio: channel-count state checks passed\n");
    return 0;
}

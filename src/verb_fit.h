/* The reverb kept inside its buffer, for the web app and the iOS app (the FM-1 runs at 44.1 kHz, where it always fits).
 * The longest line is 3907 samples at size 1 and 44.1 kHz and grows with the sample rate; SKR_RV_LEN does not. At 48 kHz
 * a size above ~0.88 read outside it: noise in the browser, a crash in the app. So the size stops where the line fits.
 * Above ~123 kHz not even size 0 fits: no reverb there. */
#ifndef VERB_FIT_H
#define VERB_FIT_H
#include "skrewell.h"
static inline skr_verb verb_fit(skr_verb v, float sr) {
    const float most = ((float)(SKR_RV_LEN - 4) / (3907.f * sr / 44100.f) - 0.35f) / 0.65f;
    if (v.size > most) v.size = most;
    if (most < 0.f) v.mix = 0.f;
    return v;
}
#endif

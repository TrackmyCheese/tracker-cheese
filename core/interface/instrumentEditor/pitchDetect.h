#ifndef INTERFACE_INSTRUMENTEDITOR_PITCHDETECT_H_
#define INTERFACE_INSTRUMENTEDITOR_PITCHDETECT_H_

#include <stdint.h>

// One-shot pitch detection for the instrument Params screen ("Detect pitch").
//
// Runs once when the user asks (never during playback), on a short stretch of the sample
// just after its start point. Uses the YIN method on a 2x-decimated mono copy.
// Works on clearly pitched sounds (808s, kicks, toms, bass, one-shots); breakbeats,
// snares and hats come back as "no clear pitch".

struct PitchDetectResult
{
    bool found = false;   // a clear enough pitch was found
    float note = 0.0f;    // pitch the sample plays at on the default note, in Tracker note
                          // numbers (57 = A4 = 440 Hz, 60 = C5), includes tuneResample
    uint8_t clarity = 0;  // 0-100 %, how strongly pitched the sound is
    const char* reason = nullptr; // why nothing was found (for the popup)
};

// Clarity below this is reported as "no clear pitch".
constexpr uint8_t kPitchDetectMinClarity = 75;

PitchDetectResult detectInstrumentPitch(uint8_t instrumentIdx);

#endif /* INTERFACE_INSTRUMENTEDITOR_PITCHDETECT_H_ */

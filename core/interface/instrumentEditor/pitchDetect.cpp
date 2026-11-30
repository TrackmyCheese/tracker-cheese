#include "pitchDetect.h"

#include "mtStructs.h"

#include <cr_section_macros.h>
#include <math.h>

namespace
{
constexpr float kSampleRate = 44100.0f;
constexpr float kRate = kSampleRate / 2.0f; // analysis runs on a 2x-decimated copy

constexpr float kMinFreq = 30.0f;   // lowest pitch looked for (deep 808s)
constexpr float kMaxFreq = 1470.0f; // highest pitch looked for

constexpr int kWindow = 1024;                         // decimated samples compared (~46 ms)
constexpr int kTauMax = (int)(kRate / kMinFreq);      // 735
constexpr int kTauMin = (int)(kRate / kMaxFreq);      // 15
constexpr int kBufLen = kWindow + kTauMax + 1;        // decimated samples needed per window
constexpr uint32_t kRawFramesPerWindow = kBufLen * 2; // source frames needed per window

constexpr float kYinThreshold = 0.15f;
constexpr float kMinRms = 150.0f; // quieter than this (of 32768) is treated as silence

// Where to look, in ms after the start point: skip the click of the attack, then try a few
// spots and keep the clearest. Longer sounds (808 tails) get the later windows too.
constexpr float kWindowOffsetsMs[] = { 30.0f, 90.0f, 160.0f, 250.0f };

// All windows must agree on the note within this many semitones. A drum loop or break
// lands on different hits in different windows, so it fails this check even when one
// hit on its own sounds pitched.
constexpr float kMaxSpreadSemitones = 0.5f;
constexpr int kMaxWindows = sizeof(kWindowOffsetsMs) / sizeof(kWindowOffsetsMs[0]);

// Work buffers live in external RAM (internal RAM is tight on the Original Tracker).
// Plain float arrays: no constructors, so they are safe in __NOINIT.
__NOINIT(EXTERNAL_RAM) float xBuf[kBufLen];
__NOINIT(EXTERNAL_RAM) float yinBuf[kTauMax + 2];

struct WindowResult
{
    bool valid = false;
    float freq = 0.0f;
    float clarity = 0.0f;
};

WindowResult analyseWindow(const int16_t* left, const int16_t* right, uint32_t firstFrame)
{
    WindowResult r;

    // Mono, 2x decimated (average of 2 frames, and of L / R when stereo).
    double energy = 0.0;
    for (int i = 0; i < kBufLen; i++)
    {
        const uint32_t f = firstFrame + (uint32_t)i * 2;
        float v = (float)left[f] + (float)left[f + 1];
        if (right != nullptr)
        {
            v = (v + (float)right[f] + (float)right[f + 1]) * 0.25f;
        }
        else
        {
            v *= 0.5f;
        }
        xBuf[i] = v;
        if (i < kWindow)
            energy += (double)v * v;
    }

    const float rms = sqrtf((float)(energy / kWindow));
    if (rms < kMinRms)
    {
        return r; // silence
    }

    // YIN difference function, then cumulative mean normalised difference.
    yinBuf[0] = 1.0f;
    float running = 0.0f;
    for (int tau = 1; tau <= kTauMax; tau++)
    {
        float d = 0.0f;
        for (int j = 0; j < kWindow; j++)
        {
            const float diff = xBuf[j] - xBuf[j + tau];
            d += diff * diff;
        }
        running += d;
        yinBuf[tau] = (running > 0.0f) ? d * (float)tau / running : 1.0f;
    }

    // First dip under the threshold (avoids octave errors), else the deepest dip.
    int tau = -1;
    for (int t = kTauMin; t <= kTauMax; t++)
    {
        if (yinBuf[t] < kYinThreshold)
        {
            while (t + 1 <= kTauMax && yinBuf[t + 1] < yinBuf[t])
                t++;
            tau = t;
            break;
        }
    }
    if (tau < 0)
    {
        tau = kTauMin;
        for (int t = kTauMin + 1; t <= kTauMax; t++)
        {
            if (yinBuf[t] < yinBuf[tau])
                tau = t;
        }
    }

    // Parabolic interpolation for sub-sample accuracy (matters for cents).
    float betterTau = (float)tau;
    if (tau > kTauMin && tau < kTauMax)
    {
        const float s0 = yinBuf[tau - 1];
        const float s1 = yinBuf[tau];
        const float s2 = yinBuf[tau + 1];
        const float denom = s0 - 2.0f * s1 + s2;
        if (fabsf(denom) > 1e-9f)
        {
            betterTau = (float)tau + 0.5f * (s0 - s2) / denom;
        }
    }

    float clarity = 1.0f - yinBuf[tau];
    clarity = clarity < 0.0f ? 0.0f : (clarity > 1.0f ? 1.0f : clarity);

    r.valid = betterTau > 0.0f;
    r.freq = kRate / betterTau;
    r.clarity = clarity;
    return r;
}
} // namespace

PitchDetectResult detectInstrumentPitch(uint8_t instrumentIdx)
{
    PitchDetectResult result;

    if (instrumentIdx >= kSampleInstrumentsCount)
    {
        result.reason = "Not a sample instrument";
        return result;
    }

    const strInstrument& instr = mtProject.instrument[instrumentIdx];
    const strSampleMemory& mem = mtProject.sampleMemory[instrumentIdx];
    const int16_t* left = mem.address[strSampleMemory::kLeft];
    const int16_t* right = mem.isStereo ? mem.address[strSampleMemory::kRight] : nullptr;

    if (!instr.isActive || left == nullptr || instr.sample.length == 0)
    {
        result.reason = "No sample loaded";
        return result;
    }

    // Streamed samples only keep their first ~0.7 s in RAM, which is plenty here.
    const uint32_t framesInRam = mem.isStreamed ? mem.preCacheFrames : instr.sample.length;
    const uint32_t startFrame = (uint32_t)(((uint64_t)instr.startPoint * instr.sample.length) / MAX_16BIT);

    WindowResult windows[kMaxWindows];
    int count = 0;
    for (float offsetMs : kWindowOffsetsMs)
    {
        const uint32_t first = startFrame + (uint32_t)(offsetMs * kSampleRate / 1000.0f);
        if (first + kRawFramesPerWindow + 2 > framesInRam)
        {
            break; // sample (or its RAM part) too short for this window
        }

        const WindowResult w = analyseWindow(left, right, first);
        if (w.valid)
        {
            windows[count++] = w; // silent windows (end of a short hit) are skipped
        }
    }

    if (count == 0)
    {
        result.reason = "Sample too short or silent";
        return result;
    }

    // Use the clearest window, but only trust it if every window heard the same note.
    WindowResult best = windows[0];
    float minClarity = windows[0].clarity;
    float lowNote = 1000.0f, highNote = -1000.0f;
    for (int i = 0; i < count; i++)
    {
        const float n = 12.0f * log2f(windows[i].freq / 440.0f);
        lowNote = n < lowNote ? n : lowNote;
        highNote = n > highNote ? n : highNote;
        minClarity = windows[i].clarity < minClarity ? windows[i].clarity : minClarity;
        if (windows[i].clarity > best.clarity)
            best = windows[i];
    }

    if (highNote - lowNote > kMaxSpreadSemitones)
    {
        result.clarity = (uint8_t)(minClarity * 50.0f); // inconsistent = not clearly pitched
        result.reason = "No clear pitch (not one note)";
        return result;
    }
    best.clarity = minClarity;

    result.clarity = (uint8_t)(best.clarity * 100.0f + 0.5f);
    // Tracker note numbers: 57 = A4 = 440 Hz. tuneResample is added at playback, so include it.
    result.note = 57.0f + 12.0f * log2f(best.freq / 440.0f) + (float)instr.tuneResample;

    if (result.clarity < kPitchDetectMinClarity)
    {
        result.reason = "No clear pitch";
        return result;
    }

    result.found = true;
    return result;
}

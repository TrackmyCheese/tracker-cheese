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

// One work buffer in external RAM, shared by pitch and tempo detection (they never run
// at the same time; external RAM is nearly full on Tracker+ / Mini).
// Plain float array: no constructor, so it is safe in __NOINIT.
constexpr int kWorkFloats = kBufLen + kTauMax + 2;
__NOINIT(EXTERNAL_RAM) float workBuf[kWorkFloats];
float* const xBuf = workBuf;
float* const yinBuf = workBuf + kBufLen;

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

//==============================================================================================
// Tempo (breakbeat repitch)
//==============================================================================================

namespace
{
constexpr uint32_t kHopFrames = 441;           // 10 ms onset frames
constexpr int kMaxHops = kWorkFloats;          // ~24 s of loop analysed (longer: length only)
constexpr float kMinBpm = 70.0f;               // quarter-note search range for the hits
constexpr float kMaxBpm = 180.0f;
constexpr float kMinTempoConfidence = 0.20f;   // weaker than this = no steady pulse

float* const onsetBuf = workBuf;
} // namespace

TempoDetectResult detectInstrumentTempo(uint8_t instrumentIdx)
{
    TempoDetectResult result;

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

    const uint32_t len = instr.sample.length;
    const uint32_t startFrame = (uint32_t)(((uint64_t)instr.startPoint * len) / MAX_16BIT);
    uint32_t endFrame = (uint32_t)(((uint64_t)instr.endPoint * len) / MAX_16BIT);
    if (endFrame > len)
        endFrame = len;
    if (endFrame <= startFrame + kHopFrames * 20)
    {
        result.reason = "Loop too short";
        return result;
    }

    const uint32_t loopFrames = endFrame - startFrame;
    // tuneResample changes playback speed, so the loop is heard shorter / longer.
    result.seconds = ((float)loopFrames / kSampleRate) / powf(2.0f, (float)instr.tuneResample / 12.0f);
    result.found = true;

    // Where the hits fall: only possible when the whole loop is in RAM.
    const uint32_t framesInRam = mem.isStreamed ? mem.preCacheFrames : len;
    int hops = (int)(loopFrames / kHopFrames);
    if (endFrame > framesInRam || hops > kMaxHops)
    {
        result.lengthOnly = true;
        return result;
    }

    // Onset strength: rise in energy from one 10 ms frame to the next.
    float prev = 0.0f;
    double mean = 0.0;
    for (int h = 0; h < hops; h++)
    {
        const uint32_t f0 = startFrame + (uint32_t)h * kHopFrames;
        float e = 0.0f;
        for (uint32_t f = f0; f < f0 + kHopFrames; f++)
        {
            float v = fabsf((float)left[f]);
            if (right != nullptr)
                v = 0.5f * (v + fabsf((float)right[f]));
            e += v;
        }
        e = logf(1.0f + e / kHopFrames);
        const float flux = (h > 0 && e > prev) ? e - prev : 0.0f;
        prev = e;
        onsetBuf[h] = flux;
        mean += flux;
    }
    mean /= hops;
    for (int h = 0; h < hops; h++)
        onsetBuf[h] -= (float)mean;

    // Circular autocorrelation (the loop wraps round), over the quarter-note range.
    auto ac = [&](int lag) -> float {
        float sum = 0.0f;
        for (int h = 0; h < hops; h++)
            sum += onsetBuf[h] * onsetBuf[(h + lag) % hops];
        return sum;
    };

    const float ac0 = ac(0);
    if (ac0 <= 0.0f)
    {
        result.found = false;
        result.reason = "No steady tempo found";
        return result;
    }

    const float hopsPerSec = kSampleRate / (float)kHopFrames;

    // Strongest pulse anywhere in the 60-200 BPM range (for comparison).
    const int lagMin = (int)(hopsPerSec * 60.0f / 200.0f);
    const int lagMax = (int)(hopsPerSec * 60.0f / 60.0f) + 1;
    float peak = 0.0f;
    for (int lag = lagMin; lag <= lagMax && lag < hops / 2; lag++)
    {
        const float v = ac(lag);
        peak = v > peak ? v : peak;
    }

    // The loop is assumed to be whole beats: test beat lengths that divide it evenly and
    // keep the one the hits agree with best (within kMinBpm..kMaxBpm).
    float bestScore = -1e30f;
    float bestBeats = 0.0f;
    static const int kBeatChoices[] = { 2, 4, 8, 16, 32, 64 }; // breaks are whole bars
    for (int beats : kBeatChoices)
    {
        const float bpm = beats * 60.0f / result.seconds;
        if (bpm < kMinBpm || bpm >= kMaxBpm)
            continue;
        const float lag = (float)hops / (float)beats;
        const int l0 = (int)lag;
        const float frac = lag - (float)l0;
        const float v = ac(l0) * (1.0f - frac) + ac(l0 + 1) * frac;
        if (v > bestScore)
        {
            bestScore = v;
            bestBeats = (float)beats;
        }
    }

    if (bestBeats <= 0.0f || peak <= 0.0f)
    {
        result.found = false;
        result.reason = "No steady tempo found";
        return result;
    }

    const float confidence = bestScore / ac0;
    // How well the loop length lines up with the hits: if the loop is not trimmed on the
    // beat, the best whole-beat division scores well below the strongest pulse.
    const float lineUp = bestScore / peak;
    result.confidence = (uint8_t)(confidence < 0.0f ? 0 : (confidence > 1.0f ? 100 : confidence * 100.0f + 0.5f));
    result.hitsBpm = bestBeats * 60.0f / result.seconds;

    if (confidence < kMinTempoConfidence && peak / ac0 < kMinTempoConfidence)
    {
        result.found = false;
        result.reason = "No steady tempo found";
    }
    else if (confidence < kMinTempoConfidence || lineUp < 0.75f)
    {
        result.found = false;
        result.reason = "Loop not on the beat - check the trim";
    }
    return result;
}

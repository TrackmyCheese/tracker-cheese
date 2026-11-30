#ifndef INTERFACE_DRUMGRID_DRUMGRID_H_
#define INTERFACE_DRUMGRID_DRUMGRID_H_

// Drum Grid: an Elektron-style 8 track x 16 step view of the current pattern.
//
// It reads and writes the normal pattern data, so everything set here shows up in the
// pattern editor (note, instrument, Fx1, Fx2, m and V columns) and the other way round.
//
// Opened with Shift + Pattern from the pattern editor. Pattern (tap) goes back.
//
// Screen: tracks are rows, steps run left to right, 32 per page (128 steps = 4 pages).
// Left / Right = step (Shift: page), Up / Down = track.
//
// Pads (12 x 4) mirror the screen:
//   columns 1-8            : 32 steps of the selected track (row 1 = steps 1-8 ... row 4 = 25-32)
//   columns 9-12, rows 1-2 : select track 1-8
//   columns 9-12, rows 3-4 : mute / unmute track 1-8
// FX are set with the buttons under the screen + knob (Fx1 / Fx2 type and value).
//
// Filter sweep: hold the first step, tap the last step, set FX / start / end, Apply.
// Beat Slice instruments: the Note lock is shown and edited as a slice number.

#include "core/modulesBase.h"
#include "drumGridControl.h"
#include "elapsedMillis.h"
#include "mtStructs.h"

#include <stdint.h>


class cDrumGridModule : public ModuleBase
{
  public:
    static constexpr uint8_t kTracks = strDrumGridData::kTracks;
    static constexpr uint8_t kStepsPerPage = strDrumGridData::kSteps;
    static constexpr uint8_t kMaxPages = 8;
    static constexpr uint8_t kShortcutCount = 16;
    static constexpr uint16_t kDoubleTapMs = 400; // second press on the same hit within this = remove it

    // What the knob edits on the selected step. Matches the 8 buttons under the screen.
    enum enParam : uint8_t
    {
        paramInstrument = 0,
        paramNote,
        paramVolume,
        paramMicromove,
        paramFx1Type,
        paramFx1Value,
        paramFx2Type,
        paramFx2Value,
        paramCount
    };

    // Buttons under the screen while setting up a sweep.
    enum enSweepParam : uint8_t
    {
        sweepParamFx = 0,
        sweepParamSlot,
        sweepParamStart,
        sweepParamEnd,
        sweepParamSteps,
        sweepParamCount,
        sweepButtonCancel = 6,
        sweepButtonApply = 7,
    };

    virtual void update() override;
    virtual void start(uint32_t options) override;
    virtual void stop() override;

    virtual void initDisplayControls() override;
    virtual void destroyDisplayControls() override {}

    cDrumGridModule() {}
    ~cDrumGridModule() {}

    //---------------------------------------------- input (fDrumGrid.cpp)
    void onStepPad(uint8_t col, uint8_t state);
    void onTrackPad(uint8_t track);
    void onMutePad(uint8_t track);
    void onShortcutPad(uint8_t idx);
    void onPagePad(uint8_t page);
    void onScreenButton(uint8_t idx);
    void onShiftScreenButton(uint8_t idx);
    void onEncoder(int16_t value);
    void onDelete(bool wholeStep);
    void moveCursor(int8_t dTrack, int8_t dStep);
    void changePage(int8_t delta);
    void changePattern(int16_t delta);
    void changePatternLength(int16_t delta);

    void switchToPatternEditor();

    // filter sweep
    void startSweep(uint8_t anchorStep, uint8_t endStep);
    void setSweepEnd(int16_t endStep);
    void sweepEncoder(int16_t value);
    void sweepScreenButton(uint8_t idx);
    void sweepShortcut(uint8_t fxType);
    void applySweep();
    void cancelSweep();
    uint8_t sweepFxType();

    //---------------------------------------------- display (gDrumGrid.cpp)
    void showDefaultScreen();
    void refreshGrid();
    void refreshLabels();
    void refreshTitle();
    void lightUpPadBoard();
    void refreshStepPadLights();

    //---------------------------------------------- state
    uint8_t page = 0;
    bool followPlayhead = true;

    uint8_t cursorTrack = 0;
    uint8_t cursorStep = 0;       // absolute step 0..127
    int8_t heldTrack = -1;        // track of the step pad being held, -1 = none
    uint8_t heldStep = 0;         // step of the step pad being held
    bool editedWhileHeld = false; // a lock was changed while the step was held
    bool createdOnPress = false;  // the trig was placed by this press
    elapsedMillis heldTimer;
    elapsedMillis lastTapTimer; // for double tap = remove
    bool erasedWithDelete = false; // Delete held + pads tapped: skip Delete's own action on release
    int8_t lastTapTrack = -1;
    uint8_t lastTapStep = 0;

    uint8_t selectedParam = paramInstrument;
    int8_t pendingShortcutFx = -1; // fx type waiting for "which slot?" when both are full

    uint8_t rowInstrument[kTracks]{}; // instrument used for new trigs on each track
    int8_t rowNote[kTracks]{};        // note used for new trigs on each track

    bool patternButtonHeld = false;
    bool knobUsedWithPattern = false;
    bool shiftLabelsShown = false;

    int16_t lastPlayPos = -1;

    bool sweepActive = false;
    uint8_t sweepAnchor = 0;  // first step pressed
    uint8_t sweepEnd = 0;     // other end, moved with a step pad or Left / Right
    uint8_t sweepNameIdx = 0; // FX as an index into the FX name list
    uint8_t sweepSlot = 0;    // 0 = Fx1, 1 = Fx2
    int16_t sweepStart = 0;
    int16_t sweepStop = 0;
    bool sweepTrigsOnly = false; // false = write every row in the range (smoother on long sounds)
    uint8_t sweepParam = sweepParamStart;

    strDrumGridData gridData{};

    hControl gridControl = -1;
    hControl label[8]{};
    hControl bgLabel = -1;

    char labelValue[8][16]{};

    //---------------------------------------------- helpers
    uint8_t patternLength();
    uint8_t pageCount();
    bool cursorHasTrig();
    void ensureCursorVisible();
    bool updatePadWindow(); // returns true if the window moved
    void initRowDefaults();
    void placeTrig(uint8_t track, uint8_t step);
    void removeTrig(uint8_t track, uint8_t step);
    void previewStep(uint8_t track, uint8_t step);
    void applyShortcutToSlot(uint8_t slot, uint8_t fxType);
    void markEdited();

    // Beat Slice: note C1 (24) plays slice 1, C#1 slice 2 ...
    bool isBeatSliceInstrument(uint8_t instrument);
    uint8_t sliceCount(uint8_t instrument);
    int8_t clampNoteForInstrument(int16_t note, uint8_t instrument);
};

extern cDrumGridModule drumGrid;

// The 16 FX on the shortcut pads (columns 9-12), in pad order.
extern const uint8_t drumGridShortcutFx[cDrumGridModule::kShortcutCount];

#endif /* INTERFACE_DRUMGRID_DRUMGRID_H_ */

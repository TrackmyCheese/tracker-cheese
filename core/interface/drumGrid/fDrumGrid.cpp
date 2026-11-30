#include "drumGrid/drumGrid.h"

#include "core/interface.h"
#include "core/interfaceDefs.h"
#include "core/interfacePopups.h"
#include "fileManager.h"
#include "mtAudioEngine.h"
#include "mtPadBoard.h"
#include "mtPadsBacklight.h"
#include "mtSequencer.h"
#include "mtStructs.h"
#include "util_math.h"

#include <cstdio>
#include <cstring>

cDrumGridModule drumGrid;
static cDrumGridModule* DG = &drumGrid;

using Step = Sequencer::strPattern::strTrack::strStep;

// Shortcut pads, columns 9-12, read left to right, top to bottom.
const uint8_t drumGridShortcutFx[cDrumGridModule::kShortcutCount] = {
    Sequencer::strFxConsts::FX_TYPE_FILTER_LOWPASS,   Sequencer::strFxConsts::FX_TYPE_FILTER_HIGHPASS,
    Sequencer::strFxConsts::FX_TYPE_FILTER_BANDPASS,  Sequencer::strFxConsts::FX_TYPE_ROLL,

    Sequencer::strFxConsts::FX_TYPE_CHANCE,           Sequencer::strFxConsts::FX_TYPE_GATE_LENGTH,
    Sequencer::strFxConsts::FX_TYPE_DELAY_SEND,       Sequencer::strFxConsts::FX_TYPE_REVERB_SEND,

    Sequencer::strFxConsts::FX_TYPE_PANNING,          Sequencer::strFxConsts::FX_TYPE_OVERDRIVE,
    Sequencer::strFxConsts::FX_TYPE_BIT_DEPTH,        Sequencer::strFxConsts::FX_TYPE_TUNE,

    Sequencer::strFxConsts::FX_TYPE_REVERSE_PLAYBACK, Sequencer::strFxConsts::FX_TYPE_SAMPLE_SLICE,
    Sequencer::strFxConsts::FX_TYPE_RANDOM_NOTE,      Sequencer::strFxConsts::FX_TYPE_FILTER_LFO,
};

// Starting value when an FX is put on a step from the grid. Same as the pattern editor,
// except Chance starts at 50% (its stock default of 0% means the step never plays).
static int16_t gridFxDefault(uint8_t type)
{
    if (type == Sequencer::strFxConsts::FX_TYPE_CHANCE)
        return 50;
    return sequencer.getFxDefault(type);
}

static inline bool stepHasTrig(const Step& s)
{
    return s.note >= 0;
}

static inline Step& stepAt(uint8_t track, uint8_t step)
{
    return sequencer.getPatternToUI()->track[track].step[step];
}

//=============================================================================================
// Button / pad / knob callbacks
//=============================================================================================

static void functPads(uint8_t pad, uint8_t state, int16_t velo)
{
    (void)velo;
    if (state > buttonPress)
    {
        return; // ignore hold events
    }

    const uint8_t row = pad / 12;
    const uint8_t col = pad % 12;

    if (col < 8)
    {
        // Left 8 columns: 32 steps of the selected track, read like text (row 1 = steps 1-8).
        DG->onStepPad(row * 8 + col, state);
        return;
    }

    if (state != buttonPress)
    {
        return;
    }

    // Right-hand block: top 8 pads pick the track, bottom 8 mute / unmute it.
    const uint8_t blockIdx = row * 4 + (col - 8);
    if (blockIdx < 8)
        DG->onTrackPad(blockIdx);
    else
        DG->onMutePad(blockIdx - 8);
}

static void functEncoder(int16_t value)
{
    DG->onEncoder(value);
}

static void functScreenButton(uint8_t button, uint8_t state)
{
    if (state != buttonPress)
    {
        return;
    }

    const uint8_t idx = button - interfaceButton0;

    if (DG->buttons->isButtonPressed(interfaceButtonShift))
    {
        DG->onShiftScreenButton(idx);
    }
    else
    {
        DG->onScreenButton(idx);
    }
}

// Left / Right = step (Shift: page), Up / Down = track - like the screen and the pads.
static void functLeft()
{
    if (DG->buttons->isButtonPressed(interfaceButtonShift))
        DG->changePage(-1);
    else
        DG->moveCursor(0, -1);
}

static void functRight()
{
    if (DG->buttons->isButtonPressed(interfaceButtonShift))
        DG->changePage(1);
    else
        DG->moveCursor(0, 1);
}

static void functUp()
{
    DG->moveCursor(-1, 0);
}

static void functDown()
{
    DG->moveCursor(1, 0);
}

// Delete on its own (pressed and released): clears the selected lock, or with Shift the
// selected hit. Hold Delete and tap step pads to erase hits quickly (eraser).
static void functDelete(uint8_t state)
{
    if (state == buttonPress)
    {
        DG->erasedWithDelete = false;
    }
    else if (state == buttonRelease)
    {
        if (!DG->erasedWithDelete)
            DG->onDelete(DG->buttons->isButtonPressed(interfaceButtonShift));
        DG->erasedWithDelete = false;
    }
}

static void functPlayAction()
{
    if (sequencer.getSeqState() == Sequencer::SEQ_STATE_STOP)
    {
        if (DG->buttons->isButtonPressed(interfaceButtonShift))
            sequencer.playSong();
        else
            sequencer.playPattern();
    }
    else
    {
        sequencer.stop();
    }
}

// Tap Pattern = back to the tracker view. Hold Pattern + knob = change pattern.
// Shift + Pattern also goes back, mirroring how the grid is opened.
static void functPattern(uint8_t state)
{
    if (state == buttonPress)
    {
        if (DG->buttons->isButtonPressed(interfaceButtonShift))
        {
            DG->switchToPatternEditor();
            return;
        }
        DG->patternButtonHeld = true;
        DG->knobUsedWithPattern = false;
    }
    else if (state == buttonRelease)
    {
        if (!DG->patternButtonHeld)
        {
            return; // release left over from the Shift + Pattern that opened the grid
        }
        DG->patternButtonHeld = false;
        if (!DG->knobUsedWithPattern)
        {
            DG->switchToPatternEditor();
        }
    }
}

static void functSwitchModule(uint8_t button)
{
    DG->eventFunct(eventSwitchModule, DG, &button, 0);
}

//=============================================================================================
// Module lifecycle
//=============================================================================================

void cDrumGridModule::start(uint32_t options)
{
    (void)options;
    moduleRefresh = 1;

    heldTrack = -1;
    pendingShortcutFx = -1;
    sweepActive = false;
    patternButtonHeld = false;
    knobUsedWithPattern = false;
    shiftLabelsShown = false;
    lastPlayPos = -1;

    if (cursorStep >= patternLength())
    {
        cursorStep = 0;
    }
    ensureCursorVisible();
    initRowDefaults();

    ip->setButtonObj(interfaceButtonPerformance, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonParams, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonFile, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonConfig, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonMaster, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonSamplePlay, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonSampleEdit, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonSampleRec, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonSampleLoad, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonSong, buttonPress, functSwitchModule);
    ip->setButtonObj(interfaceButtonPattern, functPattern);

    ip->setButtonObj(interfaceButtonPlay, buttonPress, functPlayAction);
    ip->setButtonObj(interfaceButtonLeft, buttonPress, functLeft);
    ip->setButtonObj(interfaceButtonRight, buttonPress, functRight);
    ip->setButtonObj(interfaceButtonUp, buttonPress, functUp);
    ip->setButtonObj(interfaceButtonDown, buttonPress, functDown);
    ip->setButtonObj(interfaceButtonDelete, functDelete);

    for (uint8_t b = interfaceButton0; b <= interfaceButton7; b++)
    {
        ip->setButtonObj(b, functScreenButton);
    }

    ip->setPotObj(interfacePot0, functEncoder, false); // Shift + knob = length, so no boost
    ip->setPadsGlobal(functPads);

    showDefaultScreen();
    lightUpPadBoard();
}

void cDrumGridModule::stop()
{
    moduleRefresh = 0;
    heldTrack = -1;
    sweepActive = false;
    mtPadBoard.releaseAllInstruments();
    padsBacklight.clearGlobalPads(1, 1, 1);
}

void cDrumGridModule::update()
{
    // Shift changes what the bottom labels and right-hand pads mean.
    const bool shift = buttons->isButtonPressed(interfaceButtonShift);
    if (shift != shiftLabelsShown)
    {
        shiftLabelsShown = shift;
        refreshGrid();
        refreshLabels();
        lightUpPadBoard();
    }

    const int16_t pos = sequencer.isStop() ? -1 : sequencer.getActualPos();
    if (pos != lastPlayPos)
    {
        lastPlayPos = pos;

        if (pos >= 0 && followPlayhead && heldTrack < 0 && !sweepActive)
        {
            const uint8_t playPage = pos / kStepsPerPage;
            if (playPage != page && playPage < pageCount())
            {
                page = playPage;
                refreshTitle();
            }
        }

        updatePadWindow();
        refreshGrid();
        refreshStepPadLights();
    }
}

//=============================================================================================
// Helpers
//=============================================================================================

uint8_t cDrumGridModule::patternLength()
{
    return sequencer.getPatternLength();
}

uint8_t cDrumGridModule::pageCount()
{
    const uint8_t len = patternLength();
    const uint8_t pages = (len + kStepsPerPage - 1) / kStepsPerPage;
    return pages > 0 ? pages : 1;
}

bool cDrumGridModule::cursorHasTrig()
{
    return stepHasTrig(stepAt(cursorTrack, cursorStep));
}

void cDrumGridModule::ensureCursorVisible()
{
    page = cursorStep / kStepsPerPage;
    updatePadWindow();
}

bool cDrumGridModule::updatePadWindow()
{
    return false; // the step pads always show the current page of the selected track
}

// Each track's default instrument and note come from its first trig in the pattern,
// so new trigs match what is already there.
void cDrumGridModule::initRowDefaults()
{
    const uint8_t len = patternLength();

    // Empty tracks start on an instrument that actually has a sample loaded: the last one
    // used, otherwise the first loaded one. (Instrument = track number could be empty = silent.)
    uint8_t defaultInstrument = mtProject.values.lastUsedInstrument;
    if (defaultInstrument >= kSampleInstrumentsCount || !mtProject.instrument[defaultInstrument].isActive)
    {
        for (uint8_t i = 0; i < kSampleInstrumentsCount; i++)
        {
            if (mtProject.instrument[i].isActive)
            {
                defaultInstrument = i;
                break;
            }
        }
    }
    for (uint8_t t = 0; t < kTracks; t++)
    {
        rowInstrument[t] = defaultInstrument;
        rowNote[t] = isBeatSliceInstrument(defaultInstrument) ? FIRST_BEAT_SLICE_NOTE
                                                              : (int8_t)Sequencer::STEP_NOTE_DEFAULT;

        for (uint8_t s = 0; s < len; s++)
        {
            const Step& st = stepAt(t, s);
            if (stepHasTrig(st))
            {
                rowInstrument[t] = st.instrument;
                rowNote[t] = st.note;
                break;
            }
        }
    }
}

void cDrumGridModule::markEdited()
{
    if (heldTrack >= 0)
    {
        editedWhileHeld = true;
    }
}

void cDrumGridModule::placeTrig(uint8_t track, uint8_t step)
{
    newFileManager.storePatternUndoRevision();

    Step& s = stepAt(track, step);
    s.note = rowNote[track];
    s.instrument = rowInstrument[track];

    newFileManager.setActualPatternStructChanged();
}

void cDrumGridModule::removeTrig(uint8_t track, uint8_t step)
{
    newFileManager.storePatternUndoRevision();

    // clearSelected() also stops a note still ringing on this track.
    sequencer.setSelection(step, track, step, track);
    sequencer.clearSelected(Sequencer::ELEMENTS_ALL_NO_PREFERENCES);

    newFileManager.setActualPatternStructChanged();
}

void cDrumGridModule::previewStep(uint8_t track, uint8_t step)
{
    if (sequencer.isPlay())
    {
        return;
    }
    sequencer.setSelection(step, track, step, track);
    sequencer.playSelection();
}

void cDrumGridModule::applyShortcutToSlot(uint8_t slot, uint8_t fxType)
{
    newFileManager.storePatternUndoRevision();

    Step& s = stepAt(cursorTrack, cursorStep);
    s.fx[slot].type = fxType;
    s.fx[slot].value = gridFxDefault(fxType);

    newFileManager.setActualPatternStructChanged();

    selectedParam = (slot == 0) ? paramFx1Value : paramFx2Value;
    markEdited();
    refreshGrid();
    refreshLabels();
}

void cDrumGridModule::switchToPatternEditor()
{
    uint8_t button = interfaceButtonPattern;
    eventFunct(eventSwitchModule, this, &button, 0);
}

//=============================================================================================
// Input handling
//=============================================================================================

void cDrumGridModule::onStepPad(uint8_t col, uint8_t state)
{
    const uint8_t step = page * kStepsPerPage + col;
    const uint8_t track = cursorTrack;

    if (state == buttonPress)
    {
        if (step >= patternLength())
        {
            return; // ignore pads past the pattern end
        }

        if (sweepActive)
        {
            setSweepEnd(step); // while setting up a sweep, a step pad moves its end
            return;
        }

        if (heldTrack >= 0)
        {
            // Holding one step and tapping another starts a sweep between them.
            if (step != heldStep)
            {
                editedWhileHeld = true; // keep the held trig when it's released
                startSweep(cursorStep, step);
            }
            return;
        }

        cursorStep = step;
        pendingShortcutFx = -1;

        // Eraser: while Delete is held, tapping a step pad removes its hit.
        if (buttons->isButtonPressed(interfaceButtonDelete))
        {
            erasedWithDelete = true;
            if (stepHasTrig(stepAt(track, step)))
                removeTrig(track, step);
            refreshGrid();
            refreshLabels();
            refreshStepPadLights();
            return;
        }

        if (stepHasTrig(stepAt(track, step)))
        {
            // Double tap on a hit removes it. A single tap just selects it (hold + knob = locks).
            if (lastTapTrack == (int8_t)track && lastTapStep == step && lastTapTimer < kDoubleTapMs)
            {
                lastTapTrack = -1;
                removeTrig(track, step);
                refreshGrid();
                refreshLabels();
                refreshStepPadLights();
                return; // not held: its release is ignored
            }
            lastTapTrack = track;
            lastTapStep = step;
            lastTapTimer = 0;
            createdOnPress = false;
        }
        else
        {
            placeTrig(track, step); // single tap on an empty step adds a hit
            createdOnPress = true;
            lastTapTrack = -1; // a quick second tap must not delete the hit just added
        }

        heldTrack = track;
        heldStep = step;
        heldTimer = 0;
        editedWhileHeld = false;
        previewStep(track, step);
    }
    else if (state == buttonRelease)
    {
        if (heldTrack < 0 || step != heldStep)
        {
            return;
        }
        heldTrack = -1; // releasing never removes anything (double tap does)
    }

    refreshGrid();
    refreshLabels();
    refreshStepPadLights();
}

void cDrumGridModule::onTrackPad(uint8_t track)
{
    if (heldTrack >= 0 || sweepActive || track >= kTracks)
    {
        return; // don't jump tracks while a step is held or a sweep is being set up
    }
    cursorTrack = track;
    pendingShortcutFx = -1;
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

void cDrumGridModule::onMutePad(uint8_t track)
{
    if (track >= getProjectMaxTracks())
    {
        return;
    }
    mtProject.values.trackMute[track] = !mtProject.values.trackMute[track];
    engine.muteTrack(track, mtProject.values.trackMute[track]);
    newFileManager.setProjectStructChanged();

    refreshGrid();
    lightUpPadBoard();
}

void cDrumGridModule::onPagePad(uint8_t newPage)
{
    if (newPage >= pageCount())
    {
        return;
    }
    if (sweepActive)
    {
        page = newPage; // just look at another page; the sweep range stays as it is
        refreshTitle();
        refreshGrid();
        lightUpPadBoard();
        return;
    }
    const uint8_t col = cursorStep % kStepsPerPage;
    page = newPage;
    cursorStep = page * kStepsPerPage + col;
    if (cursorStep >= patternLength())
    {
        cursorStep = patternLength() - 1;
    }
    updatePadWindow();
    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

void cDrumGridModule::onShortcutPad(uint8_t idx)
{
    if (idx >= kShortcutCount)
    {
        return;
    }
    const uint8_t fxType = drumGridShortcutFx[idx];

    if (!cursorHasTrig())
    {
        mtPopups.show(0, "Place or select a trig first");
        return;
    }

    Step& s = stepAt(cursorTrack, cursorStep);

    for (uint8_t slot = 0; slot < Sequencer::kStepFxSlots; slot++)
    {
        if (s.fx[slot].type == fxType)
        {
            // Already on this step: just select it for the knob.
            selectedParam = (slot == 0) ? paramFx1Value : paramFx2Value;
            pendingShortcutFx = -1;
            markEdited();
            refreshLabels();
            return;
        }
    }

    for (uint8_t slot = 0; slot < Sequencer::kStepFxSlots; slot++)
    {
        if (s.fx[slot].type == Sequencer::strFxConsts::FX_TYPE_NONE)
        {
            pendingShortcutFx = -1;
            applyShortcutToSlot(slot, fxType);
            return;
        }
    }

    // Both slots taken: let the user pick which one to replace.
    pendingShortcutFx = fxType;
    markEdited();
    mtPopups.show(0, "Both FX slots used", "Press Fx1 or Fx2 to replace");
    refreshLabels();
}

void cDrumGridModule::onScreenButton(uint8_t idx)
{
    if (sweepActive)
    {
        sweepScreenButton(idx);
        return;
    }

    if (idx >= paramCount)
    {
        return;
    }

    if (pendingShortcutFx >= 0)
    {
        if (idx >= paramFx1Type)
        {
            const uint8_t slot = (idx <= paramFx1Value) ? 0 : 1;
            const uint8_t fxType = pendingShortcutFx;
            pendingShortcutFx = -1;
            applyShortcutToSlot(slot, fxType);
            return;
        }
        pendingShortcutFx = -1; // any other button cancels
    }

    selectedParam = idx;
    refreshGrid(); // the FX choices list on the right follows the selected button
    refreshLabels();
}

void cDrumGridModule::onShiftScreenButton(uint8_t idx)
{
    if (sweepActive)
    {
        sweepScreenButton(idx);
        return;
    }

    switch (idx)
    {
        case 1:
            followPlayhead = !followPlayhead;
            refreshLabels();
            break;
        case 7: switchToPatternEditor(); break;
        default: break;
    }
}

void cDrumGridModule::onEncoder(int16_t value)
{
    if (patternButtonHeld)
    {
        knobUsedWithPattern = true;
        changePattern(value);
        return;
    }

    if (sweepActive)
    {
        sweepEncoder(value);
        return;
    }

    if (buttons->isButtonPressed(interfaceButtonShift))
    {
        changePatternLength(value);
        return;
    }

    const uint8_t t = cursorTrack;
    Step& s = stepAt(t, cursorStep);

    // On an empty step, Instr / Note set what new trigs on this track will use.
    if (!stepHasTrig(s))
    {
        if (selectedParam == paramInstrument)
        {
            rowInstrument[t] = sequencer.changeInstrumentInSpecificOrder(rowInstrument[t], value, false);
            if (isBeatSliceInstrument(rowInstrument[t]) &&
                clampNoteForInstrument(rowNote[t], rowInstrument[t]) != rowNote[t])
            {
                rowNote[t] = FIRST_BEAT_SLICE_NOTE; // start a Beat Slice track on slice 1
            }
        }
        else if (selectedParam == paramNote)
        {
            rowNote[t] = clampNoteForInstrument(rowNote[t] + value, rowInstrument[t]);
        }
        refreshGrid();
        refreshLabels();
        return;
    }

    // Vol and Micro use the pattern editor's own logic, so an unlocked step starts from the
    // instrument's volume (not 0) and behaves exactly like the V / m columns.
    if (selectedParam == paramVolume || selectedParam == paramMicromove)
    {
        sequencer.setSelection(cursorStep, t, cursorStep, t);
        if (selectedParam == paramVolume)
            sequencer.changeSelectionVolume(value);
        else
            sequencer.changeSelectionMicromove(value);
        markEdited();
        refreshGrid();
        refreshLabels();
        return;
    }

    newFileManager.storePatternUndoRevision();

    switch (selectedParam)
    {
        case paramInstrument:
            s.instrument = sequencer.changeInstrumentInSpecificOrder(s.instrument, value, false);
            break;

        case paramNote:
            // On a Beat Slice instrument this steps through its slices.
            s.note = clampNoteForInstrument(s.note + value, s.instrument);
            break;

        case paramFx1Type:
        case paramFx2Type:
        {
            auto& fx = s.fx[selectedParam == paramFx1Type ? 0 : 1];
            int count = interfaceGlobals.fxNameCount();
            if (count <= 0)
            {
                count = FX_COUNT;
            }
            const int nameIdx = clamp<int>(interfaceGlobals.fxIdToName(fx.type) + value, 0, count - 1);
            const uint8_t newType = interfaceGlobals.fxNameToId(nameIdx);
            if (newType != fx.type)
            {
                fx.type = newType;
                fx.value = (newType == Sequencer::strFxConsts::FX_TYPE_NONE)
                             ? 0
                             : gridFxDefault(newType);
            }
            break;
        }

        case paramFx1Value:
        case paramFx2Value:
        {
            auto& fx = s.fx[selectedParam == paramFx1Value ? 0 : 1];
            if (fx.type == Sequencer::strFxConsts::FX_TYPE_NONE)
            {
                break;
            }
            fx.value = clamp<int>(fx.value + value, sequencer.getFxMin(fx.type), sequencer.getFxMax(fx.type));
            break;
        }

        default: break;
    }

    newFileManager.setActualPatternStructChanged();
    markEdited();
    refreshGrid();
    refreshLabels();
}

void cDrumGridModule::onDelete(bool wholeStep)
{
    if (sweepActive)
    {
        cancelSweep();
        return;
    }

    if (!cursorHasTrig())
    {
        return;
    }

    if (wholeStep)
    {
        removeTrig(cursorTrack, cursorStep);
    }
    else
    {
        // Clear just the selected lock.
        newFileManager.storePatternUndoRevision();
        Step& s = stepAt(cursorTrack, cursorStep);
        switch (selectedParam)
        {
            case paramInstrument: s.instrument = rowInstrument[cursorTrack]; break;
            case paramNote: s.note = rowNote[cursorTrack]; break;
            case paramVolume: s.volume = Sequencer::STEP_VELO_DEFAULT; break;
            case paramMicromove: s.micromove = -1; break;
            case paramFx1Type:
            case paramFx1Value:
                s.fx[0].type = Sequencer::strFxConsts::FX_TYPE_NONE;
                s.fx[0].value = 0;
                break;
            case paramFx2Type:
            case paramFx2Value:
                s.fx[1].type = Sequencer::strFxConsts::FX_TYPE_NONE;
                s.fx[1].value = 0;
                break;
        }
        newFileManager.setActualPatternStructChanged();
    }

    markEdited();
    refreshGrid();
    refreshLabels();
    refreshStepPadLights();
}

void cDrumGridModule::moveCursor(int8_t dTrack, int8_t dStep)
{
    if (sweepActive)
    {
        if (dStep != 0)
            setSweepEnd(sweepEnd + dStep);
        return;
    }

    if (heldTrack >= 0)
    {
        return;
    }
    cursorTrack = clamp<int>(cursorTrack + dTrack, 0, kTracks - 1);
    cursorStep = clamp<int>(cursorStep + dStep, 0, patternLength() - 1);
    pendingShortcutFx = -1;

    const uint8_t oldPage = page;
    ensureCursorVisible();

    if (oldPage != page)
    {
        refreshTitle();
    }
    lightUpPadBoard(); // pads follow the cursor
    refreshGrid();
    refreshLabels();
}

void cDrumGridModule::changePage(int8_t delta)
{
    const int newPage = page + delta;
    if (newPage < 0 || newPage >= pageCount())
    {
        return;
    }
    onPagePad(newPage);
}

// Same steps as cPatternEditor::changeActualPattern(), without touching its display.
void cDrumGridModule::changePattern(int16_t delta)
{
    if (delta == 0)
    {
        return;
    }

    sweepActive = false;
    sequencer.sequencialSwitch_Reset();
    sequencer.setOnGlobalStep(nullCallback);

    if (sequencer.getSeqState() != Sequencer::SEQ_STATE_PLAY_PERFORMANCE)
    {
        newFileManager.saveWorkspacePatternNow(mtProject.values.actualPattern);
    }

    mtProject.values.actualPattern =
      clamp<int>(mtProject.values.actualPattern + delta, PATTERN_INDEX_MIN, PATTERN_INDEX_MAX);

    newFileManager.loadWorkspacePatternNow(mtProject.values.actualPattern);
    sequencer.switchRamPatternsNow();

    if (cursorStep >= patternLength())
    {
        cursorStep = 0;
    }
    ensureCursorVisible();
    initRowDefaults();

    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

// Same as cPatternEditor::changeActualPatternLength(), without touching its display.
void cDrumGridModule::changePatternLength(int16_t delta)
{
    if (sweepActive)
    {
        return;
    }

    Sequencer::strPattern* pattern = sequencer.getPatternToUI();

    const int newLen = clamp<int>(pattern->track[0].length + delta, 0, Sequencer::MAXSTEP);
    for (uint8_t i = 0; i < 8; i++)
    {
        pattern->track[i].length = newLen;
    }

    if (cursorStep >= patternLength())
    {
        cursorStep = patternLength() - 1;
    }
    if (page >= pageCount())
    {
        page = pageCount() - 1;
    }

    newFileManager.setActualPatternStructChanged();

    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

//=============================================================================================
// Beat Slice helpers
//=============================================================================================

bool cDrumGridModule::isBeatSliceInstrument(uint8_t instrument)
{
    return instrument < kSampleInstrumentsCount &&
           mtProject.instrument[instrument].playMode == playModeBeatSlice;
}

uint8_t cDrumGridModule::sliceCount(uint8_t instrument)
{
    if (instrument >= kSampleInstrumentsCount)
    {
        return 1;
    }
    const uint8_t n = mtProject.instrument[instrument].sliceNumber;
    return n > 0 ? n : 1;
}

int8_t cDrumGridModule::clampNoteForInstrument(int16_t note, uint8_t instrument)
{
    if (isBeatSliceInstrument(instrument))
    {
        return clamp<int>(note, FIRST_BEAT_SLICE_NOTE, FIRST_BEAT_SLICE_NOTE + sliceCount(instrument) - 1);
    }
    return clamp<int>(note, Sequencer::STEP_NOTE_MIN, Sequencer::STEP_NOTE_MAX);
}

//=============================================================================================
// Filter sweep: hold the first step, tap the last, pick FX / start / end, Apply.
// Uses the pattern editor's Fill (linear) so the result is ordinary FX values on each row.
//=============================================================================================

namespace
{
inline bool isFilterFx(uint8_t type)
{
    return type == Sequencer::strFxConsts::FX_TYPE_FILTER_LOWPASS ||
           type == Sequencer::strFxConsts::FX_TYPE_FILTER_HIGHPASS ||
           type == Sequencer::strFxConsts::FX_TYPE_FILTER_BANDPASS;
}
} // namespace

uint8_t cDrumGridModule::sweepFxType()
{
    return interfaceGlobals.fxNameToId(sweepNameIdx);
}

// Rows in the range whose chosen slot already holds a different FX (it will be replaced).
static uint8_t sweepConflicts(cDrumGridModule* m, uint8_t slot)
{
    const uint8_t from = m->sweepAnchor < m->sweepEnd ? m->sweepAnchor : m->sweepEnd;
    const uint8_t to = m->sweepAnchor < m->sweepEnd ? m->sweepEnd : m->sweepAnchor;
    const uint8_t type = m->sweepFxType();

    uint8_t count = 0;
    for (uint8_t s = from; s <= to; s++)
    {
        const Step& st = stepAt(m->cursorTrack, s);
        if (m->sweepTrigsOnly && !stepHasTrig(st))
        {
            continue;
        }
        if (st.fx[slot].type != Sequencer::strFxConsts::FX_TYPE_NONE && st.fx[slot].type != type)
        {
            count++;
        }
    }
    return count;
}

uint8_t drumGridSweepConflicts(uint8_t slot)
{
    return sweepConflicts(DG, slot);
}

void cDrumGridModule::startSweep(uint8_t anchorStep, uint8_t endStep)
{
    sweepActive = true;
    sweepAnchor = anchorStep;
    sweepEnd = endStep;
    sweepTrigsOnly = false;
    sweepParam = sweepParamStart;
    pendingShortcutFx = -1;

    // Start from the filter already on the first step, if there is one.
    const Step& a = stepAt(cursorTrack, anchorStep);
    uint8_t type = Sequencer::strFxConsts::FX_TYPE_FILTER_LOWPASS;
    int16_t startVal = -1;
    for (uint8_t slot = 0; slot < Sequencer::kStepFxSlots; slot++)
    {
        if (isFilterFx(a.fx[slot].type))
        {
            type = a.fx[slot].type;
            startVal = a.fx[slot].value;
            break;
        }
    }
    sweepNameIdx = interfaceGlobals.fxIdToName(type);
    sweepStart = (startVal >= 0) ? startVal : sequencer.getFxMin(type);
    sweepStop = sequencer.getFxMax(type);

    // Use the slot that would overwrite the fewest other FX.
    sweepSlot = (sweepConflicts(this, 1) < sweepConflicts(this, 0)) ? 1 : 0;

    page = sweepEnd / kStepsPerPage;
    updatePadWindow();

    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

void cDrumGridModule::setSweepEnd(int16_t endStep)
{
    sweepEnd = clamp<int>(endStep, 0, patternLength() - 1);

    const uint8_t oldPage = page;
    page = sweepEnd / kStepsPerPage;

    (void)oldPage;
    updatePadWindow();
    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

void cDrumGridModule::sweepShortcut(uint8_t fxType)
{
    sweepNameIdx = interfaceGlobals.fxIdToName(fxType);
    sweepStart = sequencer.getFxMin(fxType);
    sweepStop = sequencer.getFxMax(fxType);
    sweepParam = sweepParamStart;
    refreshLabels();
}

void cDrumGridModule::sweepEncoder(int16_t value)
{
    const uint8_t type = sweepFxType();

    switch (sweepParam)
    {
        case sweepParamFx:
        {
            int count = interfaceGlobals.fxNameCount();
            if (count <= 0)
            {
                count = FX_COUNT;
            }
            // Index 0 is "None", so start at 1.
            const uint8_t newIdx = clamp<int>(sweepNameIdx + value, 1, count - 1);
            if (newIdx != sweepNameIdx)
            {
                sweepNameIdx = newIdx;
                sweepStart = sequencer.getFxMin(sweepFxType());
                sweepStop = sequencer.getFxMax(sweepFxType());
            }
            break;
        }
        case sweepParamSlot: sweepSlot = sweepSlot ? 0 : 1; break;
        case sweepParamStart:
            sweepStart = clamp<int>(sweepStart + value, sequencer.getFxMin(type), sequencer.getFxMax(type));
            break;
        case sweepParamEnd:
            sweepStop = clamp<int>(sweepStop + value, sequencer.getFxMin(type), sequencer.getFxMax(type));
            break;
        case sweepParamSteps: sweepTrigsOnly = !sweepTrigsOnly; break;
        default: break;
    }

    refreshLabels();
}

void cDrumGridModule::sweepScreenButton(uint8_t idx)
{
    if (idx < sweepParamCount)
    {
        sweepParam = idx;
        refreshLabels();
    }
    else if (idx == sweepButtonCancel)
    {
        cancelSweep();
    }
    else if (idx == sweepButtonApply)
    {
        applySweep();
    }
}

void cDrumGridModule::applySweep()
{
    const uint8_t from = sweepAnchor < sweepEnd ? sweepAnchor : sweepEnd;
    const uint8_t to = sweepAnchor < sweepEnd ? sweepEnd : sweepAnchor;

    newFileManager.storePatternUndoRevision();

    sequencer.setSelection(from, cursorTrack, to, cursorTrack);
    // Start is the value on the first step in time, End the value on the last.
    sequencer.fillLinearFx(sweepSlot,
                           sweepTrigsOnly ? Sequencer::fillStepNote : Sequencer::fillStepByStep,
                           sweepNameIdx,
                           sweepStart,
                           sweepStop,
                           1);

    newFileManager.setActualPatternStructChanged();

    sweepActive = false;
    cursorStep = from;
    selectedParam = sweepSlot ? paramFx2Value : paramFx1Value;
    page = cursorStep / kStepsPerPage;
    updatePadWindow();

    mtPopups.show(0, "Sweep written");

    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

void cDrumGridModule::cancelSweep()
{
    sweepActive = false;
    page = cursorStep / kStepsPerPage;
    updatePadWindow();

    refreshTitle();
    refreshGrid();
    refreshLabels();
    lightUpPadBoard();
}

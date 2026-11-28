#include "drumGrid/drumGrid.h"

#include "core/interfaceDefs.h"
#include "mtPadsBacklight.h"
#include "mtSequencer.h"
#include "mtStructs.h"

#include <cstdio>
#include <cstring>

using Step = Sequencer::strPattern::strTrack::strStep;

namespace
{
// Selected parameter: black text on a white box.
const uint32_t kSelectedLabelColors[4] = { 0x000000, 0xFFFFFF, 0xFFFFFF, 0x000000 };

const char* const kParamNames[cDrumGridModule::paramCount] = {
    "Instr", "Note", "Vol", "Micro", "Fx1", "Fx1 val", "Fx2", "Fx2 val",
};

char titleText[48];

const char* const kSweepNames[8] = { "Sweep FX", "Slot", "Start", "End", "Steps", "", "Cancel", "Apply" };

inline uint8_t blockIdxToPad(uint8_t idx)
{
    return (idx / 4) * 12 + 8 + (idx % 4);
}
} // namespace

uint8_t drumGridSweepConflicts(uint8_t slot); // fDrumGrid.cpp

void cDrumGridModule::initDisplayControls()
{
    strControlProperties prop{};

    for (uint8_t i = 0; i < 8; i++)
    {
        prop.value = 1;
        prop.colors = display.getTheme().activeLabelsColors;
        prop.style = (controlStyleShow | controlStyleCenterX | controlStyleCenterY | controlStyleFont3);
        prop.x = (800 / 8) * i + (800 / 16);
        prop.w = 800 / 8 - 6;
        prop.y = 424;
        prop.h = 55;
        label[i] = display.createControl<cLabel>(&prop);
    }

    strControlProperties prop2{};
    prop2.text = nullptr;
    prop2.colors = nullptr;
    prop2.value = 255;
    prop2.style = controlStyleNoTransparency | controlStyleShow;
    prop2.x = 0;
    prop2.w = 800;
    prop2.y = 425;
    prop2.h = 54;
    bgLabel = display.createControl<cBgLabel>(&prop2);

    strControlProperties prop3{};
    prop3.data = &gridData;
    prop3.style = controlStyleShow | controlStyleFont3;
    prop3.x = 10;
    prop3.y = 36;
    prop3.w = 780;
    prop3.h = 382;
    gridControl = display.createControl<cDrumGrid>(&prop3);
}

void cDrumGridModule::showDefaultScreen()
{
    titleBar->show();
    titleBar->showRightLabel(false);

    refreshTitle();
    refreshGrid();
    refreshLabels();

    display.refreshControl(bgLabel);
    display.synchronizeRefresh();
}

void cDrumGridModule::refreshTitle()
{
    if (sweepActive)
    {
        const uint8_t from = sweepAnchor < sweepEnd ? sweepAnchor : sweepEnd;
        const uint8_t to = sweepAnchor < sweepEnd ? sweepEnd : sweepAnchor;
        snprintf(titleText,
                 sizeof(titleText),
                 "Sweep  Track %d  Steps %d-%d  Page %d/%d",
                 cursorTrack + 1,
                 from + 1,
                 to + 1,
                 page + 1,
                 pageCount());
        titleBar->setTitle(titleText);
        return;
    }

    snprintf(titleText,
             sizeof(titleText),
             "Drum Grid  Ptn %03d  Page %d/%d",
             mtProject.values.actualPattern,
             page + 1,
             pageCount());
    titleBar->setTitle(titleText);
}

void cDrumGridModule::refreshGrid()
{
    const uint8_t len = patternLength();
    const int pageFirst = page * kStepsPerPage;

    for (uint8_t t = 0; t < kTracks; t++)
    {
        gridData.muted[t] = mtProject.values.trackMute[t] != 0;
        snprintf(gridData.trackLabels[t], sizeof(gridData.trackLabels[t]), "%d  %02d", t + 1, rowInstrument[t] + 1);
    }

    for (uint8_t r = 0; r < kStepsPerPage; r++)
    {
        const uint8_t stepIdx = pageFirst + r;

        if (stepIdx < len)
            snprintf(gridData.stepLabels[r], sizeof(gridData.stepLabels[r]), "%d", stepIdx + 1);
        else
            gridData.stepLabels[r][0] = 0;

        for (uint8_t t = 0; t < kTracks; t++)
        {
            if (stepIdx >= len)
            {
                gridData.cells[r][t] = strDrumGridData::cellOutOfPattern;
                continue;
            }

            const Step& s = sequencer.getPatternToUI()->track[t].step[stepIdx];
            if (s.note < 0)
            {
                gridData.cells[r][t] = strDrumGridData::cellEmpty;
                continue;
            }

            const bool locked = s.instrument != rowInstrument[t] || s.fx[0].type != 0 ||
                                s.fx[1].type != 0 || s.volume >= 0 || s.micromove >= 0;
            gridData.cells[r][t] = locked ? strDrumGridData::cellLockedTrig : strDrumGridData::cellTrig;
        }
    }

    gridData.playRow = (lastPlayPos >= 0 && lastPlayPos / kStepsPerPage == page) ? lastPlayPos % kStepsPerPage : -1;
    gridData.padWindowRow = (padWindow / kStepsPerPage == page) ? padWindow % kStepsPerPage : -1;

    const uint8_t outlinedStep = sweepActive ? sweepEnd : cursorStep;
    if (outlinedStep / kStepsPerPage == page)
    {
        gridData.cursorTrack = cursorTrack;
        gridData.cursorRow = outlinedStep % kStepsPerPage;
    }
    else
    {
        gridData.cursorTrack = -1;
        gridData.cursorRow = -1;
    }
    gridData.cursorHeld = heldTrack >= 0;

    gridData.sweepTrack = -1;
    gridData.sweepFromRow = -1;
    gridData.sweepToRow = -1;
    if (sweepActive)
    {
        const int from = sweepAnchor < sweepEnd ? sweepAnchor : sweepEnd;
        const int to = sweepAnchor < sweepEnd ? sweepEnd : sweepAnchor;
        const int pageLast = pageFirst + kStepsPerPage - 1;

        if (to >= pageFirst && from <= pageLast)
        {
            gridData.sweepTrack = cursorTrack;
            gridData.sweepFromRow = (from < pageFirst ? pageFirst : from) - pageFirst;
            gridData.sweepToRow = (to > pageLast ? pageLast : to) - pageFirst;
            gridData.sweepOpenTop = from < pageFirst;
            gridData.sweepOpenBottom = to > pageLast;
        }
    }

    display.refreshControl(gridControl);
}

void cDrumGridModule::refreshLabels()
{
    if (sweepActive)
    {
        const uint8_t type = sweepFxType();
        for (uint8_t i = 0; i < 8; i++)
        {
            labelValue[i][0] = 0;
        }
        snprintf(labelValue[sweepParamFx], sizeof(labelValue[0]), "%s", interfaceGlobals.fxShortNames[sweepNameIdx]);
        // "!" = some rows already have another FX in this slot, and it will be replaced.
        snprintf(labelValue[sweepParamSlot],
                 sizeof(labelValue[0]),
                 "Fx%d%s",
                 sweepSlot + 1,
                 drumGridSweepConflicts(sweepSlot) ? " !" : "");
        sequencer.makeFxValLabelWithAlgin(
          labelValue[sweepParamStart], sizeof(labelValue[0]), type, (uint8_t)sweepStart, Sequencer::fxValLabelAlign_center);
        sequencer.makeFxValLabelWithAlgin(
          labelValue[sweepParamEnd], sizeof(labelValue[0]), type, (uint8_t)sweepStop, Sequencer::fxValLabelAlign_center);
        snprintf(labelValue[sweepParamSteps], sizeof(labelValue[0]), "%s", sweepTrigsOnly ? "Trigs" : "All");

        for (uint8_t i = 0; i < 8; i++)
        {
            const bool selected = (i == sweepParam);
            display.setControlText(label[i], kSweepNames[i]);
            display.setControlText2(label[i], labelValue[i]);
            display.setControlColors(label[i],
                                     selected ? kSelectedLabelColors : display.getTheme().activeLabelsColors);
            display.setControlStyle(label[i],
                                    controlStyleShow | controlStyleCenterX | controlStyleCenterY |
                                      controlStyleFont3 | (selected ? controlStyleBackground : 0));
            display.refreshControl(label[i]);
        }
        return;
    }

    if (shiftLabelsShown)
    {
        // Shift page: global settings.
        for (uint8_t i = 0; i < 8; i++)
        {
            labelValue[i][0] = 0;
        }
        snprintf(labelValue[0], sizeof(labelValue[0]), "%d", patternLength());
        snprintf(labelValue[1], sizeof(labelValue[1]), "%s", followPlayhead ? "On" : "Off");

        const char* names[8] = { "Length", "Follow", "", "", "", "", "", "Tracker" };
        for (uint8_t i = 0; i < 8; i++)
        {
            display.setControlText(label[i], names[i]);
            display.setControlText2(label[i], labelValue[i]);
            display.setControlColors(label[i], display.getTheme().activeLabelsColors);
            display.setControlStyle(label[i],
                                    controlStyleShow | controlStyleCenterX | controlStyleCenterY |
                                      controlStyleFont3);
            display.refreshControl(label[i]);
        }
        return;
    }

    const uint8_t t = cursorTrack;
    const Step& s = sequencer.getPatternToUI()->track[t].step[cursorStep];
    const bool trig = s.note >= 0;

    // Instr and Note show the track defaults on an empty step.
    snprintf(labelValue[paramInstrument],
             sizeof(labelValue[0]),
             "%02d",
             (trig ? s.instrument : rowInstrument[t]) + 1);
    const uint8_t shownInstr = trig ? s.instrument : rowInstrument[t];
    const int8_t shownNote = trig ? s.note : rowNote[t];
    const bool beatSlice = isBeatSliceInstrument(shownInstr);
    if (beatSlice)
    {
        // Beat Slice: the note picks the slice (C1 = slice 1).
        snprintf(labelValue[paramNote], sizeof(labelValue[0]), "%02d", clampNoteForInstrument(shownNote, shownInstr) - FIRST_BEAT_SLICE_NOTE + 1);
    }
    else
    {
        snprintf(labelValue[paramNote], sizeof(labelValue[0]), "%s", &mtNotes[shownNote][0]);
    }

    if (trig)
    {
        if (s.volume >= 0)
            snprintf(labelValue[paramVolume], sizeof(labelValue[0]), "%d", s.volume);
        else if (s.volume == Sequencer::STEP_VELO_OFF)
            strcpy(labelValue[paramVolume], "Off");
        else
            strcpy(labelValue[paramVolume], "-"); // no lock: plays at the instrument's volume

        if (s.micromove >= 0)
            snprintf(labelValue[paramMicromove], sizeof(labelValue[0]), "%d", s.micromove);
        else
            strcpy(labelValue[paramMicromove], "-");

        for (uint8_t slot = 0; slot < Sequencer::kStepFxSlots; slot++)
        {
            char* typeLabel = labelValue[paramFx1Type + slot * 2];
            char* valueLabel = labelValue[paramFx1Value + slot * 2];

            if (s.fx[slot].type == Sequencer::strFxConsts::FX_TYPE_NONE)
            {
                strcpy(typeLabel, "-");
                strcpy(valueLabel, "-");
            }
            else
            {
                snprintf(typeLabel,
                         sizeof(labelValue[0]),
                         "%s",
                         interfaceGlobals.fxShortNames[interfaceGlobals.fxIdToName(s.fx[slot].type)]);
                sequencer.makeFxValLabelForSeqStep(valueLabel, sizeof(labelValue[0]), slot, t, cursorStep);
            }
        }
    }
    else
    {
        for (uint8_t i = paramVolume; i < paramCount; i++)
        {
            strcpy(labelValue[i], "-");
        }
    }

    for (uint8_t i = 0; i < paramCount; i++)
    {
        const bool selected = (i == selectedParam);
        display.setControlText(label[i], (i == paramNote && beatSlice) ? "Slice" : kParamNames[i]);
        display.setControlText2(label[i], labelValue[i]);
        display.setControlColors(label[i],
                                 selected ? kSelectedLabelColors : display.getTheme().activeLabelsColors);
        display.setControlStyle(label[i],
                                controlStyleShow | controlStyleCenterX | controlStyleCenterY |
                                  controlStyleFont3 | (selected ? controlStyleBackground : 0));
        display.refreshControl(label[i]);
    }
}

void cDrumGridModule::refreshStepPadLights()
{
    // Pads columns 1-8 = tracks, rows = the 4 steps from padWindow down: same as the screen.
    const uint8_t len = patternLength();
    const bool shift = shiftLabelsShown && !sweepActive;

    for (uint8_t r = 0; r < kPadRows; r++)
    {
        const uint8_t stepIdx = padWindow + r;
        const bool playRow = (lastPlayPos >= 0 && lastPlayPos == stepIdx);

        for (uint8_t t = 0; t < kTracks; t++)
        {
            const uint8_t pad = r * 12 + t;

            if (stepIdx >= len)
            {
                padsBacklight.setBackLayer(0, 0, pad);
                padsBacklight.setFrontLayer(0, 0, pad);
                continue;
            }

            if (shift)
            {
                // Shift: lit columns = tracks playing, dark = muted (Shift + pad toggles).
                if (!mtProject.values.trackMute[t])
                    padsBacklight.setBackLayer(1, mtConfig.values.padsLightBack, pad);
                else
                    padsBacklight.setBackLayer(0, 0, pad);
                padsBacklight.setFrontLayer(0, 0, pad);
                continue;
            }

            const bool trig = sequencer.getPatternToUI()->track[t].step[stepIdx].note >= 0;
            if (trig)
                padsBacklight.setBackLayer(
                  1, mtProject.values.trackMute[t] ? mtConfig.values.padsLightBackDim : mtConfig.values.padsLightBack, pad);
            else
                padsBacklight.setBackLayer(0, 0, pad);

            const bool cursorHere = (t == cursorTrack && stepIdx == (sweepActive ? sweepEnd : cursorStep));
            if (playRow || cursorHere)
                padsBacklight.setFrontLayer(1, mtConfig.values.padsLightFront, pad);
            else
                padsBacklight.setFrontLayer(0, 0, pad);
        }
    }
}

void cDrumGridModule::lightUpPadBoard()
{
    padsBacklight.clearGlobalPads(1, 1, 1);

    refreshStepPadLights();

    // Right-hand block: FX shortcuts, or page select while Shift is held.
    if (shiftLabelsShown)
    {
        for (uint8_t p = 0; p < kMaxPages; p++)
        {
            if (p >= pageCount())
            {
                continue;
            }
            padsBacklight.setBackLayer(1, mtConfig.values.padsLightBackDim, blockIdxToPad(p));
            if (p == page)
            {
                padsBacklight.setFrontLayer(1, mtConfig.values.padsLightFront, blockIdxToPad(p));
            }
        }
    }
    else
    {
        for (uint8_t i = 0; i < kShortcutCount; i++)
        {
            padsBacklight.setBackLayer(1, mtConfig.values.padsLightBackDim, blockIdxToPad(i));
        }
    }
}

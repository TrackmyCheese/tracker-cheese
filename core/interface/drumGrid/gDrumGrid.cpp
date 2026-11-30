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

// FX value as the user thinks of it, for every FX in the list: "50%", "1/8", "+3 st",
// "L20", "Play 1:1" ... instead of the raw stored number. Falls back to the pattern
// editor's own label for list-type values (LFO speeds, arp modes, chords).
void drumGridFxValueLabel(char* out, int len, uint8_t type, uint8_t value)
{
    using F = Sequencer::strFxConsts;
    const int v = value;

    switch (type)
    {
        case F::FX_TYPE_NONE: snprintf(out, len, "-"); return;
        case F::FX_TYPE_OFF: snprintf(out, len, "Off"); return;

        // percentages
        case F::FX_TYPE_VOLUME:
        case F::FX_TYPE_GATE_LENGTH:
        case F::FX_TYPE_POSITION:
        case F::FX_TYPE_OVERDRIVE:
        case F::FX_TYPE_FILTER_LOWPASS:
        case F::FX_TYPE_FILTER_HIGHPASS:
        case F::FX_TYPE_FILTER_BANDPASS:
        case F::FX_TYPE_DELAY_SEND:
        case F::FX_TYPE_REVERB_SEND:
        case F::FX_TYPE_SWING:
            snprintf(out, len, "%d%%", v);
            return;

        case F::FX_TYPE_MICROMOVE: snprintf(out, len, "+%d%%", v); return; // later by % of a step

        case F::FX_TYPE_PANNING:
        {
            const int pan = v - 50;
            if (pan == 0)
                snprintf(out, len, "C");
            else
                snprintf(out, len, "%c%d", pan < 0 ? 'L' : 'R', pan < 0 ? -pan : pan);
            return;
        }

        case F::FX_TYPE_MICROTUNING: snprintf(out, len, "%+dc", v - 99); return; // cents
        case F::FX_TYPE_TUNE: snprintf(out, len, "%+d st", v - 24); return;     // semitones
        case F::FX_TYPE_BIT_DEPTH: snprintf(out, len, "%d bit", v); return;
        case F::FX_TYPE_SAMPLE_SLICE: snprintf(out, len, "Slice %d", v + 1); return;
        case F::FX_TYPE_REVERSE_PLAYBACK: snprintf(out, len, "%s", v ? "Reverse" : "Forward"); return;
        case F::FX_TYPE_BREAK_PATTERN: snprintf(out, len, "Break"); return;

        // random ranges: +- around the step's own value
        case F::FX_TYPE_RANDOM_NOTE: snprintf(out, len, "+-%d st", v); return;
        case F::FX_TYPE_RANDOM_INSTRUMENT: snprintf(out, len, "+-%d ins", v); return;
        case F::FX_TYPE_RANDOM_VOLUME: snprintf(out, len, "+-%d", v); return;
        case F::FX_TYPE_RANDOM_VALUE: snprintf(out, len, "%d", v); return;

        case F::FX_TYPE_TEMPO:
            if (v == sequencer.getFxMin(type))
                snprintf(out, len, "Stop");
            else
                snprintf(out, len, "%d BPM", v * 2);
            return;

        case F::FX_TYPE_CHANCE:
            if (v <= F::CHANCE_PROB_MAX)
                snprintf(out, len, "%d%%", v);
            else if (v == F::CHANCE_GROUP_WITH_LAST)
                snprintf(out, len, "With last");
            else if (v == F::CHANCE_NOT_LAST)
                snprintf(out, len, "Not last");
            else if (v >= F::CHANCE_PLAY_SKIP_START && v <= F::CHANCE_PLAY_SKIP_END)
            {
                const int idx = v - F::CHANCE_PLAY_SKIP_START;
                snprintf(out, len, "Play %d:%d", 1 + idx / F::CHANCE_CYCLE_STEPS, 1 + idx % F::CHANCE_CYCLE_STEPS);
            }
            else
            {
                const int idx = v - F::CHANCE_SKIP_PLAY_START;
                snprintf(out, len, "Skip %d:%d", 1 + idx / F::CHANCE_CYCLE_STEPS, 1 + idx % F::CHANCE_CYCLE_STEPS);
            }
            return;

        case F::FX_TYPE_ROLL:
        {
            const int period = sequencer.rollValueToPeriod(v % (F::ROLL_PERIOD_MAX + 1));
            const char* kind = "";
            switch (sequencer.getRollTypeChar(value))
            {
                case 'N': kind = " N+"; break; // notes go up
                case 'n': kind = " N-"; break; // notes go down
                case 'R': kind = " Nrnd"; break;
                case 'v': kind = " Vol-"; break; // fades out
                case 'V': kind = " Vol+"; break; // fades in
                default: break;
            }
            if (period <= 0)
                snprintf(out, len, "-");
            else
                snprintf(out, len, "1/%d%s", period, kind);
            return;
        }

        case F::FX_TYPE_SEND_CC_A:
        case F::FX_TYPE_SEND_CC_B:
        case F::FX_TYPE_SEND_CC_C:
        case F::FX_TYPE_SEND_CC_D:
        case F::FX_TYPE_SEND_CC_E:
        case F::FX_TYPE_SEND_CC_F:
            snprintf(out, len, "CC %d", v);
            return;

        case F::FX_TYPE_GLIDE:
        case F::FX_TYPE_SLIDE_UP:
        case F::FX_TYPE_SLIDE_DOWN:
        case F::FX_TYPE_AMP_ENV:
        case F::FX_TYPE_FILTER_ENV:
        case F::FX_TYPE_GRANULAR_LENGTH:
            snprintf(out, len, "%d", v); // amounts / speeds with no unit
            return;

        default:
            // LFO speeds ("1/4" ...), arp modes, MIDI chords: the pattern editor's own names.
            sequencer.makeFxValLabelWithAlgin(out, len, type, value, Sequencer::fxValLabelAlign_center);
            if (out[0] == 0)
                snprintf(out, len, "%d", v);
            return;
    }
}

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
                 "Sweep T%d %d-%d",
                 cursorTrack + 1,
                 from + 1,
                 to + 1);
        titleBar->setTitle(titleText);
        return;
    }

    snprintf(titleText,
             sizeof(titleText),
             "Grid P%03d %d/%d",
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
        snprintf(gridData.trackLabels[t], sizeof(gridData.trackLabels[t]), "%d %02d", t + 1, rowInstrument[t] + 1);

        for (uint8_t c = 0; c < kStepsPerPage; c++)
        {
            const uint8_t stepIdx = pageFirst + c;
            if (stepIdx >= len)
            {
                gridData.cells[t][c] = strDrumGridData::cellOutOfPattern;
                continue;
            }

            const Step& s = sequencer.getPatternToUI()->track[t].step[stepIdx];
            if (s.note < 0)
            {
                gridData.cells[t][c] = strDrumGridData::cellEmpty;
                continue;
            }

            const bool locked = s.instrument != rowInstrument[t] || s.fx[0].type != 0 ||
                                s.fx[1].type != 0 || s.volume >= 0 || s.micromove >= 0;
            gridData.cells[t][c] = locked ? strDrumGridData::cellLockedTrig : strDrumGridData::cellTrig;
        }
    }

    for (uint8_t i = 0; i < kStepsPerPage / 4; i++)
    {
        const int stepIdx = pageFirst + i * 4;
        if (stepIdx < len)
            snprintf(gridData.stepLabels[i], sizeof(gridData.stepLabels[i]), "%d", stepIdx + 1);
        else
            gridData.stepLabels[i][0] = 0;
    }

    // FX choices list on the right while Fx1 / Fx2 (type or value) is selected on a hit.
    gridData.listActive = 0;
    {
        const Step& cs = sequencer.getPatternToUI()->track[cursorTrack].step[cursorStep];
        const bool fxParam = selectedParam >= paramFx1Type && selectedParam <= paramFx2Value;
        if (fxParam && !sweepActive && !shiftLabelsShown && cs.note >= 0)
        {
            const uint8_t slot = (selectedParam <= paramFx1Value) ? 0 : 1;
            const bool typeList = (selectedParam == paramFx1Type || selectedParam == paramFx2Type);
            const uint8_t type = cs.fx[slot].type;
            const int mid = strDrumGridData::kListRows / 2;

            if (typeList)
            {
                int count = interfaceGlobals.fxNameCount();
                if (count <= 0)
                    count = FX_COUNT;
                const int cur = interfaceGlobals.fxIdToName(type);
                snprintf(gridData.listTitle, sizeof(gridData.listTitle), "Fx%d type", slot + 1);
                for (int i = 0; i < strDrumGridData::kListRows; i++)
                {
                    const int n = cur + i - mid;
                    if (n < 0 || n >= count)
                        gridData.listItems[i][0] = 0;
                    else
                        snprintf(gridData.listItems[i], sizeof(gridData.listItems[i]), "%s",
                                 n == 0 ? "None" : interfaceGlobals.fxShortNames[n]);
                }
                gridData.listActive = 1;
            }
            else if (type != Sequencer::strFxConsts::FX_TYPE_NONE)
            {
                const int minV = sequencer.getFxMin(type);
                const int maxV = sequencer.getFxMax(type);
                snprintf(gridData.listTitle, sizeof(gridData.listTitle), "Fx%d %s", slot + 1,
                         interfaceGlobals.fxShortNames[interfaceGlobals.fxIdToName(type)]);
                for (int i = 0; i < strDrumGridData::kListRows; i++)
                {
                    const int v = cs.fx[slot].value + i - mid;
                    if (v < minV || v > maxV)
                        gridData.listItems[i][0] = 0;
                    else
                        drumGridFxValueLabel(gridData.listItems[i], sizeof(gridData.listItems[i]), type, (uint8_t)v);
                }
                gridData.listActive = 1;
            }
        }
    }

    // A page with 16 steps or fewer (e.g. a 16-step pattern) uses the full width.
    gridData.visibleSteps = (len - pageFirst <= 16) ? 16 : kStepsPerPage;
    gridData.selectedTrack = cursorTrack;
    gridData.playCol = (lastPlayPos >= 0 && lastPlayPos / kStepsPerPage == page) ? lastPlayPos % kStepsPerPage : -1;

    const uint8_t outlinedStep = sweepActive ? sweepEnd : cursorStep;
    if (outlinedStep / kStepsPerPage == page)
    {
        gridData.cursorTrack = cursorTrack;
        gridData.cursorCol = outlinedStep % kStepsPerPage;
    }
    else
    {
        gridData.cursorTrack = -1;
        gridData.cursorCol = -1;
    }
    gridData.cursorHeld = heldTrack >= 0;

    gridData.sweepTrack = -1;
    gridData.sweepFromCol = -1;
    gridData.sweepToCol = -1;
    if (sweepActive)
    {
        const int from = sweepAnchor < sweepEnd ? sweepAnchor : sweepEnd;
        const int to = sweepAnchor < sweepEnd ? sweepEnd : sweepAnchor;
        const int pageLast = pageFirst + kStepsPerPage - 1;

        if (to >= pageFirst && from <= pageLast)
        {
            gridData.sweepTrack = cursorTrack;
            gridData.sweepFromCol = (from < pageFirst ? pageFirst : from) - pageFirst;
            gridData.sweepToCol = (to > pageLast ? pageLast : to) - pageFirst;
            gridData.sweepOpenLeft = from < pageFirst;
            gridData.sweepOpenRight = to > pageLast;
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
        drumGridFxValueLabel(labelValue[sweepParamStart], sizeof(labelValue[0]), type, (uint8_t)sweepStart);
        drumGridFxValueLabel(labelValue[sweepParamEnd], sizeof(labelValue[0]), type, (uint8_t)sweepStop);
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
                drumGridFxValueLabel(valueLabel, sizeof(labelValue[0]), s.fx[slot].type, s.fx[slot].value);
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
    // Left 8 columns: 32 steps of the selected track (lit = hit, bright = playhead / cursor).
    const uint8_t len = patternLength();
    const int8_t playCol = (lastPlayPos >= 0 && lastPlayPos / kStepsPerPage == page) ? lastPlayPos % kStepsPerPage : -1;
    const uint8_t markedStep = sweepActive ? sweepEnd : cursorStep;
    const int8_t cursorCol = (markedStep / kStepsPerPage == page) ? markedStep % kStepsPerPage : -1;

    for (uint8_t c = 0; c < kStepsPerPage; c++)
    {
        const uint8_t pad = (c / 8) * 12 + (c % 8);
        const uint8_t stepIdx = page * kStepsPerPage + c;

        const bool trig = stepIdx < len && sequencer.getPatternToUI()->track[cursorTrack].step[stepIdx].note >= 0;
        if (trig)
            padsBacklight.setBackLayer(1, mtConfig.values.padsLightBack, pad);
        else
            padsBacklight.setBackLayer(0, 0, pad);

        if (stepIdx < len && (c == playCol || c == cursorCol))
            padsBacklight.setFrontLayer(1, mtConfig.values.padsLightFront, pad);
        else
            padsBacklight.setFrontLayer(0, 0, pad);
    }

    // Right-hand block: top 8 = track select (bright = selected), bottom 8 = mutes (lit = playing).
    for (uint8_t t = 0; t < kTracks; t++)
    {
        const uint8_t trackPad = blockIdxToPad(t);
        const uint8_t mutePad = blockIdxToPad(8 + t);

        if (t >= getProjectMaxTracks())
        {
            padsBacklight.setBackLayer(0, 0, trackPad);
            padsBacklight.setFrontLayer(0, 0, trackPad);
            padsBacklight.setBackLayer(0, 0, mutePad);
            continue;
        }

        padsBacklight.setBackLayer(1, mtConfig.values.padsLightBackDim, trackPad);
        if (t == cursorTrack)
            padsBacklight.setFrontLayer(1, mtConfig.values.padsLightFront, trackPad);
        else
            padsBacklight.setFrontLayer(0, 0, trackPad);

        if (!mtProject.values.trackMute[t])
            padsBacklight.setBackLayer(1, mtConfig.values.padsLightBack, mutePad);
        else
            padsBacklight.setBackLayer(0, 0, mutePad);
    }
}

void cDrumGridModule::lightUpPadBoard()
{
    padsBacklight.clearGlobalPads(1, 1, 1);
    refreshStepPadLights();
}

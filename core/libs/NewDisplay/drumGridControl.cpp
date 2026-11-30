#include "drumGridControl.h"

#include "FT812.h"
#include "display.h"

namespace
{
// Strictly monochrome: white, black and a few greys.
constexpr uint32_t kWhite = 0xFFFFFF;
constexpr uint32_t kBlack = 0x000000;
constexpr uint32_t kEmpty = 0x141414;     // empty step (dark, so hits stand out)
constexpr uint32_t kEmptyBeat = 0x262626; // empty step on a beat (1, 5, 9, 13)
constexpr uint32_t kMuted = 0x7A7A7A;     // trig on a muted track / muted label
constexpr uint32_t kDimText = 0x9A9A9A;   // step numbers

} // namespace

cDrumGrid::cDrumGrid(strControlProperties* properties)
  : cDisplayControl(controlIdDrumGrid, 1)
{
    colorsCount = 0;
    colors = nullptr;

    if (properties == nullptr)
    {
        return;
    }

    posX = properties->x;
    posY = properties->y;
    width = properties->w;
    height = properties->h;
    value = properties->value;
    text = properties->text;
    data = (strDrumGridData*)properties->data;

    setStyle(properties->style);
}

cDrumGrid::~cDrumGrid()
{
}

void cDrumGrid::setStyle(uint32_t style)
{
    this->style = style;

    textFont = FONT_INDEX_FROM_STYLE;
    textFont = (textFont >= 0) ? textFont : 0;
    textFont = fonts[textFont].handle;
}

void cDrumGrid::setText(const char* text)
{
    this->text = text;
}

void cDrumGrid::setValue(int value)
{
    this->value = value;
}

void cDrumGrid::setColors(const uint32_t* colors)
{
    (void)colors; // always black and white
}

void cDrumGrid::setData(void* data)
{
    this->data = (strDrumGridData*)data;
}

void cDrumGrid::update()
{
    if (data == nullptr)
    {
        return;
    }

    constexpr uint8_t T = strDrumGridData::kTracks;
    constexpr uint8_t S = strDrumGridData::kSteps;

    // Layout: [track labels][32-step grid][tracks / mutes panel]
    constexpr uint16_t kLabelW = 50;
    constexpr uint16_t kPanelW = 150;
    constexpr uint16_t kHeaderH = 16;

    const uint16_t gridX = posX + kLabelW;
    const uint16_t gridW = width - kLabelW - kPanelW - 10;
    // Short pages (16 steps or fewer) stretch to fill the width instead of leaving a gap.
    const uint8_t cols = (data->visibleSteps > 0 && data->visibleSteps <= S) ? data->visibleSteps : S;
    const uint16_t pitchX = gridW / cols;
    const uint16_t pitchY = (height - kHeaderH - 8) / T;
    const uint16_t cellW = pitchX - 3;
    const uint16_t cellH = pitchY - 8;
    const uint16_t gridY = posY + kHeaderH;

    auto cellX = [&](uint8_t step) -> uint16_t { return gridX + step * pitchX; };
    auto cellY = [&](uint8_t track) -> uint16_t { return gridY + track * pitchY; };

    // Selected track: white box behind its label.
    if (data->selectedTrack >= 0 && data->selectedTrack < T)
    {
        API_COLOR(kWhite);
        API_BEGIN(RECTS);
        API_VERTEX2F(posX, cellY(data->selectedTrack));
        API_VERTEX2F(posX + kLabelW - 6, cellY(data->selectedTrack) + cellH);
        API_END();
    }

    // Track labels down the left: track number + instrument number.
    for (uint8_t t = 0; t < T; t++)
    {
        if (t == data->selectedTrack)
            API_COLOR(kBlack);
        else
            API_COLOR(data->muted[t] ? kMuted : kWhite);
        API_CMD_TEXT(posX + 4, cellY(t) + cellH / 2, textFont, OPT_CENTERY, data->trackLabels[t]);
    }

    // Step numbers over every 4th step.
    API_COLOR(kDimText);
    for (uint8_t i = 0; i < cols / 4; i++)
    {
        if (data->stepLabels[i][0] != 0)
            API_CMD_TEXT(cellX(i * 4), posY + kHeaderH / 2 - 2, textFont, OPT_CENTERY, data->stepLabels[i]);
    }

    // Cells, drawn in 4 passes so the colour only changes 4 times (small display list).
    API_BEGIN(RECTS);
    for (uint8_t pass = 0; pass < 4; pass++)
    {
        static const uint32_t passColor[4] = { kEmpty, kEmptyBeat, kMuted, kWhite };
        API_COLOR(passColor[pass]);
        for (uint8_t t = 0; t < T; t++)
        {
            for (uint8_t c = 0; c < cols; c++)
            {
                const uint8_t cell = data->cells[t][c];
                uint8_t cellPass;
                if (cell == strDrumGridData::cellOutOfPattern)
                    continue;
                if (cell == strDrumGridData::cellEmpty)
                    cellPass = (c % 4 == 0) ? 1 : 0;
                else
                    cellPass = data->muted[t] ? 2 : 3;
                if (cellPass != pass)
                    continue;

                API_VERTEX2F(cellX(c), cellY(t));
                API_VERTEX2F(cellX(c) + cellW, cellY(t) + cellH);
            }
        }
    }
    API_END();

    // Black dot in trigs that carry locks.
    API_COLOR(kBlack);
    API_POINT_SIZE(((cellW < cellH ? cellW : cellH) / 3) * 16);
    API_BEGIN(FTPOINTS);
    for (uint8_t t = 0; t < T; t++)
    {
        for (uint8_t c = 0; c < cols; c++)
        {
            if (data->cells[t][c] == strDrumGridData::cellLockedTrig)
                API_VERTEX2F(cellX(c) + cellW / 2, cellY(t) + cellH / 2);
        }
    }
    API_END();

    API_COLOR(kWhite);

    // Playhead: a white bar under the playing step.
    if (data->playCol >= 0 && data->playCol < cols)
    {
        const uint16_t barY = gridY + T * pitchY - 4;
        API_BEGIN(RECTS);
        API_VERTEX2F(cellX(data->playCol), barY);
        API_VERTEX2F(cellX(data->playCol) + cellW, barY + 3);
        API_END();
    }

    // Sweep range: a white bracket under the track's row.
    if (data->sweepTrack >= 0 && data->sweepFromCol >= 0 && data->sweepToCol >= data->sweepFromCol)
    {
        const int16_t x0 = cellX(data->sweepFromCol);
        const int16_t x1 = cellX(data->sweepToCol) + cellW;
        const int16_t yb = cellY(data->sweepTrack) + cellH + 3;

        API_LINE_WIDTH(16);
        API_BEGIN(LINE_STRIP);
        API_VERTEX2F(x0, data->sweepOpenLeft ? yb : yb - 5);
        API_VERTEX2F(x0, yb);
        API_VERTEX2F(x1, yb);
        API_VERTEX2F(x1, data->sweepOpenRight ? yb : yb - 5);
        API_END();
    }

    // Cursor / held step: white outline, thicker while held.
    if (data->cursorTrack >= 0 && data->cursorCol >= 0 && data->cursorTrack < T && data->cursorCol < cols)
    {
        const int16_t x0 = cellX(data->cursorCol) - 2;
        const int16_t y0 = cellY(data->cursorTrack) - 2;
        const int16_t x1 = cellX(data->cursorCol) + cellW + 2;
        const int16_t y1 = cellY(data->cursorTrack) + cellH + 2;

        API_LINE_WIDTH(data->cursorHeld ? 24 : 12);
        API_BEGIN(LINE_STRIP);
        API_VERTEX2F(x0, y0);
        API_VERTEX2F(x1, y0);
        API_VERTEX2F(x1, y1);
        API_VERTEX2F(x0, y1);
        API_VERTEX2F(x0, y0);
        API_END();
    }

    const uint16_t panelX = posX + width - kPanelW;

    // FX choices list (replaces the tracks / mutes panel while an FX is being edited).
    if (data->listActive)
    {
        API_COLOR(kDimText);
        API_CMD_TEXT(panelX, gridY - 2, textFont, OPT_CENTERY, data->listTitle);

        const uint16_t rowH = 32;
        const uint16_t listY = gridY + 12;
        const uint8_t mid = strDrumGridData::kListRows / 2;
        for (uint8_t i = 0; i < strDrumGridData::kListRows; i++)
        {
            if (data->listItems[i][0] == 0)
                continue;
            const uint16_t y = listY + i * rowH;
            if (i == mid)
            {
                API_COLOR(kWhite);
                API_BEGIN(RECTS);
                API_VERTEX2F(panelX, y);
                API_VERTEX2F(panelX + kPanelW - 8, y + rowH - 4);
                API_END();
                API_COLOR(kBlack);
            }
            else
            {
                API_COLOR((i == mid - 1 || i == mid + 1) ? kWhite : kMuted);
            }
            API_CMD_TEXT(panelX + (kPanelW - 8) / 2, y + (rowH - 4) / 2, textFont, OPT_CENTER, data->listItems[i]);
        }
        return;
    }

    // Right panel, laid out like the right-hand pads: tracks (top 2 x 4), mutes (bottom 2 x 4).
    const uint16_t boxW = kPanelW / 4 - 4;
    const uint16_t boxH = 30;
    static char num[8][2] = { "1", "2", "3", "4", "5", "6", "7", "8" };

    for (uint8_t section = 0; section < 2; section++)
    {
        const uint16_t topY = gridY + section * (2 * (boxH + 4) + 30);

        API_COLOR(kDimText);
        API_CMD_TEXT(panelX, topY - 2, textFont, OPT_CENTERY, section == 0 ? "Tracks" : "Mutes");

        for (uint8_t i = 0; i < 8; i++)
        {
            const uint16_t bx = panelX + (i % 4) * (boxW + 4);
            const uint16_t by = topY + 10 + (i / 4) * (boxH + 4);

            bool filled;
            bool dim;
            if (section == 0)
            {
                filled = (i == data->selectedTrack);
                dim = false;
            }
            else
            {
                filled = false;
                dim = data->muted[i]; // dark = muted
            }

            if (filled)
            {
                API_COLOR(kWhite);
                API_BEGIN(RECTS);
                API_VERTEX2F(bx, by);
                API_VERTEX2F(bx + boxW, by + boxH);
                API_END();
            }
            else
            {
                API_COLOR(dim ? kEmptyBeat : kWhite);
                API_LINE_WIDTH(12);
                API_BEGIN(LINE_STRIP);
                API_VERTEX2F(bx, by);
                API_VERTEX2F(bx + boxW, by);
                API_VERTEX2F(bx + boxW, by + boxH);
                API_VERTEX2F(bx, by + boxH);
                API_VERTEX2F(bx, by);
                API_END();
            }

            API_COLOR(filled ? kBlack : (dim ? kMuted : kWhite));
            API_CMD_TEXT(bx + boxW / 2, by + boxH / 2, textFont, OPT_CENTER, num[i]);
        }
    }
}

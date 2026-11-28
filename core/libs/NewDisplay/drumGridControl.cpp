#include "drumGridControl.h"

#include "FT812.h"
#include "display.h"

namespace
{
// Strictly monochrome: white, black and a few greys.
constexpr uint32_t kWhite = 0xFFFFFF;
constexpr uint32_t kBlack = 0x000000;
constexpr uint32_t kEmpty = 0x262626;     // empty step
constexpr uint32_t kEmptyBeat = 0x3C3C3C; // empty step on a beat (1, 5, 9, 13)
constexpr uint32_t kMuted = 0x7A7A7A;     // trig on a muted track / muted label
constexpr uint32_t kDimText = 0x9A9A9A;   // step numbers

constexpr uint16_t kHeaderHeight = 20; // track labels across the top
constexpr uint16_t kStepColWidth = 40; // step numbers down the left
constexpr uint16_t kGapX = 6;
constexpr uint16_t kGapY = 4;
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

    const uint16_t pitchX = (width - kStepColWidth) / T;
    const uint16_t pitchY = (height - kHeaderHeight) / S;
    const uint16_t cellW = pitchX - kGapX;
    const uint16_t cellH = pitchY - kGapY;
    const uint16_t gridX = posX + kStepColWidth;
    const uint16_t gridY = posY + kHeaderHeight;

    auto cellX = [&](uint8_t track) -> uint16_t { return gridX + track * pitchX; };
    auto cellY = [&](uint8_t row) -> uint16_t { return gridY + row * pitchY; };

    // Track labels across the top: track number + its instrument number.
    for (uint8_t t = 0; t < T; t++)
    {
        API_COLOR(data->muted[t] ? kMuted : kWhite);
        API_CMD_TEXT(cellX(t) + cellW / 2, posY + kHeaderHeight / 2 - 2, textFont, OPT_CENTER, data->trackLabels[t]);
    }

    // Step numbers down the left.
    API_COLOR(kDimText);
    for (uint8_t r = 0; r < S; r++)
    {
        if (data->stepLabels[r][0] != 0)
        {
            API_CMD_TEXT(gridX - 10, cellY(r) + cellH / 2, textFont, OPT_CENTERY | OPT_RIGHTX, data->stepLabels[r]);
        }
    }

    // Cells. Only emit a colour change when it actually changes to keep the display list small.
    uint32_t lastColor = 0xFFFFFFFF;
    API_BEGIN(RECTS);
    for (uint8_t r = 0; r < S; r++)
    {
        for (uint8_t t = 0; t < T; t++)
        {
            const uint8_t cell = data->cells[r][t];
            if (cell == strDrumGridData::cellOutOfPattern)
            {
                continue;
            }

            uint32_t color;
            if (cell == strDrumGridData::cellEmpty)
            {
                color = (r % 4 == 0) ? kEmptyBeat : kEmpty;
            }
            else
            {
                color = data->muted[t] ? kMuted : kWhite;
            }

            if (color != lastColor)
            {
                API_COLOR(color);
                lastColor = color;
            }

            API_VERTEX2F(cellX(t), cellY(r));
            API_VERTEX2F(cellX(t) + cellW, cellY(r) + cellH);
        }
    }
    API_END();

    // Black dot in the middle of trigs that carry locks.
    API_COLOR(kBlack);
    API_POINT_SIZE((cellH / 3) * 16);
    API_BEGIN(FTPOINTS);
    for (uint8_t r = 0; r < S; r++)
    {
        for (uint8_t t = 0; t < T; t++)
        {
            if (data->cells[r][t] == strDrumGridData::cellLockedTrig)
            {
                API_VERTEX2F(cellX(t) + cellW / 2, cellY(r) + cellH / 2);
            }
        }
    }
    API_END();

    API_COLOR(kWhite);

    // Playhead: a white marker at the left of the playing row.
    if (data->playRow >= 0 && data->playRow < S)
    {
        API_BEGIN(RECTS);
        API_VERTEX2F(gridX - 6, cellY(data->playRow));
        API_VERTEX2F(gridX - 2, cellY(data->playRow) + cellH);
        API_END();
    }

    // The 4 rows the pads are showing: a bar down the far left edge.
    if (data->padWindowRow >= 0 && data->padWindowRow < S)
    {
        const uint8_t lastRow =
          (data->padWindowRow + strDrumGridData::kPadRows - 1 < S) ? data->padWindowRow + strDrumGridData::kPadRows - 1 : S - 1;
        API_BEGIN(RECTS);
        API_VERTEX2F(posX, cellY(data->padWindowRow));
        API_VERTEX2F(posX + 3, cellY(lastRow) + cellH);
        API_END();
    }

    // Sweep range: a white bracket down the left side of the track's column.
    if (data->sweepTrack >= 0 && data->sweepFromRow >= 0 && data->sweepToRow >= data->sweepFromRow)
    {
        const int16_t xb = cellX(data->sweepTrack) - 3;
        const int16_t y0 = cellY(data->sweepFromRow);
        const int16_t y1 = cellY(data->sweepToRow) + cellH;

        API_LINE_WIDTH(16);
        API_BEGIN(LINE_STRIP);
        API_VERTEX2F(data->sweepOpenTop ? xb : xb + 8, y0);
        API_VERTEX2F(xb, y0);
        API_VERTEX2F(xb, y1);
        API_VERTEX2F(data->sweepOpenBottom ? xb : xb + 8, y1);
        API_END();
    }

    // Cursor / held step: white outline around the cell, thicker while held.
    if (data->cursorTrack >= 0 && data->cursorRow >= 0 && data->cursorTrack < T && data->cursorRow < S)
    {
        const int16_t x0 = cellX(data->cursorTrack) - 2;
        const int16_t y0 = cellY(data->cursorRow) - 2;
        const int16_t x1 = cellX(data->cursorTrack) + cellW + 2;
        const int16_t y1 = cellY(data->cursorRow) + cellH + 2;

        API_LINE_WIDTH(data->cursorHeld ? 24 : 12);
        API_BEGIN(LINE_STRIP);
        API_VERTEX2F(x0, y0);
        API_VERTEX2F(x1, y0);
        API_VERTEX2F(x1, y1);
        API_VERTEX2F(x0, y1);
        API_VERTEX2F(x0, y0);
        API_END();
    }
}

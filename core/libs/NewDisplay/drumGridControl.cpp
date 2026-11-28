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

constexpr uint16_t kLabelWidth = 80;  // row label column on the left
constexpr uint16_t kPlayheadArea = 10; // strip under the grid for the playhead
constexpr uint16_t kGap = 6;           // space between cells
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

    const uint16_t pitchX = (width - kLabelWidth) / strDrumGridData::kCols;
    const uint16_t pitchY = (height - kPlayheadArea) / strDrumGridData::kRows;
    const uint16_t cellW = pitchX - kGap;
    const uint16_t cellH = pitchY - kGap;
    const uint16_t gridX = posX + kLabelWidth;

    auto cellX = [&](uint8_t col) -> uint16_t { return gridX + col * pitchX; };
    auto cellY = [&](uint8_t row) -> uint16_t { return posY + row * pitchY; };

    // Row labels: track number + its instrument number.
    for (uint8_t r = 0; r < strDrumGridData::kRows; r++)
    {
        API_COLOR(data->muted[r] ? kMuted : kWhite);
        API_CMD_TEXT(posX + 4, cellY(r) + cellH / 2, textFont, OPT_CENTERY, data->rowLabels[r]);
    }

    // Cells. Only emit a colour change when it actually changes to keep the display list small.
    uint32_t lastColor = 0xFFFFFFFF;
    API_BEGIN(RECTS);
    for (uint8_t r = 0; r < strDrumGridData::kRows; r++)
    {
        for (uint8_t c = 0; c < strDrumGridData::kCols; c++)
        {
            const uint8_t cell = data->cells[r][c];
            if (cell == strDrumGridData::cellOutOfPattern)
            {
                continue;
            }

            uint32_t color;
            if (cell == strDrumGridData::cellEmpty)
            {
                color = (c % 4 == 0) ? kEmptyBeat : kEmpty;
            }
            else
            {
                color = data->muted[r] ? kMuted : kWhite;
            }

            if (color != lastColor)
            {
                API_COLOR(color);
                lastColor = color;
            }

            API_VERTEX2F(cellX(c), cellY(r));
            API_VERTEX2F(cellX(c) + cellW, cellY(r) + cellH);
        }
    }
    API_END();

    // Black dot in the middle of trigs that carry locks.
    API_COLOR(kBlack);
    API_POINT_SIZE((cellH / 5) * 16);
    API_BEGIN(FTPOINTS);
    for (uint8_t r = 0; r < strDrumGridData::kRows; r++)
    {
        for (uint8_t c = 0; c < strDrumGridData::kCols; c++)
        {
            if (data->cells[r][c] == strDrumGridData::cellLockedTrig)
            {
                API_VERTEX2F(cellX(c) + cellW / 2, cellY(r) + cellH / 2);
            }
        }
    }
    API_END();

    // Playhead: a white bar under the playing column.
    if (data->playCol >= 0 && data->playCol < strDrumGridData::kCols)
    {
        API_COLOR(kWhite);
        API_BEGIN(RECTS);
        const uint16_t barY = posY + strDrumGridData::kRows * pitchY;
        API_VERTEX2F(cellX(data->playCol), barY);
        API_VERTEX2F(cellX(data->playCol) + cellW, barY + 4);
        API_END();
    }

    // Sweep range: a white bracket under the track's row from the first to the last step.
    if (data->sweepRow >= 0 && data->sweepFromCol >= 0 && data->sweepToCol >= data->sweepFromCol)
    {
        const int16_t x0 = cellX(data->sweepFromCol);
        const int16_t x1 = cellX(data->sweepToCol) + cellW;
        const int16_t yb = cellY(data->sweepRow) + cellH + 2;

        API_COLOR(kWhite);
        API_LINE_WIDTH(16);
        API_BEGIN(LINE_STRIP);
        API_VERTEX2F(x0, data->sweepOpenLeft ? yb : yb - 6);
        API_VERTEX2F(x0, yb);
        API_VERTEX2F(x1, yb);
        API_VERTEX2F(x1, data->sweepOpenRight ? yb : yb - 6);
        API_END();
    }

    // Cursor / held step: white outline around the cell, thicker while held.
    if (data->cursorRow >= 0 && data->cursorCol >= 0 && data->cursorRow < strDrumGridData::kRows &&
        data->cursorCol < strDrumGridData::kCols)
    {
        const int16_t x0 = cellX(data->cursorCol) - 3;
        const int16_t y0 = cellY(data->cursorRow) - 3;
        const int16_t x1 = cellX(data->cursorCol) + cellW + 3;
        const int16_t y1 = cellY(data->cursorRow) + cellH + 3;

        API_COLOR(kWhite);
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

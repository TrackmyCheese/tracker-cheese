#ifndef LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_
#define LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_

#include "displayControls.h"

#include <stdint.h>

// Data shared between the Drum Grid module and its display control.
// The module fills it in, then calls display.refreshControl().
struct strDrumGridData
{
    static constexpr uint8_t kRows = 8;
    static constexpr uint8_t kCols = 16;

    enum enCell : uint8_t
    {
        cellEmpty = 0,
        cellTrig,
        cellLockedTrig,
        cellOutOfPattern, // past the end of the pattern
    };

    uint8_t cells[kRows][kCols]{};
    uint8_t muted[kRows]{};
    char rowLabels[kRows][8]{};

    int8_t playCol = -1;   // playhead column on this page, -1 = not on this page
    int8_t cursorRow = -1; // selected / held step
    int8_t cursorCol = -1;
    uint8_t cursorHeld = 0; // 1 while the step pad is physically held

    // Filter sweep range on this page (-1 = no sweep being set up)
    int8_t sweepRow = -1;
    int8_t sweepFromCol = -1;
    int8_t sweepToCol = -1;
    uint8_t sweepOpenLeft = 0;  // range carries on from the previous page
    uint8_t sweepOpenRight = 0; // range carries on to the next page
};

// Black and white 8 x 16 step grid.
class cDrumGrid : public cDisplayControl
{
  public:
    cDrumGrid(strControlProperties* properties = nullptr);
    virtual ~cDrumGrid();

    virtual void update();

    virtual void setStyle(uint32_t style);
    virtual void setText(const char* text);
    virtual void setValue(int value);
    virtual void setColors(const uint32_t* colors);
    virtual void setData(void* data);

  private:
    strDrumGridData* data = nullptr;
    int16_t textFont = 0;
};

#endif /* LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_ */

#ifndef LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_
#define LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_

#include "displayControls.h"

#include <stdint.h>

// Data shared between the Drum Grid module and its display control.
// Laid out like the pattern editor: tracks across (columns), steps going down (rows).
// The module fills it in, then calls display.refreshControl().
struct strDrumGridData
{
    static constexpr uint8_t kTracks = 8;  // columns
    static constexpr uint8_t kSteps = 16;  // rows on one screen page
    static constexpr uint8_t kPadRows = 4; // steps the pads show at a time

    enum enCell : uint8_t
    {
        cellEmpty = 0,
        cellTrig,
        cellLockedTrig,
        cellOutOfPattern, // past the end of the pattern
    };

    uint8_t cells[kSteps][kTracks]{};
    uint8_t muted[kTracks]{};
    char trackLabels[kTracks][8]{};
    char stepLabels[kSteps][4]{};

    int8_t playRow = -1;      // playhead row on this page, -1 = not on this page
    int8_t padWindowRow = -1; // first of the 4 rows the pads show, -1 = not on this page
    int8_t cursorTrack = -1;  // selected / held step
    int8_t cursorRow = -1;
    uint8_t cursorHeld = 0; // 1 while the step pad is physically held

    // Filter sweep range on this page (-1 = no sweep being set up)
    int8_t sweepTrack = -1;
    int8_t sweepFromRow = -1;
    int8_t sweepToRow = -1;
    uint8_t sweepOpenTop = 0;    // range carries on from the previous page
    uint8_t sweepOpenBottom = 0; // range carries on to the next page
};

// Black and white grid: 8 track columns x 16 step rows.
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

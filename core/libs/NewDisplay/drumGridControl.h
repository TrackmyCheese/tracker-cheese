#ifndef LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_
#define LIBS_NEWDISPLAY_DRUMGRIDCONTROL_H_

#include "displayControls.h"

#include <stdint.h>

// Data shared between the Drum Grid module and its display control.
// Tracks are rows, steps run left to right (32 per page), matching the pads.
// A panel on the right mirrors the right-hand pads: track select on top, mutes below.
// The module fills it in, then calls display.refreshControl().
struct strDrumGridData
{
    static constexpr uint8_t kTracks = 8;
    static constexpr uint8_t kSteps = 32; // steps on one page

    enum enCell : uint8_t
    {
        cellEmpty = 0,
        cellTrig,
        cellLockedTrig,
        cellOutOfPattern, // past the end of the pattern
    };

    uint8_t cells[kTracks][kSteps]{};
    uint8_t muted[kTracks]{};
    char trackLabels[kTracks][8]{};
    char stepLabels[kSteps / 4][4]{}; // numbers over every 4th step (1, 5, 9, ...)

    uint8_t visibleSteps = kSteps; // 16 when the page only has 16 steps or fewer: cells get wider
    int8_t selectedTrack = -1; // track the pads are editing
    int8_t playCol = -1;       // playhead step on this page, -1 = not on this page
    int8_t cursorTrack = -1;   // selected / held step
    int8_t cursorCol = -1;
    uint8_t cursorHeld = 0; // 1 while the step pad is physically held

    // While an FX type / value is being edited, the right panel shows the choices around the
    // current one (7 rows, middle one = current) instead of tracks / mutes.
    static constexpr uint8_t kListRows = 7;
    uint8_t listActive = 0;
    char listTitle[16]{};
    char listItems[kListRows][12]{};

    // Filter sweep range on this page (-1 = no sweep being set up)
    int8_t sweepTrack = -1;
    int8_t sweepFromCol = -1;
    int8_t sweepToCol = -1;
    uint8_t sweepOpenLeft = 0;  // range carries on from the previous page
    uint8_t sweepOpenRight = 0; // range carries on to the next page
};

// Black and white grid: 8 track rows x 32 steps, plus the tracks / mutes panel.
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

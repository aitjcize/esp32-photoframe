#include "battery_percent.h"

// LiPo discharge curve, interpolated linearly between points. The middle is
// flat (3.7-3.9 V holds most of the charge), so a straight 3.3-4.2 V line
// reads far too high there.
static const struct {
    int mv;
    int pct;
} curve[] = {
    {4150, 100}, {3960, 90}, {3910, 80}, {3850, 70}, {3800, 60}, {3750, 50},
    {3680, 40},  {3580, 30}, {3490, 20}, {3410, 10}, {3300, 5},  {3270, 0},
};

#define CURVE_LEN ((int) (sizeof(curve) / sizeof(curve[0])))

int battery_percent_from_mv(int mv)
{
    if (mv >= curve[0].mv)
        return 100;
    if (mv <= curve[CURVE_LEN - 1].mv)
        return 0;
    for (int i = 0; i < CURVE_LEN - 1; i++) {
        if (mv >= curve[i + 1].mv) {
            int dv = curve[i].mv - curve[i + 1].mv;
            int dp = curve[i].pct - curve[i + 1].pct;
            return curve[i + 1].pct + (mv - curve[i + 1].mv) * dp / dv;
        }
    }
    return 0;
}

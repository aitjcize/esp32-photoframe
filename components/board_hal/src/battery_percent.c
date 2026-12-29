#include "battery_percent.h"

typedef struct {
    int mv;
    int pct;
} point_t;

// LiPo discharge curve, interpolated linearly between points. The middle is
// flat (3.7-3.9 V holds most of the charge), so a straight 3.3-4.2 V line
// reads far too high there.
static const point_t lipo[] = {
    {4150, 100}, {3960, 90}, {3910, 80}, {3850, 70}, {3800, 60}, {3750, 50},
    {3680, 40},  {3580, 30}, {3490, 20}, {3410, 10}, {3300, 5},  {3270, 0},
};

// Four NiMH cells in series: flatter still, so this is coarse
static const point_t nimh_4x[] = {
    {5500, 100}, {5300, 90}, {5150, 75}, {5050, 60}, {5000, 50}, {4920, 40},
    {4840, 30},  {4760, 20}, {4600, 10}, {4400, 5},  {4200, 0},
};

static int interpolate(const point_t *curve, int len, int mv)
{
    if (mv >= curve[0].mv)
        return 100;
    if (mv <= curve[len - 1].mv)
        return 0;
    for (int i = 0; i < len - 1; i++) {
        if (mv >= curve[i + 1].mv) {
            int dv = curve[i].mv - curve[i + 1].mv;
            int dp = curve[i].pct - curve[i + 1].pct;
            return curve[i + 1].pct + (mv - curve[i + 1].mv) * dp / dv;
        }
    }
    return 0;
}

int battery_percent_from_mv(int mv)
{
    return interpolate(lipo, sizeof(lipo) / sizeof(lipo[0]), mv);
}

int battery_percent_from_mv_4x_nimh(int mv)
{
    return interpolate(nimh_4x, sizeof(nimh_4x) / sizeof(nimh_4x[0]), mv);
}

int battery_mv_beside_key(int mv, int last_mv)
{
    return mv >= 2800 && mv <= 4300 ? mv : last_mv;
}

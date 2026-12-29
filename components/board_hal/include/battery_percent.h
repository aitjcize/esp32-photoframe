#ifndef BOARD_HAL_BATTERY_PERCENT_H
#define BOARD_HAL_BATTERY_PERCENT_H

#ifdef __cplusplus
extern "C" {
#endif

// State of charge (0-100) of a single-cell LiPo from its resting voltage, on
// one discharge curve shared by every board.
int battery_percent_from_mv(int mv);

// The same for a pack of four NiMH cells in series
int battery_percent_from_mv_4x_nimh(int mv);

// A LiPo cell read through the pin of a button that pulls it to ground: a
// reading outside 2800-4300 mV was taken with the button down, so the last good
// one (or -1) stands
int battery_mv_beside_key(int mv, int last_mv);

#ifdef __cplusplus
}
#endif

#endif  // BOARD_HAL_BATTERY_PERCENT_H

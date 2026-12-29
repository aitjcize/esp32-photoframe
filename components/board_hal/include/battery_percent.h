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

#ifdef __cplusplus
}
#endif

#endif  // BOARD_HAL_BATTERY_PERCENT_H

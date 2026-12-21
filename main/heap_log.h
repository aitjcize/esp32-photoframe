#pragma once

// Log free internal RAM and PSRAM as "Heap <what>: ..." under tag (see
// heap_report.h for the line).
void heap_log(const char *tag, const char *what);

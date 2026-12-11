#include "rtc_clock.h"

#include <time.h>

time_t rtc_clock_from_legacy_local(time_t stored_as_utc)
{
    // Recover the raw fields and read them as local time, as the old firmware
    // wrote them; mktime() picks the DST offset for that date.
    struct tm fields;
    gmtime_r(&stored_as_utc, &fields);
    fields.tm_isdst = -1;
    return mktime(&fields);
}

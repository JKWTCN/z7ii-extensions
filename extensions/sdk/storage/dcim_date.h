/* SPDX-License-Identifier: MIT */
#ifndef Z72_DCIM_DATE_H
#define Z72_DCIM_DATE_H
#include "z72.h"

static inline z72_u32 dcim_days_in_month(z72_u32 year,z72_u32 month)
{
    static const unsigned char days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    return days[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0));
}

/* Zero is the unbounded endpoint for a date filter. */
static inline int dcim_date_valid(z72_u32 date)
{
    if (!date) return 1;
    z72_u32 year=1980+(date>>9),month=(date>>5)&15,day=date&31;
    return year>=2000 && year<=2099 && month>=1 && month<=12 &&
           day>=1 && day<=dcim_days_in_month(year,month);
}

#endif

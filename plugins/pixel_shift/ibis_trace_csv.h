/* SPDX-License-Identifier: MIT */
/* Card export helpers shared by the pixel-shift diagnostics. */
#include "settings_card.h"
#ifndef Z72_TRACE_DIRECTORY_ONLY
enum {
    TRACE_EXPORT_OK, TRACE_EXPORT_DIRECTORY, TRACE_EXPORT_OPEN,
    TRACE_EXPORT_WRITE, TRACE_EXPORT_CLOSE, TRACE_EXPORT_RENAME
};
static unsigned trace_export_error;
#endif
static char trace_export_path[]="B:\\" TRACE_DIR "\\TRACE.CSV";
static unsigned trace_next_directory=1;
#ifndef Z72_TRACE_DIRECTORY_ONLY
static _Alignas(64) char trace_csv_buffer[2048];

struct trace_csv {
    int file,failed;
    unsigned used;
};

static void trace_csv_flush(struct trace_csv *csv)
{
#ifdef TRACE_CSV_CANCELLED
    if (TRACE_CSV_CANCELLED()) csv->failed=1;
#endif
    if (csv->used && !csv->failed)
        csv->failed=!merge_write(csv->file,trace_csv_buffer,csv->used);
    csv->used=0;
}

static void trace_csv_char(struct trace_csv *csv,char c)
{
    trace_csv_buffer[csv->used++]=c;
    if (csv->used==sizeof(trace_csv_buffer)) trace_csv_flush(csv);
}

static void trace_csv_text(struct trace_csv *csv,const char *s)
{
    while (*s) trace_csv_char(csv,*s++);
}

static void trace_csv_uint(struct trace_csv *csv,unsigned n)
{
    char digits[10];
    unsigned count=0;
    do {
        digits[count++]=(char)('0'+n%10u);
        n/=10u;
    } while (n);
    while (count) trace_csv_char(csv,digits[--count]);
}

static void trace_csv_fields(struct trace_csv *csv,const unsigned *values,unsigned count)
{
    for (unsigned i=0;i<count;++i) {
        trace_csv_char(csv,',');
        trace_csv_uint(csv,values[i]);
    }
}
#endif

static int trace_csv_directory(void)
{
    /* Only create files inside a directory we just reserved. A partial or
     * previously exported group keeps its directory across camera restarts. */
    char dir[]="B:\\" TRACE_DIR;
    dir[0]=z72_settings_drive;
    for (unsigned tries=0;tries<999999u;++tries) {
#ifdef TRACE_CSV_CANCELLED
        if (TRACE_CSV_CANCELLED()) return 0;
#endif
        unsigned n=trace_next_directory++;
        if (trace_next_directory>999999u) trace_next_directory=1;
        for (unsigned i=sizeof(dir)-1;i>sizeof(dir)-7u;) {
            dir[--i]=(char)('0'+n%10u);
            n/=10u;
        }
        if (!CALL(0x105bedc5u,int,const char *)(dir)) continue;
        if (CALL(0x105bec39u,int,const char *,z72_u32)(dir,0)) {
            if (!CALL(0x105bedc5u,int,const char *)(dir)) continue;
            return 0;
        }
        for (unsigned i=0;i<sizeof(dir)-1;++i) trace_export_path[i]=dir[i];
        return 1;
    }
    return 0;
}

#ifndef Z72_TRACE_DIRECTORY_ONLY
static int trace_csv_open(struct trace_csv *csv,char *temp)
{
    trace_export_error=TRACE_EXPORT_DIRECTORY;
    if (!trace_csv_directory()) return 0;
    for (unsigned i=0;i<sizeof(trace_export_path);++i) temp[i]=trace_export_path[i];
    temp[sizeof(trace_export_path)-4]='T';
    temp[sizeof(trace_export_path)-3]='M';
    temp[sizeof(trace_export_path)-2]='P';
    trace_export_error=TRACE_EXPORT_OPEN;
#ifdef TRACE_CSV_CANCELLED
    if (TRACE_CSV_CANCELLED()) return 0;
#endif
    *csv=(struct trace_csv){CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0),0,0};
    return csv->file>=0;
}

static int trace_csv_finish(struct trace_csv *csv,const char *temp)
{
    trace_csv_flush(csv);
    int closed=CALL(0x105be9ddu,z72_u32,int)(csv->file)==0;
    if (csv->failed || !closed) {
        trace_export_error=csv->failed ? TRACE_EXPORT_WRITE : TRACE_EXPORT_CLOSE;
        return 0;
    }
    trace_export_error=TRACE_EXPORT_RENAME;
#ifdef TRACE_CSV_CANCELLED
    if (TRACE_CSV_CANCELLED()) return 0;
#endif
    if (CALL(0x105beb5bu,z72_u32,const char *,const char *)(temp,trace_export_path)) return 0;
    trace_export_error=TRACE_EXPORT_OK;
    return 1;
}
#endif

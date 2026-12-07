/* SPDX-License-Identifier: MIT */
/* The calibration task owns the CSV buffer and output file. */
static char trace_export_path[]="B:\\" TRACE_DIR "\\TRACE.CSV";
static unsigned trace_next_directory=1;
static _Alignas(64) char trace_csv_buffer[2048];

struct trace_csv {
    int file,failed;
    unsigned used;
};

static void trace_csv_flush(struct trace_csv *csv)
{
    if (z72_photo_powering_off()) csv->failed=1;
    if (csv->used && !csv->failed) {
        z72_u32 actual=0;
        const struct { z72_u32 kind; const void *buffer; z72_u32 capacity; } request={1,trace_csv_buffer,csv->used};
        CALL(0x1034f9edu,void,const void *,z72_u32)(trace_csv_buffer,sizeof(trace_csv_buffer));
        csv->failed=CALL(0x105bea79u,z72_u32,int,const void *,z72_u32,z72_u32 *)(
            csv->file,&request,csv->used,&actual) || actual!=csv->used;
    }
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

static int trace_csv_directory(void)
{
    /* Only create files inside a directory we just reserved. A partial or
     * previously exported group keeps its directory across camera restarts. */
    char dir[]="B:\\" TRACE_DIR;
    dir[0]=extension_settings_module_drive();
    if (!dir[0]) return 0;
    for (unsigned tries=0;tries<999999u;++tries) {
        if (z72_photo_powering_off()) return 0;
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

static int trace_csv_open(struct trace_csv *csv,char *temp)
{
    if (!trace_csv_directory()) return 0;
    for (unsigned i=0;i<sizeof(trace_export_path);++i) temp[i]=trace_export_path[i];
    temp[sizeof(trace_export_path)-4]='T';
    temp[sizeof(trace_export_path)-3]='M';
    temp[sizeof(trace_export_path)-2]='P';
    if (z72_photo_powering_off()) return 0;
    *csv=(struct trace_csv){CALL(0x105beb2bu,int,const char *,z72_u32)(temp,0),0,0};
    return csv->file>=0;
}

static int trace_csv_finish(struct trace_csv *csv,const char *temp)
{
    trace_csv_flush(csv);
    int closed=CALL(0x105be9ddu,z72_u32,int)(csv->file)==0;
    if (csv->failed || !closed) return 0;
    if (z72_photo_powering_off()) return 0;
    if (CALL(0x105beb5bu,z72_u32,const char *,const char *)(temp,trace_export_path)) return 0;
    return 1;
}

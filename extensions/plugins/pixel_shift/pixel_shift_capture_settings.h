/* SPDX-License-Identifier: MIT */
enum {
    PIXEL_SELF_TIMER = 0x0008, PIXEL_RELEASE_MODE = 0x0209,
    PIXEL_RAW_COMPRESSION = 0x0506, PIXEL_RAW_DEPTH = 0x0507,
    PIXEL_VR_MODE = 0x056d, PIXEL_VR_EFFECTIVE = 0x1698,
    PIXEL_VR_OFF = 0, PIXEL_VR_ON = 1,
    PIXEL_SILENT_PHOTOGRAPHY = 0x057a, PIXEL_SILENT_ON = 1,
    PIXEL_BRACKETING_TYPE = 0x056f, PIXEL_BRACKETING_FLASH_ONLY = 2,
    PIXEL_BRACKETING_COUNT = 0x0570, PIXEL_BRACKETING_PROGRAM = 0x057d,
    PIXEL_RAW_UNCOMPRESSED = 0, PIXEL_RAW_14_BIT = 1
};

/* Photo shooting menu and PTP use the same native property writer. */
static const struct {
    z72_u32 property, value, maximum;
} pixel_capture_settings[] = {
    {PIXEL_RAW_DEPTH, PIXEL_RAW_14_BIT, 1},
    {PIXEL_RAW_COMPRESSION, PIXEL_RAW_UNCOMPRESSED, 2},
    {PIXEL_SILENT_PHOTOGRAPHY, PIXEL_SILENT_ON, 1},
    /* The native release menu clears the self-timer before selecting S.
     * The continuous subtype (0x020a) stays selected for restoration. */
    {PIXEL_SELF_TIMER, 0, 1},
    {PIXEL_RELEASE_MODE, 0, 4},
};
enum {
    PIXEL_SETTINGS_COUNT = sizeof(pixel_capture_settings)/sizeof(pixel_capture_settings[0]),
    PIXEL_RESTORE_VR = 1u<<PIXEL_SETTINGS_COUNT
};
static z72_u32 pixel_settings_saved[PIXEL_SETTINGS_COUNT];
static unsigned pixel_settings_restore_mask;

static int pixel_settings_idle(void)
{
    return !z72_photo_powering_off() && PIXEL_LOAD(pixel_job)!=2 && z72_photo_capture_idle();
}

static void pixel_settings_restore_vr(void)
{
    if (!(PIXEL_LOAD(pixel_settings_restore_mask)&PIXEL_RESTORE_VR) || !pixel_settings_idle()) return;
    /* Leave a mode selected by the user or lens alone. Return our temporary
     * mode through the stock setter only after the last VR request drains. */
    if (z72_photo_property(PIXEL_VR_MODE)!=PIXEL_VR_ON ||
        (!WORD(VR_CAPTURE_PENDING) && bus_idle() && z72_photo_set_property(PIXEL_VR_MODE,PIXEL_VR_OFF)))
        __atomic_fetch_and(&pixel_settings_restore_mask,~PIXEL_RESTORE_VR,__ATOMIC_RELEASE);
}

static int pixel_settings_restore(void)
{
    if (!PIXEL_LOAD(pixel_settings_restore_mask)) return 1;
    if (!pixel_settings_idle()) return 0;
    pixel_settings_restore_vr();
    for (unsigned i=PIXEL_SETTINGS_COUNT;i--;) {
        unsigned bit=1u<<i;
        if (!(PIXEL_LOAD(pixel_settings_restore_mask)&bit)) continue;
        z72_u32 property=pixel_capture_settings[i].property;
        /* Keep any setting that has changed since this group set it. */
        if (z72_photo_property(property)!=pixel_capture_settings[i].value ||
            z72_photo_set_property(property,pixel_settings_saved[i]))
            __atomic_fetch_and(&pixel_settings_restore_mask,~bit,__ATOMIC_RELEASE);
    }
    return !PIXEL_LOAD(pixel_settings_restore_mask);
}

static int pixel_settings_prepare_vr(void)
{
    if (z72_photo_property(PIXEL_VR_EFFECTIVE)!=PIXEL_VR_OFF ||
        z72_photo_property(PIXEL_VR_MODE)!=PIXEL_VR_OFF) return 1;

    /* The stock VR menu and PTP descriptor use this capability list. The
     * access flag protects lens-controlled modes, including FTZ switches. */
    z72_u32 values[4];
    struct {
        z72_u32 factory,read_only,count;
        z72_u32 *values;
    } choices={.values=values};
    if (!CALL(0x101011f5u,int,z72_u32,void *,z72_u32)(PIXEL_VR_MODE,&choices,sizeof(values)) ||
        choices.read_only || choices.count>sizeof(values)/sizeof(*values)) return 1;
    unsigned modes=0;
    for (z72_u32 i=0;i<choices.count;++i)
        if (values[i]<=PIXEL_VR_ON) modes|=1u<<values[i];
    if (modes!=((1u<<PIXEL_VR_OFF)|(1u<<PIXEL_VR_ON))) return 1;

    /* Mark ownership before the call so an applied write is rolled back
     * even if its return or readback reports a failure. */
    __atomic_fetch_or(&pixel_settings_restore_mask,PIXEL_RESTORE_VR,__ATOMIC_RELEASE);
    return z72_photo_set_property(PIXEL_VR_MODE,PIXEL_VR_ON);
}

static int pixel_settings_prepare(void)
{
    if (z72_photo_powering_off() || !pixel_settings_restore()) return 0;
    /* Stock silent-photography transitions clear a flash-only bracket. */
    if (z72_photo_property(PIXEL_SILENT_PHOTOGRAPHY)!=PIXEL_SILENT_ON &&
        z72_photo_property(PIXEL_BRACKETING_TYPE)==PIXEL_BRACKETING_FLASH_ONLY &&
        (z72_photo_property(PIXEL_BRACKETING_COUNT) || z72_photo_property(PIXEL_BRACKETING_PROGRAM)))
        return 0;
    for (unsigned i=0;i<PIXEL_SETTINGS_COUNT;++i) {
        pixel_settings_saved[i]=z72_photo_property(pixel_capture_settings[i].property);
        if (pixel_settings_saved[i]>pixel_capture_settings[i].maximum) return 0;
    }
    for (unsigned i=0;i<PIXEL_SETTINGS_COUNT;++i) {
        z72_u32 value=pixel_capture_settings[i].value;
        if (pixel_settings_saved[i]==value) continue;
        __atomic_fetch_or(&pixel_settings_restore_mask,1u<<i,__ATOMIC_RELEASE);
        if (!z72_photo_set_property(pixel_capture_settings[i].property,value)) return 0;
    }
    return pixel_settings_prepare_vr();
}

static int pixel_settings_match(void)
{
    if ((PIXEL_LOAD(pixel_settings_restore_mask)&PIXEL_RESTORE_VR) &&
        z72_photo_property(PIXEL_VR_MODE)!=PIXEL_VR_ON) return 0;
    for (unsigned i=0;i<PIXEL_SETTINGS_COUNT;++i)
        if (z72_photo_property(pixel_capture_settings[i].property)!=pixel_capture_settings[i].value)
            return 0;
    return 1;
}

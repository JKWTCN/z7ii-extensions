/* SPDX-License-Identifier: MIT */
#include "wide.h"
#include "photo_af.h"
#include "subject_af.h"
#include "extension_settings.h"
#include "icons.h"

enum { WIDTH_BITS=6, SUBJECT_SHIFT=12, PRESET_BITS=14, SELECTION_SHIFT=28, SUBJECT_HIGH_SHIFT=30,
       PRESET_MASK=(1u<<PRESET_BITS)-1, SELECTION_MASK=3u<<SELECTION_SHIFT,
       DEFAULT_PRESETS=WIDE_STOCK|(WIDE_STOCK<<WIDTH_BITS)|(1u<<SUBJECT_SHIFT)|
           ((WIDE_STOCK|(WIDE_STOCK<<WIDTH_BITS)|(2u<<SUBJECT_SHIFT))<<PRESET_BITS) };
static u32 configuration=DEFAULT_PRESETS,movie_preset,active,active_bank,pending[2],live_size;
static int changing,geometry_pending;
static const struct wide_subject_provider *providers[WIDE_SUBJECT_COUNT-WIDE_SUBJECT_BIRDS];
static const struct wide_subject_provider *active_provider;

int wide_register_subject(unsigned id,const struct wide_subject_provider *provider)
{
    if (id<WIDE_SUBJECT_BIRDS || id>=WIDE_SUBJECT_COUNT || wide_subject_provider(id)) return 0;
    providers[id-WIDE_SUBJECT_BIRDS]=provider;
    return 1;
}

const struct wide_subject_provider *wide_subject_provider(unsigned id)
{
    return id>=WIDE_SUBJECT_BIRDS && id<WIDE_SUBJECT_COUNT ? providers[id-WIDE_SUBJECT_BIRDS] : 0;
}

static u32 backing_subject(u32 subject)
{
    const struct wide_subject_provider *provider=wide_subject_provider(subject);
    return provider ? provider->backing_subject : subject;
}

static int prepare_subject(u32 subject)
{
    const struct wide_subject_provider *provider=wide_subject_provider(subject);
    return subject<WIDE_SUBJECT_BIRDS || (provider && provider->prepare());
}

static void activate_subject(u32 bank,u32 subject)
{
    const struct wide_subject_provider *provider=wide_subject_provider(subject);
    if (active_provider && active_provider!=provider) z72_subject_af_set(active_provider->detector,0,active_bank);
    if (provider) z72_subject_af_set(provider->detector,Z72_SUBJECT_AF_WIDE,bank);
    active_provider=provider;
}

static u32 pack(u32 size,u32 subject)
{
    return (size&255u)|((size>>8)<<WIDTH_BITS)|((subject&3u)<<SUBJECT_SHIFT);
}

static u32 selected_preset(u32 word) { return (word&SELECTION_MASK)>>SELECTION_SHIFT; }
static u32 unpack_subject(u32 word,unsigned index)
{
    return ((word>>(index*PRESET_BITS+SUBJECT_SHIFT))&3u)|
           (((word>>(SUBJECT_HIGH_SHIFT+index))&1u)<<2);
}

static int valid(u32 value)
{
    if (selected_preset(value)>2) return 0;
    for (unsigned i=0;i<2;i++) {
        u32 size=value>>(i*PRESET_BITS);
        u32 width=size&63u,height=(size>>WIDTH_BITS)&63u;
        if (width<WIDE_MIN || width>WIDE_MAX || height<WIDE_MIN || height>WIDE_MAX ||
            unpack_subject(value,i)>=WIDE_SUBJECT_COUNT) return 0;
    }
    return 1;
}
static struct extension_settings_file file=Z72_EXTENSION_SETTINGS("WIDEAF",0x31464157u,valid);

static void deactivate(void)
{
    active=0;
    activate_subject(active_bank,0);
    __atomic_store_n(&live_size,0,__ATOMIC_RELEASE);
    geometry_pending=1;
}

static void suspend(void)
{
    pending[active_bank]=active;
    deactivate();
}

static int restore(const u32 *words,u32 count)
{
    (void)count;
    if (changing) return 0;
    if (active) deactivate();
    configuration=words[0];
    pending[Z72_AF_PHOTO]=selected_preset(configuration);
    return 1;
}

/* Both presets already use every bit of WIDEAF. Keep the shared dimensions
 * and subjects there, with a separate selection for movie mode. */
static int valid_movie(u32 value) { return value<=2; }
static struct extension_settings_file movie_file=Z72_EXTENSION_SETTINGS("WIDEMOV",0x314d4157u,valid_movie);
static int restore_movie(const u32 *words,u32 count)
{
    (void)count;
    if (changing) return 0;
    if (active && active_bank==Z72_AF_MOVIE) deactivate();
    pending[Z72_AF_MOVIE]=movie_preset=words[0];
    return 1;
}

static const u32 defaults[]={DEFAULT_PRESETS},movie_defaults[]={0};
static const struct extension_settings_profile profiles[]={
    {.file=&file,.defaults=defaults,.count=1,.restore=restore,.user_slot_selection_mask=SELECTION_MASK},
    {.file=&movie_file,.defaults=movie_defaults,.count=1,.restore=restore_movie,.user_slot_selection_mask=3u},
    {0},
};

u32 wide_size(unsigned index)
{
    u32 bits=configuration>>(index*PRESET_BITS);
    return (bits&63u)|(((bits>>WIDTH_BITS)&63u)<<8);
}
u32 wide_subject(unsigned index) { return unpack_subject(configuration,index); }

static int matches(u32 bank,u32 preset)
{
    return z72_af_available(bank) && z72_af_area(bank)==Z72_SUBJECT_AF_WIDE &&
        z72_af_subject(bank,Z72_SUBJECT_AF_WIDE)==backing_subject(wide_subject(preset-1));
}

static int save(u32 value)
{
    if (value!=configuration && !extension_settings_save(&file,value)) return 0;
    configuration=value;
    return 1;
}

static int save_selection(u32 bank,u32 preset)
{
    if (bank==Z72_AF_PHOTO) return save((configuration&~SELECTION_MASK)|(preset<<SELECTION_SHIFT));
    if (movie_preset!=preset && !extension_settings_save(&movie_file,preset)) return 0;
    movie_preset=preset;
    return 1;
}

/* The GUI owns the AF banks. The draw task only reads the size after the
 * corresponding banks have been published. A busy AF lock is retried on GUI. */
static int apply_size(u32 bank,u32 size)
{
    int failed=size ? wide_geometry_set(size&255u,size>>8) : wide_geometry_clear();
    if (!failed) __atomic_store_n(&live_size,size|(bank<<16),__ATOMIC_RELEASE);
    return !failed;
}

u32 wide_af_live_scale(void)
{
    u32 value=__atomic_load_n(&live_size,__ATOMIC_ACQUIRE);
    return (value>>16)==z72_af_selector() ? value&65535u : 0;
}

enum { RESTORE,SELECT,EDIT };
static int activate(u32 bank,u32 preset,u32 size,u32 subject,u32 action,u32 next)
{
    if (changing || !z72_af_available(bank) || !prepare_subject(subject) || z72_af_bank()!=bank) return 0;
    u32 prop=z72_af_area_property(bank),sub=z72_af_subject_property(bank,Z72_SUBJECT_AF_WIDE);
    u32 old_area=z72_af_read(prop),old_subject=z72_af_read(sub);
    changing=1;
    int ok=apply_size(bank,size);
    if (ok) {
        ok=z72_af_write(prop,Z72_SUBJECT_AF_WIDE) && z72_af_write(sub,backing_subject(subject)) &&
            z72_af_bank()==bank && (action==EDIT ? save(next) : action==RESTORE || save_selection(bank,preset));
        if (ok) {
            if (active && active_bank!=bank) pending[active_bank]=active;
            activate_subject(bank,subject);
            active_bank=bank;
            active=preset;
            pending[bank]=0;
            geometry_pending=0;
        } else {
            z72_af_write(sub,old_subject);
            z72_af_write(prop,old_area);
            geometry_pending=!apply_size(active_bank,active ? wide_size(active-1) : 0);
        }
    }
    changing=0;
    return ok;
}

static int select_preset(u32 bank,u32 preset)
{
    return activate(bank,preset,wide_size(preset-1),wide_subject(preset-1),SELECT,0);
}
static int select_c1(u32 bank) { return select_preset(bank,1); }
static int select_c2(u32 bank) { return select_preset(bank,2); }
static int selected_c1(u32 bank) { return active==1 && active_bank==bank && !changing && matches(bank,1); }
static int selected_c2(u32 bank) { return active==2 && active_bank==bank && !changing && matches(bank,2); }
static u32 backing_row(u32 bank) { return 4u+z72_af_subject(bank,Z72_SUBJECT_AF_WIDE); }

static int leave(u32 bank)
{
    if (changing) return 0;
    /* A dial detent can run before the first live update of the new bank.
     * Return the shared geometry to Nikon before choosing a normal area. */
    if (active && active_bank!=bank && z72_af_bank()==bank) suspend();
    if (active && active_bank!=bank) {
        if (!save_selection(bank,0)) return 0;
        pending[bank]=0;
        return 1;
    }
    int owned=active && active_bank==bank;
    if ((owned || geometry_pending) && !apply_size(bank,0)) return 0;
    if (!save_selection(bank,0)) {
        if (owned) geometry_pending=!apply_size(bank,wide_size(active-1));
        return 0;
    }
    pending[bank]=0;
    if (owned) deactivate();
    geometry_pending=0;
    return 1;
}

int wide_save_preset(unsigned index,u32 size,u32 subject)
{
    if (index>=2 || (subject>=WIDE_SUBJECT_BIRDS && !wide_subject_provider(subject))) return 0;
    u32 shift=index*PRESET_BITS;
    u32 high=SUBJECT_HIGH_SHIFT+index;
    u32 next=(configuration&~((PRESET_MASK<<shift)|(1u<<high)))|(pack(size,subject)<<shift)|((subject>>2)<<high);
    return active==index+1 ? activate(active_bank,active,size,subject,EDIT,next) : save(next);
}

static void update(void)
{
    wide_display_update();
    if (changing) return;
    u32 bank=z72_af_bank();
    if (active && bank!=active_bank) suspend();
    else if (active && !matches(bank,active) && bank==z72_af_bank()) {
        deactivate();
        save_selection(bank,0);
    }
    if (geometry_pending) geometry_pending=!apply_size(active_bank,active ? wide_size(active-1) : 0);
    if (bank==Z72_AF_SWITCHING || !pending[bank] || !z72_photo_af_live_ready() ||
        z72_photo_af_selected_target()) return;
    u32 preset=pending[bank];
    activate(bank,preset,wide_size(preset-1),wide_subject(preset-1),RESTORE,0);
}

static struct z72_photo_af_area areas[]={
    {.target=11,.base_row=4,.available=z72_af_available,.selected=selected_c1,.select=select_c1,.leave=leave,.backing_row=backing_row},
    {.target=12,.base_row=4,.available=z72_af_available,.selected=selected_c2,.select=select_c2,.leave=leave,.backing_row=backing_row},
    {0}
};
#define IMAGE(data) {0x100,sizeof(data),{0,0},data}
static const struct z72_icon_resource images[]={
    IMAGE(wide_c1_foreground),IMAGE(wide_c1_outline),IMAGE(wide_c2_foreground),IMAGE(wide_c2_outline)
};
static void bind(u32 after_labels,u32 icon)
{
    for (u32 i=0;i<2;i++) {
        areas[i].label=after_labels-TEXT_COUNT+TEXT_C1+i;
        areas[i].icon=icon+i*2;
        areas[i].outline=areas[i].icon+1;
    }
}
static const struct z72_menu_resources resources={.icons=4,.images=images,.bind=bind};
static int ready(void)
{
    return wide_geometry_ready() && wide_display_ready() && WORD(0x1187c510u)==3;
}
__attribute__((visibility("hidden"))) const struct z72_feature z72_custom_wide_af={
    .setup=&wide_menu,.resources=&resources,.photo_af=areas,.settings_profiles=profiles,
    .prepare_hooks=ready,.install_hooks=wide_display_install,.update_live=update,
    .diagnostics=&wide_display_diagnostics
};

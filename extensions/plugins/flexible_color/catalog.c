/* SPDX-License-Identifier: MIT */
#include "flexible.h"
#include "flexible_cloud.h"
#include "np3_calibration.h"
#include "card_read.h"
#include "extension_settings.h"
#include "np3_sd_scan.h"

struct cloud_catalog_storage *cloud_catalog;
u32 cloud_profile_count,cloud_catalog_pending;
static unsigned char *cloud_file_data;
static struct z72_np3_calibration_file *cloud_calibration;
static void *cloud_calibration_owner;

enum { CLOUD_SELECTION_WORDS=31 };
union cloud_selection_record {
    struct {
        u32 bytes,hash,slot;
        char filename[CLOUD_FILENAME];
        unsigned short reserved;
    } item;
    u32 words[CLOUD_SELECTION_WORDS];
};
_Static_assert(sizeof(union cloud_selection_record)==sizeof(u32)*CLOUD_SELECTION_WORDS,
               "Picture Control selection record");

static union cloud_selection_record saved;
static struct extension_settings_file color_settings=Z72_EXTENSION_SETTINGS("COLORDEV",0x3150435au,0);

static int cloud_valid_selection(const u32 *words,u32 count)
{
    if(count!=CLOUD_SELECTION_WORDS) return 0;
    const union cloud_selection_record *record=(const void *)words;
    if(!record->item.bytes) {
        for(u32 i=1;i<count;++i)
            if(words[i]) return 0;
        return 1;
    }
    if(record->item.bytes<8 || record->item.bytes>=CLOUD_NP3_CAPACITY ||
       !record->item.slot || record->item.slot>CLOUD_CANDIDATES || record->item.reserved)
        return 0;
    const char *name=record->item.filename;
    u32 length=0;
    for(;length<CLOUD_FILENAME && name[length];++length) {
        unsigned char ch=(unsigned char)name[length];
        if(ch<' ' || ch>'~' || ch=='/' || ch=='\\' || ch==':') return 0;
    }
    return length>4 && length<CLOUD_FILENAME && name[length-4]=='.' &&
           (name[length-3]|32)=='n' && (name[length-2]|32)=='p' && name[length-1]=='3';
}

static u32 cloud_read_file(const char *path,void *buffer,u32 capacity)
{
    u32 file[10];
    if(!card_open(file,path)) return 0;
    u32 bytes=file[6];
    int read=!file[7] && bytes && bytes<capacity && card_read(file,buffer,(bytes+64u)&~63u,bytes,1);
    return card_close(file) && read ? bytes : 0;
}

static void cloud_read_calibration(char drive)
{
    char path[]="?:\\Z72NPCAL.BIN";
    path[0]=drive;
    u32 file[10];
    if(!card_open(file,path)) return;

    u32 bytes=file[6];
    void *owner=0;
    struct z72_np3_calibration_file *data=0;
    int read=0;
    if(!file[7] && bytes<=UINT32_MAX-127u && z72_cal_size_valid(bytes)) {
        /* Include the EOF probe and alignment padding for the native read. */
        u32 capacity=(bytes+64u)&~63u;
        owner=FN(0x1034fe31u,void *,u32,u32)(capacity+63u,0);
        if(owner) {
            data=(void *)(((u32)owner+63u)&~63u);
            read=card_read(file,data,capacity,bytes,1);
        }
    }
    if(card_close(file) && read && z72_cal_count(data,bytes)) {
        cloud_calibration_owner=owner;
        cloud_calibration=data;
    } else if(owner) {
        FN(0x1034fe7fu,void,void *)(owner);
    }
}

void *cloud_allocate_storage(void)
{
    /* Use the same native heap and 64-byte alignment as the SD loader. */
    struct cloud_storage {
        _Alignas(64) unsigned char file_data[CLOUD_NP3_CAPACITY];
        struct cloud_style_storage style;
        struct cloud_catalog_storage catalog;
    };
    void *owner=FN(0x1034fe31u,void *,u32,u32)(sizeof(struct cloud_storage)+63u,0);
    if(!owner) return 0;
    struct cloud_storage *storage=(void *)(((u32)owner+63u)&~63u);
    /* Entries are filled by the scanner. Only the cache flags and table
     * state need initialization before the first native callback. */
    for(u32 i=0;i<CLOUD_BOOT_INDEX;++i) storage->catalog.style_prepared[i]=0;
    unsigned char *states=(void *)storage->style.states;
    for(u32 i=0;i<sizeof(storage->style.states);++i) states[i]=0;
    cloud_file_data=storage->file_data;
    cloud_style=&storage->style;
    cloud_catalog=&storage->catalog;
    cloud_filenames=storage->catalog.filenames;
    return owner;
}

void cloud_discard_storage(void *owner)
{
    FN(0x1034fe7fu,void,void *)(owner);
    if(cloud_calibration_owner)
        FN(0x1034fe7fu,void,void *)(cloud_calibration_owner);
    cloud_calibration_owner=0;
    cloud_style=0;
    cloud_catalog=0;
    cloud_file_data=0;
    cloud_calibration=0;
    cloud_filenames=0;
}

u32 cloud_prepare_style(u32 index)
{
    u32 slot=index-1u;
    if(cloud_catalog->profiles[slot].profile.base!=Z72_NP3_FLEXIBLE_BASE ||
       __atomic_load_n(&cloud_catalog->style_prepared[slot],__ATOMIC_ACQUIRE))
        return 0;
    FN(0x103d5919u,void,u32 *)(cloud_style_mutex);
    u32 failed=0;
    if(!cloud_catalog->style_prepared[slot]) {
        failed=z72_cloud_prepare(&cloud_catalog->profiles[slot].profile,&cloud_catalog->profiles[slot].style);
        if(!failed) {
            if(cloud_calibration) {
                const struct z72_np3_calibration *record=z72_cal_find(cloud_calibration,
                    cloud_catalog->profiles[slot].file_bytes,cloud_catalog->profiles[slot].file_hash);
                if(record)
                    z72_cal_apply(&cloud_catalog->profiles[slot].style,record);
            }
            __atomic_store_n(&cloud_catalog->style_prepared[slot],1,__ATOMIC_RELEASE);
        }
    }
    FN(0x103d58fbu,void,u32 *)(cloud_style_mutex);
    return failed;
}

static u32 cloud_load_entry(const char *path,u32 index)
{
    struct z72_np3_flexible *parsed=&cloud_catalog->scan_profile;
    u32 bytes=cloud_read_file(path,cloud_file_data,CLOUD_NP3_CAPACITY);
    if(bytes<8u || z72_np3_parse(cloud_file_data,bytes,parsed,CLOUD_PC_RED)!=Z72_NP3_OK ||
       !cloud_english_name(parsed->name))
        return 0;
    u32 file_hash=z72_np3_hash(cloud_file_data,bytes);
    if(index==CLOUD_BOOT_INDEX-1u && (bytes!=saved.item.bytes || file_hash!=saved.item.hash))
        return 0;
    struct cloud_pc_record *native=&cloud_catalog->profiles[index].native;
    if(parsed->base==CLOUD_PC_RED) {
        /* Camera-compatible Creative Red has its own native parameters.
         * The first 0x54 bytes are the native runtime descriptor input. */
        u32 imported[0x2a4/sizeof(u32)];
        if(parsed->has_curve || FN(0x10360f19u,u32,u32)(0xb188b2e4u)!=1)
            return 0;
        FN(0x10361035u,void,void *,u32)(imported,sizeof(imported));
        u32 ok=FN(0x103d7eebu,u32,const char *,void *)(path,imported);
        FN(0x10360f13u,void,u32)(0xb188b2e4u);
        if(ok!=1 || (imported[20]&0xffffu)!=CLOUD_PC_RED)
            return 0;
        const char *name=(const char *)imported;
        for(u32 i=0;i<sizeof(native->name);++i)
            if(name[i]!=parsed->name[i])
                return 0;
        z72_style_copy(native,imported,sizeof(*native));
    } else {
        if(!z72_cloud_profile_supported(parsed))
            return 0;
        if(FN(0x103d72d1u,u32,u32,struct cloud_pc_record *)(0,native)!=1 ||
           native->base!=CLOUD_PC_AUTO)
            return 0;
    }
    z72_style_copy(native->name,parsed->name,sizeof(native->name));
    native->named=1;
    z72_style_copy(&cloud_catalog->profiles[index].profile,parsed,sizeof(*parsed));
    cloud_catalog->profiles[index].file_bytes=bytes;
    cloud_catalog->profiles[index].file_hash=file_hash;
    cloud_catalog->profiles[index].chroma=z72_cloud_chroma_mode(parsed);
    return 1;
}

static u32 cloud_load_candidate(const char *path)
{
    u32 index=cloud_profile_count;
    if(!cloud_load_entry(path,index))
        return 0;
    z72_style_copy(cloud_catalog->profile_filenames[index],path+sizeof(cloud_directory)-1u,CLOUD_FILENAME);
    ++cloud_profile_count;
    return 1;
}

static int cloud_same_filename(const char *a,const char *b)
{
    for(;*a && *a==*b;++a,++b) {}
    return *a==*b;
}

u32 cloud_catalog_match(void)
{
    u32 first=0;
    for(u32 i=0;i<cloud_profile_count;++i)
        if(cloud_catalog->profiles[i].file_bytes==saved.item.bytes &&
           cloud_catalog->profiles[i].file_hash==saved.item.hash) {
            if(cloud_same_filename(cloud_catalog->profile_filenames[i],saved.item.filename))
                return i+1u;
            if(!first) first=i+1u;
        }
    return first;
}

u32 cloud_profile_number(u32 index)
{
    return index==CLOUD_BOOT_INDEX ? saved.item.slot : index;
}

void cloud_save_selection(u32 index)
{
    if(index>cloud_profile_count) return;
    union cloud_selection_record next={0};
    if(index) {
        const struct cloud_profile *profile=&cloud_catalog->profiles[index-1u];
        next.item.bytes=profile->file_bytes;
        next.item.hash=profile->file_hash;
        next.item.slot=index;
        z72_style_copy(next.item.filename,cloud_catalog->profile_filenames[index-1u],CLOUD_FILENAME);
    }
    if(next.item.bytes==saved.item.bytes && next.item.hash==saved.item.hash &&
       next.item.slot==saved.item.slot && cloud_same_filename(next.item.filename,saved.item.filename))
        return;
    if(extension_settings_save_record(&color_settings,next.words,CLOUD_SELECTION_WORDS,cloud_valid_selection))
        z72_style_copy(&saved,&next,sizeof(saved));
}

u32 cloud_scan_catalog(void)
{
    return cloud_scan(CLOUD_CANDIDATES,cloud_load_candidate);
}

u32 cloud_scan_profiles(void)
{
    char drive=extension_settings_module_drive();
    if(!drive) return 0;
    cloud_directory[0]=drive;
    u32 (*directory_exists)(const char *)=FN(0x104d3ef1u,u32,const char *);
    u32 (*make_directory)(const char *,u32)=FN(0x104d3ea5u,u32,const char *,u32);
    if(!directory_exists(cloud_directory) && make_directory(cloud_directory,0x10u)!=FS_OK)
        return 0;

    cloud_read_calibration(drive);
    extension_settings_load_record(&color_settings,saved.words,CLOUD_SELECTION_WORDS,cloud_valid_selection);
    if(saved.item.bytes) {
        char path[sizeof(cloud_directory)+CLOUD_FILENAME-1u];
        z72_style_copy(path,cloud_directory,sizeof(cloud_directory)-1u);
        z72_style_copy(path+sizeof(cloud_directory)-1u,saved.item.filename,CLOUD_FILENAME);
        if(cloud_load_entry(path,CLOUD_BOOT_INDEX-1u) && !cloud_prepare_style(CLOUD_BOOT_INDEX)) {
            cloud_catalog_pending=1;
            return CLOUD_BOOT_INDEX;
        }
    }
    cloud_scan_catalog();
    u32 index=cloud_catalog_match();
    if(index && !cloud_prepare_style(index)) {
        cloud_save_selection(index);
        return index;
    }
    return 0;
}

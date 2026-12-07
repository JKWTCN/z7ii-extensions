/* SPDX-License-Identifier: MIT */
#include "features.h"
#include "movie_mux_shadows.h"

#define MROT_WORD(address) (*(volatile z72_u32 *)(address))
#define MROT_NATIVE(address, result, ...) ((result (*)(__VA_ARGS__))(address))
#define MROT_COUNT(table) (sizeof(table)/sizeof((table)[0]))

enum {
    MROT_LAST_FILE=10, MROT_FILE_BASE=0x3f0, MROT_FILE_STRIDE=0x88,
    MROT_FILE_CONTEXT=0x2c, MROT_OPEN_REPLY=0x160, MROT_SPLIT_REPLY=0x318,
    MROT_MATRIX=0x109
};

/* Accessed only by the file mux task, between its open and close calls. */
static struct {
    z72_u32 context, pose;
} movie_rot_record[MROT_LAST_FILE+1];

static z72_u32 movie_rot_context(z72_u32 file)
{
    return MROT_WORD(MUX_CONTROL+MROT_FILE_BASE+file*MROT_FILE_STRIDE+MROT_FILE_CONTEXT);
}

static z72_u32 movie_rot_latch(z72_u32 file, z72_u32 reply_base)
{
    if (file && file<=MROT_LAST_FILE && MROT_WORD(MUX_CONTROL_SLOT)==MUX_CONTROL) {
        movie_rot_record[file].context=0;
        if (!MROT_WORD(MUX_CONTROL+reply_base+8u*file+4u)) {
            z72_u32 context=movie_rot_context(file);
            if (context) {
                movie_rot_record[file].pose=MROT_NATIVE(0x103d4097u,z72_u32,void)();
                movie_rot_record[file].context=context;
            }
        }
    }
    return file;
}

static z72_u32 movie_rot_open(void)
{
    return movie_rot_latch(MROT_NATIVE(0x104df30du,z72_u32,void)(),MROT_OPEN_REPLY);
}

static z72_u32 movie_rot_split(void)
{
    return movie_rot_latch(MROT_NATIVE(0x104dec8du,z72_u32,void)(),MROT_SPLIT_REPLY);
}

static z72_u32 movie_rot_pose(z72_u32 context)
{
    if (!context || MROT_WORD(MUX_CONTROL_SLOT)!=MUX_CONTROL) return 0;
    for (z72_u32 file=1;file<=MROT_LAST_FILE;++file) {
        if (movie_rot_record[file].context==context && movie_rot_context(file)==context)
            return movie_rot_record[file].pose;
    }
    return 0;
}

/* Big-endian ISO track matrices, in native pose order. Pose 0 uses stock. */
static const unsigned char movie_rot_matrices[4][36]={
    [1]={[4]=0xff,[5]=0xff,[13]=1,[32]=0x40},                  /* 90 */
    [2]={[5]=1,[12]=0xff,[13]=0xff,[32]=0x40},                 /* 270 */
    [3]={[0]=0xff,[1]=0xff,[16]=0xff,[17]=0xff,[32]=0x40},     /* 180 */
};

static z72_u32 movie_rot_track(z72_u32 context)
{
    z72_u32 result=MROT_NATIVE(0x10538d55u,z72_u32,z72_u32)(context);
    if (!result) {
        z72_u32 pose=movie_rot_pose(context);
        if (pose && pose<MROT_COUNT(movie_rot_matrices))
            MROT_NATIVE(0x10620c49u,void,z72_u32,const unsigned char *,z72_u32)(
                context+MROT_MATRIX,movie_rot_matrices[pose],sizeof(movie_rot_matrices[pose]));
    }
    return result;
}

enum { MROT_HEADER_SIZE=0x7c };
static const z72_u32 movie_rot_header_calls[][2]={
    {0x008u,0x10539665u}, {0x010u,0x10539485u}, {0x028u,0x105385fbu}, {0x034u,0x10537f63u},
    {0x046u,0x1053a855u}, {0x04eu,0x1053a8c5u}, {0x058u,0x10537bc7u}, {0x060u,0x105372bfu},
    {0x072u,0x10537219u},
};

static _Alignas(64) unsigned char movie_rot_header[MROT_HEADER_SIZE+sizeof(movie_rot_header_calls)+8];

int z72_movie_mux_owned(void)
{
    return MROT_WORD(MUX_TASK_SLOT)==((z72_u32)movie_mux_task|1u);
}

int z72_movie_mux_ensure(void)
{
    if (MROT_WORD(MUX_CONTROL_SLOT)!=MUX_CONTROL) return 0;
    /* Native task registration can restore its handler after publication. */
    if (MROT_WORD(MUX_TASK_SLOT)==MUX_TASK_NATIVE) movie_mux_publish();
    return z72_movie_mux_owned();
}

static z72_u32 movie_rot_finish(z72_u32 context,z72_u32 flags)
{
    z72_movie_before_mux_header(context);
    z72_movie_finish next=(z72_movie_finish)((z72_u32)movie_rot_header|1u);
    const struct z72_movie_timing *timing=z72_active_movie_timing();
    return timing ? timing->finish(context,flags,next) : next(context,flags);
}

static int movie_rot_prepare(void)
{
    if (copy_code(movie_rot_header,0x10539794u,MROT_HEADER_SIZE,0x32842c20u) ||
        !movie_mux_prepare((z72_u32)movie_rot_open,(z72_u32)movie_rot_split,(z72_u32)movie_rot_finish))
        return 0;

    const z72_u32 stub=movie_mux_relocate(movie_rot_header,MROT_HEADER_SIZE,movie_rot_header_calls,
                                          MROT_COUNT(movie_rot_header_calls));
    write_call((z72_u32)movie_rot_header+0x01cu,stub,(z72_u32)movie_rot_track);
    clean_code(movie_rot_header,sizeof(movie_rot_header));
    return 1;
}

static void movie_rot_install(void)
{
    movie_mux_publish();
}

__attribute__((visibility("hidden"))) const struct z72_feature z72_movie_rotation={
    .prepare_hooks=movie_rot_prepare,
    .install_hooks=movie_rot_install,
};

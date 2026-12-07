/* SPDX-License-Identifier: MIT */
#include "features.h"

typedef z72_u32 u32;
#define UI_SLOT (*(volatile u32 *)0xb2982114u)
#define UI_NATIVE 0x104584cfu

static void (*override_destination)(u32,void (*)(u32));

static void native_movie_ui(u32 events)
{
    ((void (*)(u32))UI_NATIVE)(events);
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->after_movie_ui) feature->after_movie_ui();
    }
}

static void movie_ui(u32 events)
{
    if (override_destination) override_destination(events,native_movie_ui);
    else native_movie_ui(events);
}

int z72_movie_ui_prepare(void)
{
    if (UI_SLOT!=UI_NATIVE) return 0;
    override_destination=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (!feature->movie_ui) continue;
        if (override_destination) return 0;
        override_destination=feature->movie_ui;
    }
    return 1;
}

void z72_movie_ui_install(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
    UI_SLOT=(u32)movie_ui;
}

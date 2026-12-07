/* SPDX-License-Identifier: MIT */
#include "features.h"

enum { CARD_PEER_SLOT=0xb29005f0u, CARD_PEER_NATIVE=0x104eea89u };
static const struct z72_feature *router;

/* The native card task owns this packet, including its ACK. Observers finish
 * using the borrowed buffer before the original handler gets it. */
static void card_peer_dispatch(z72_u32 event,z72_u32 packet)
{
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->before_card_peer) feature->before_card_peer(event,packet);
    }
    z72_card_peer_handler native=(z72_card_peer_handler)CARD_PEER_NATIVE;
    if (router) router->route_card_peer(event,packet,native);
    else native(event,packet);
}

int z72_card_peer_active(void)
{
    return *(volatile z72_u32 *)CARD_PEER_SLOT==(z72_u32)card_peer_dispatch;
}

void z72_card_peer_install(void)
{
    int observe=0;
    for (z72_u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_feature *feature=z72_feature_registry[i];
        if (feature->before_card_peer) observe=1;
        if (feature->route_card_peer) {
            if (router) return;
            router=feature;
        }
    }
    if (observe || router) {
        z72_u32 expected=CARD_PEER_NATIVE;
        __atomic_compare_exchange_n((volatile z72_u32 *)CARD_PEER_SLOT,&expected,(z72_u32)card_peer_dispatch,
                                    0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    }
}

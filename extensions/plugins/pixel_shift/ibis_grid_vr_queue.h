/* SPDX-License-Identifier: MIT */
/* C 1.70 BodyVR submission for the module's F040 and D7 requests. */
enum {
    PIXEL_VR_QUEUE_LOCK=BODY_VR_QUEUE+0x10,
    PIXEL_VR_QUEUE_SLOTS=0xb23c4cb4u, PIXEL_VR_QUEUE_SLOT_BYTES=0x4c,
    PIXEL_VR_COMMAND=0xb23be0a0u, PIXEL_VR_REQUEST=0xb23c49e0u,
    PIXEL_VR_READ=PIXEL_VR_REQUEST+0x28, PIXEL_VR_REQUEST_META=0xb23be3a0u,
    PIXEL_VR_WRITE_DATA=0xb23be1e4u, PIXEL_VR_WRITE_CONTEXT=0xb1866b18u
};

static int pixel_vr_queue_ready(void)
{
    return (unsigned short)HALF(0x103d58fau)==0xb510u &&
        (unsigned short)HALF(0x103ac27au)==0xf000u &&
        (unsigned short)HALF(0x103aa994u)==0xb530u &&
        (unsigned short)HALF(0x103b7bccu)==0x491cu &&
        (unsigned short)HALF(0x103abebau)==0xe92du &&
        (unsigned short)HALF(0x103abe32u)==0xb570u &&
        (unsigned short)HALF(0x103b9134u)==0xb570u &&
        (unsigned short)HALF(0x103b8f08u)==0xb570u;
}

static int pixel_vr_admission_ready(void)
{
    return !z72_photo_powering_off() && bus_idle() && !WORD(BODY_VR_STATE+0x20) &&
        !WORD(BODY_VR_STATE+8) && !WORD(BODY_VR_STATE+0xc) && !WORD(BODY_VR_STATE+0x10) &&
        !WORD(BODY_VR_STATE+0x18);
}

static int pixel_vr_submit(const struct vr_request *message)
{
    unsigned opcode=message->opcode;
    if (opcode!=0xf040u && opcode!=0xf1f1u) return 0;
    if (!pixel_vr_admission_ready()) return 0;

    /* Take the free state of the native queue lock without joining its waiters. */
    z72_u32 free=~0u;
    if (!__atomic_compare_exchange_n((z72_u32 *)(PIXEL_VR_QUEUE_LOCK+4),&free,0,0,
                                     __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) return 0;
    int ready=pixel_vr_admission_ready();
    if (ready) {
        unsigned channel,kind;
        z72_u32 packet,callback;
        if (opcode==0xf040u) {
            channel=0x40;
            kind=0x13;
            packet=CALL(0x103aa995u,z72_u32,unsigned,unsigned,unsigned,void *)
                ((unsigned short)message->length,1,(unsigned short)message->address,message->output);
            callback=WORD(PIXEL_VR_COMMAND+0x4c);
        } else {
            channel=0x80;
            kind=0x0a;
            packet=PIXEL_VR_WRITE_DATA;
            callback=0x103b8f09u;
            CALL(0x10360facu,void,void *,const void *,z72_u32)((void *)packet,message->payload,10);
        }

        /* Build the slot, then publish the callback and tail while still holding the lock. */
        z72_u32 tail=WORD(BODY_VR_QUEUE+4);
        CALL(0x103ac27bu,void,z72_u32,unsigned,unsigned,z72_u32,z72_u32)(tail,channel,kind,packet,callback);
        z72_u32 empty=0;
        ready=pixel_vr_admission_ready() &&
            __atomic_compare_exchange_n((z72_u32 *)BODY_VR_CALLBACK,&empty,(z72_u32)read_complete,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_RELAXED);
        if (ready) {
            CALL(0x10360facu,void,void *,const void *,z72_u32)((void *)PIXEL_VR_REQUEST,message,sizeof(*message));
            HALF(PIXEL_VR_REQUEST_META+0x2a)=opcode;
            HALF(PIXEL_VR_REQUEST_META+0x2c)=HALF((z72_u32)message+0x22);
            WORD(PIXEL_VR_REQUEST_META+0x30)=(z72_u32)message->output;
            if (opcode==0xf040u) {
                HALF(PIXEL_VR_READ+2)=message->address;
                HALF(PIXEL_VR_READ+4)=message->length;
                HALF(PIXEL_VR_READ+8)=0;
                WORD(PIXEL_VR_READ+0xc)=(z72_u32)message->output;
                WORD(BODY_VR_STATE+0x28)=0;
                WORD(PIXEL_VR_COMMAND+0x78)=WORD(PIXEL_VR_WRITE_CONTEXT+8)=0x103b9135u;
            } else {
                WORD(PIXEL_VR_WRITE_CONTEXT+8)=0;
                WORD(PIXEL_VR_COMMAND+0x28)=callback;
                if (!WORD(PIXEL_VR_REQUEST_META+0x30))
                    WORD(PIXEL_VR_REQUEST_META+0x30)=CALL(0x103b7bcdu,z72_u32,unsigned)(kind);
            }
            __atomic_store_n(&reply,0x102u,__ATOMIC_RELAXED);
            WORD(BODY_VR_PENDING)=1;
            __atomic_thread_fence(__ATOMIC_RELEASE);
            WORD(BODY_VR_QUEUE+4)=tail+1;
            if (BYTE(BODY_VR_STATE)==1 && CALL(0x103abebbu,int,unsigned,unsigned)(channel,kind)) {
                WORD(BODY_VR_STATE+0x2c)=1;
                z72_u32 slot=PIXEL_VR_QUEUE_SLOTS+(tail&31u)*PIXEL_VR_QUEUE_SLOT_BYTES;
                CALL(0x103abe33u,int,z72_u32)(slot);
            }
        }
    }
    CALL(0x103d58fbu,void,z72_u32)(PIXEL_VR_QUEUE_LOCK);
    return ready;
}

#ifndef SDOS_RTC_SNAPSHOT_H
#define SDOS_RTC_SNAPSHOT_H

/* Never wait for firmware with kernel preemption deferred. Callers can retry
   on their next tick; a failed sample leaves their previous time untouched. */
static int rtc_snapshot(struct RtcDateTime* out, u8 (*read)(u8)) {
    if (!out) return -1;
    for (unsigned attempt=0; attempt<5; attempt++) {
        u8 raw[2][7];
        static const u8 registers[7]={0,2,4,7,8,9,11};
        int valid=1;
        for (unsigned sample=0; sample<2; sample++) {
            if (read(10)&0x80) {valid=0;break;}
            for (unsigned i=0; i<7; i++) raw[sample][i]=read(registers[i]);
            if (read(10)&0x80) {valid=0;break;}
        }
        if (!valid) continue;
        for (unsigned i=0; i<7; i++) if (raw[0][i]!=raw[1][i]) valid=0;
        if (!valid) continue;
        u8 mode=raw[0][6],pm=raw[0][2]&0x80;
        raw[0][2]&=0x7f;
        if (!(mode&4)) for (unsigned i=0; i<6; i++)
            raw[0][i]=(u8)((raw[0][i]&15)+(raw[0][i]>>4)*10);
        if (!(mode&2)) raw[0][2]=(u8)(raw[0][2]%12+(pm?12:0));
        *out=(struct RtcDateTime){.second=raw[0][0],.minute=raw[0][1],
            .hour=raw[0][2],.day=raw[0][3],.month=raw[0][4],.year=raw[0][5]};
        return 0;
    }
    return -1;
}
#endif

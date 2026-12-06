#ifndef SDOS_SDFS_RLE_H
#define SDOS_SDFS_RLE_H

/* Private bounded codec, included by sdfs.c (no build/link dependency).
   Token 0..127: token+1 literal bytes. Token 128..255: (token&127)+3
   copies of the following byte. Decoder requires exact input/output lengths.
   This is SDFS RLE, not the incompatible TIFF PackBits wire format. */
static sdfs_size sdfs_rle_encode(const sdfs_u8 *in, sdfs_size size,
                                  sdfs_u8 *out, sdfs_size capacity) {
    sdfs_size at=0, used=0;
    while(at<size) {
        sdfs_size run=1, start, count;
        while(run<130 && run<size-at && in[at+run]==in[at])++run;
        if(run>=3) {
            if(capacity-used<2)return 0;
            out[used++]=(sdfs_u8)(128U+run-3); out[used++]=in[at];
            at+=run;
        } else {
            start=at; at+=run;
            while(at<size && at-start<128) {
                run=1;
                while(run<3 && run<size-at && in[at+run]==in[at])++run;
                if(run>=3)break;
                ++at;
            }
            count=at-start;
            if(capacity-used<count+1)return 0;
            out[used++]=(sdfs_u8)(count-1);
            while(start<at)out[used++]=in[start++];
        }
    }
    return used;
}
static int sdfs_rle_decode(const sdfs_u8 *in, sdfs_size size,
                            sdfs_u8 *out, sdfs_size expected) {
    sdfs_size at=0, used=0;
    while(at<size) {
        sdfs_u8 token=in[at++];
        sdfs_size count=(token&128U)?(token&127U)+3U:token+1U;
        if(count>expected-used)return SDFS_CORRUPT;
        if(token&128U) {
            sdfs_u8 value;
            if(at==size)return SDFS_CORRUPT;
            value=in[at++];
            while(count--)out[used++]=value;
        } else {
            if(count>size-at)return SDFS_CORRUPT;
            while(count--)out[used++]=in[at++];
        }
    }
    return used==expected?0:SDFS_CORRUPT;
}
#endif

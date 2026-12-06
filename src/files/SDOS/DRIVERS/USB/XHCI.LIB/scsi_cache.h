#ifndef SDOS_XHCI_SCSI_CACHE_H
#define SDOS_XHCI_SCSI_CACHE_H

/* Requires u8/u32. The caller must validate transport/status and request current
   values (PC=00), page 08h, subpage 00h: the response does not echo PC. bytes is
   the relevant response length after transport padding/residue validation,
   not buffer capacity or padded wire length; mode10 must be 0 or 1.
   A result of 0 means no write-through proof, not necessarily WCE=1. This helper
   has no state: the caller must query again for each flush, including after reset. */
static int scsi_cache_write_through(const u8* data,u32 bytes,int mode10) {
    u32 header, total, descriptors, stride, offset, seen[2] = {0, 0};
    int found = 0;

    if (!data || (mode10 != 0 && mode10 != 1)) return 0;
    header = mode10 ? 8U : 4U;
    if (bytes < header) return 0;

    if (mode10) {
        total = (((u32)data[0] << 8) | data[1]) + 2U;
        descriptors = ((u32)data[6] << 8) | data[7];
        if ((data[3] & 0x80U) || (data[4] & 0xfeU) || data[5]) return 0;
        stride = (data[4] & 1U) ? 16U : 8U;
    } else {
        total = (u32)data[0] + 1U;
        descriptors = data[3];
        if (data[2] & 0x80U) return 0;
        stride = 8U;
    }

    /* Some bridges zero-pad to the allocation length without USB residue.
       Only the complete declared parameter list is parsed; nonzero trailing
       bytes remain ambiguous and cannot establish write-through operation. */
    if (total < header || total > bytes) return 0;
    for (u32 i = total; i < bytes; i++) if (data[i]) return 0;
    if (descriptors > total - header || descriptors % stride) return 0;
    offset = header + descriptors;

    while (offset < total) {
        u32 code, length, bit;
        if (total - offset < 2U) return 0;
        /* SPF uses a different header. Page 00h need not use page framing at
           all, and 3fh is a request selector; none can supply this proof. */
        if (data[offset] & 0x40U) return 0;
        code = data[offset] & 0x3fU;
        if (!code || code == 0x3fU) return 0;
        bit = 1U << (code & 31U);
        if (seen[code >> 5] & bit) return 0;
        seen[code >> 5] |= bit;

        length = data[offset + 1U];
        if (length > total - offset - 2U) return 0;
        if (code == 8U) {
            /* Recognized complete SCSI-2 and SBC caching pages only. Reading
               just the WCE byte is insufficient evidence of a complete page. */
            if (length != 0x0aU && length != 0x12U) return 0;
            if (data[offset + 2U] & 0x04U) return 0;
            found = 1;
        }
        offset += length + 2U;
    }
    return found;
}

#endif

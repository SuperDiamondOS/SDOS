#ifndef SDOS_XHCI_BOT_RECOVERY_H
#define SDOS_XHCI_BOT_RECOVERY_H

static void msc_transport_failed(void) {
    if(!g_msc_failure_phase){
        g_msc_failure_phase=g_msc_phase;
        g_msc_failure_opcode=g_cbw.command[0];
        g_msc_failure_completion=g_debug_transfer_completion;
        g_msc_failure_residue=g_debug_transfer_residual;
    }
    g_storage_dma_blocked=1;
}

/* A confirmed STALL has stopped this one synchronous bulk TD. Never use this
   path for timeout/transaction errors, or reset the controller/ring buffers.
   xHCI 4.6.8: Reset Endpoint(TSP=0), clear device halt, then skip the failed TD. */
static int msc_clear_stall(struct XhciRing* ring,u32 endpoint) {
    if(g_storage_dma_blocked||g_sync_active||g_command_quarantined||
       !g_slot_id||g_slot_id>XHCI_MAX_SLOTS||endpoint<2U||endpoint>31U||
       (g_context_size!=32U&&g_context_size!=64U)||
       !((ring==&g_bulk_in_ring&&endpoint==g_bulk_in_dci)||
         (ring==&g_bulk_out_ring&&endpoint==g_bulk_out_dci))||
       !ring->trbs||ring->count<2||ring->enqueue>=ring->count-1)return 0;
    volatile u32* context=(volatile u32*)(g_device_context+endpoint*g_context_size);
    if((*context&7U)!=2U)return 0; /* Halted, not running/disabled/unknown DMA. */
    struct XhciTrb cmd={0};
    cmd.control=(TRB_TYPE_RESET_ENDPOINT<<TRB_TYPE_SHIFT)|(endpoint<<16)|(g_slot_id<<24);
    if(!submit_command(&cmd,0))return 0;
    struct UsbSetup clear={0x02,1,0,(u16)((endpoint>>1)|((endpoint&1)?0x80:0)),0};
    if(!xhci_control(&clear,0,0))return 0;
    cmd.parameter_low=phys32(&ring->trbs[ring->enqueue])|ring->cycle;
    cmd.control=(TRB_TYPE_SET_DEQUEUE<<TRB_TYPE_SHIFT)|(endpoint<<16)|(g_slot_id<<24);
    return submit_command(&cmd,0);
}

#endif

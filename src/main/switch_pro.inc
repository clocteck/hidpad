/* Bluetooth HIDP DATA/Output on the encrypted HID interrupt channel.
 * The USB transport's 0x80 handshake is not used over Bluetooth.
 * See Nintendo_Switch_Reverse_Engineering/bluetooth_hid_notes.md. */
enum {
    PRO_IDLE, PRO_INFO, PRO_FULL, PRO_LIGHT, PRO_IMU, PRO_VIBRATION, PRO_QUERY,
    PRO_FULL_PADDED, PRO_SIMPLE
};
#define PRO_PASSIVE_MS 600u

/* The service selects a saved mode for the current peer. Only the worker
 * writes to L2CAP. Keep the working input path until a new report arrives. */
static int switch_pro_set_mode(hidpad_instance_t *inst, int64_t mode)
{
    if (inst->phase != PHASE_READY || !inst->state.connected || !inst->state.encrypted ||
        inst->profile != DEVICE_PROFILE_CLASSIC_SWITCH || !inst->host->bt.l2cap_send ||
        (mode != 0x30 && mode != 0x3f)) return 0;
    switch_pro_t *pro = &inst->cold->classic.pro;
    pro->step = mode == 0x30 ? PRO_FULL : PRO_SIMPLE;
    pro->pending = pro->mode_ack = pro->busy = 0;
    pro->next_ms = now_ms(inst);
    return 1;
}

static void switch_pro_poll(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    switch_pro_t *pro = &bt->pro;
    if (!pro->step || !bt->session || !bt->control || !bt->interrupt || !inst->state.encrypted ||
        inst->profile != DEVICE_PROFILE_CLASSIC_SWITCH ||
        (inst->phase != PHASE_CLASSIC_INPUT && inst->phase != PHASE_READY)) return;
    const uint32_t now = now_ms(inst);
    if (pro->step == PRO_QUERY && inst->phase == PHASE_READY && now - pro->last_live >= 1500u) {
        classic_fail(inst,"Switch state query timed out",MODULE_ERR_IO);
        return;
    }
    if ((int32_t)(now - pro->next_ms) < 0) return;
    if (!inst->host->bt.l2cap_send) {
        pro->send_status = MODULE_ERR_UNSUPPORTED;
        pro->step = PRO_IDLE;
        return; /* Simple reports can still arrive without output support. */
    }

    /* Neutral motors. Short subcommands fit one BR packet. Retry full mode
     * with the HID descriptor's padded length for fixed-size implementations. */
    uint8_t packet[50] = {0xa2,1,0, 0,1,0x40,0x40, 0,1,0x40,0x40};
    if (pro->step == PRO_IMU && pro->mode_ack != 0x30) pro->step = PRO_FULL_PADDED;
    if (pro->step == PRO_QUERY && inst->phase != PHASE_READY) {
        /* Some compatible pads acknowledge full mode but only supply state
         * when asked. Try state, player lights, then device information.
         * Compare samples only from the same read-only command. */
        const uint32_t age = now - pro->query_start;
        uint8_t cmd = age < 1500 ? 0 : age < 2600 ? 0x31 : 2;
        if (age >= 4100) pro->step = PRO_FULL_PADDED;
        if (cmd != pro->query_cmd) { pro->sampled = 0; pro->query_cmd = cmd; }
    }
    const unsigned step = pro->step;
    packet[2] = pro->sent & 15;
    size_t len = 13;
    switch (step) {
    case PRO_INFO: packet[11] = 2; len = 12; break;
    case PRO_LIGHT: packet[11] = 0x30; packet[12] = 1; break;
    case PRO_IMU: packet[11] = 0x40; packet[12] = 1; break;
    case PRO_VIBRATION: packet[11] = 0x48; packet[12] = 1; break;
    case PRO_QUERY: packet[11] = pro->query_cmd; len = 12; break;
    default:
        packet[11] = 3;
        packet[12] = step == PRO_SIMPLE ? 0x3f : 0x30;
        if (step == PRO_FULL_PADDED) len = sizeof(packet);
        break;
    }
    int rc = inst->host->bt.l2cap_send(bt->session,bt->interrupt,packet,len);
    pro->send_status = rc;
    if (rc == MODULE_ERR_BUSY && ++pro->busy < 8) {
        pro->next_ms = now + 80u;
        return;
    }
    pro->busy = 0;
    pro->pending = 0;
    if (rc == MODULE_OK) {
        ++pro->sent;
        pro->pending = 1;
        pro->last_cmd = packet[11];
        pro->pending_mode = packet[12];
    }
    if (step == PRO_QUERY) {
        pro->next_ms = now + 220u;
        return;
    }
    /* No sleeps or extension of the original 10 s first-input deadline. */
    pro->step = step == PRO_SIMPLE || inst->phase == PHASE_READY ? PRO_IDLE : step + 1;
    pro->next_ms = now + (step == PRO_FULL_PADDED ? 1000u : step == PRO_FULL ? 500u : 350u);
    if (pro->step == PRO_QUERY) pro->query_start = pro->next_ms;
}

static void switch_pro_start(hidpad_instance_t *inst)
{
    switch_pro_t *pro = &inst->cold->classic.pro;
    /* Allow short on-change reports before eliciting a 0x21 reply. Some
     * controllers can use this path even when long ACL input is lost. */
    pro->step = PRO_INFO;
    pro->next_ms = now_ms(inst) + PRO_PASSIVE_MS;
}

static int switch_pro_reply(hidpad_instance_t *inst, const uint8_t *data, size_t len)
{
    switch_pro_t *pro = &inst->cold->classic.pro;
    if (len < 16 || !pro->pending || data[15] != pro->last_cmd) return 0;
    pro->last_ack = data[14];
    pro->last_reply = data[15];
    pro->pending = 0;
    if (data[15] == 3 && (data[14] & 0x80))
        pro->mode_ack = pro->pending_mode;
    if (pro->step == PRO_QUERY && data[15] == pro->query_cmd && (data[14] & 0x80)) {
        const uint32_t now = now_ms(inst);
        ++pro->replies;
        pro->next_ms = now + 20u;
        /* Ignore the counter, battery and ACK bytes. A static reply with
         * changing timestamps does not prove the gamepad is interactive. */
        int changed = pro->sampled && !bytes_equal(pro->sample,data+4,9);
        memcpy(pro->sample,data+4,9);
        pro->sampled = 1;
        if (!changed && inst->phase != PHASE_READY) return 0;
        pro->last_live = now;
        return 1;
    }
    if (pro->step >= PRO_FULL && pro->step <= PRO_VIBRATION)
        pro->next_ms = now_ms(inst);
    return 0;
}

static void switch_pro_live(hidpad_instance_t *inst)
{
    switch_pro_t *pro = &inst->cold->classic.pro;
    if (pro->step == PRO_FULL || pro->step == PRO_LIGHT) {
        pro->step = PRO_LIGHT;
        pro->next_ms = now_ms(inst);
    } else {
        pro->step = PRO_IDLE;
    }
}

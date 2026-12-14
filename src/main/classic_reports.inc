/* HIDP DATA/Input includes 0xa1 and the report ID. Layout references:
 * SDL HIDAPI ps4/ps5/xboxone, Linux hid-playstation and Bluepad32's
 * uni_hid_parser_ds5 / uni_hid_parser_xboxone (4.8 HID descriptor). */
static int16_t ps_axis(unsigned x)
{
    return x < 128 ? (int16_t)((int)x * 256 - 32768) : (int16_t)((x - 128) * 32767u / 127u);
}

static uint32_t classic_hat(unsigned hat)
{
    uint32_t b = 0;
    if (hat == 7 || hat == 0 || hat == 1) b |= BTN_UP;
    if (hat >= 1 && hat <= 3) b |= BTN_RIGHT;
    if (hat >= 3 && hat <= 5) b |= BTN_DOWN;
    if (hat >= 5 && hat <= 7) b |= BTN_LEFT;
    return b;
}

/* 0x30 has two 12-bit axes in each three-byte group, with positive Y up. */
static int16_t switch_axis(unsigned value)
{
    return value < 2048 ? (int16_t)((int)value * 16 - 32768) :
                          (int16_t)((value - 2048) * 32767u / 2047u);
}

static void switch_stick(const uint8_t *s, int16_t *x, int16_t *y)
{
    *x = switch_axis(s[0] | ((s[1] & 15u) << 8));
    *y = switch_axis((s[1] >> 4) | (s[2] << 4));
}

static int16_t switch_simple_y(const uint8_t *p)
{
    int y = 32768 - (int)read_u16(p);
    return y > 32767 ? 32767 : (int16_t)y;
}

/* Pro Controller button layout per Bluepad32's Switch parser. Preserve
 * physical positions across pads: Nintendo B/A/Y/X -> HID Pad A/B/X/Y. */
static int decode_classic_switch(hidpad_decoded_report_t *out, const uint8_t *data, size_t len)
{
    uint32_t b = 0;
    unsigned aux;
    zero_bytes(out,sizeof(*out));
    if ((data[1] == 0x30 && len >= 14) || (data[1] == 0x21 && len >= 16)) {
        unsigned right = data[4], left = data[6];
        aux = data[5];
        if (right & 1) b |= BTN_X;
        if (right & 2) b |= BTN_Y;
        if (right & 4) b |= BTN_A;
        if (right & 8) b |= BTN_B;
        if (right & 0x40) b |= BTN_RB;
        if (left & 0x40) b |= BTN_LB;
        if (left & 1) b |= BTN_DOWN;
        if (left & 2) b |= BTN_UP;
        if (left & 4) b |= BTN_RIGHT;
        if (left & 8) b |= BTN_LEFT;
        if (aux & 4) b |= BTN_RS;
        if (aux & 8) b |= BTN_LS;
        out->lt = left & 0x80 ? 65535 : 0;
        out->rt = right & 0x80 ? 65535 : 0;
        out->raw_buttons = right | (aux << 8) | (left << 16);
        switch_stick(data + 7,&out->lx,&out->ly);
        switch_stick(data + 10,&out->rx,&out->ry);
    } else if (data[1] == 0x3f && len >= 13 && data[4] <= 8) {
        unsigned keys = data[2];
        aux = data[3];
        b = classic_hat(data[4]);
        if (keys & 1) b |= BTN_A;
        if (keys & 2) b |= BTN_B;
        if (keys & 4) b |= BTN_X;
        if (keys & 8) b |= BTN_Y;
        if (keys & 0x10) b |= BTN_LB;
        if (keys & 0x20) b |= BTN_RB;
        if (aux & 4) b |= BTN_LS;
        if (aux & 8) b |= BTN_RS;
        out->lt = keys & 0x40 ? 65535 : 0;
        out->rt = keys & 0x80 ? 65535 : 0;
        out->raw_buttons = keys | (aux << 8);
        out->lx = (int)read_u16(data + 5) - 32768;
        out->ly = switch_simple_y(data + 7);
        out->rx = (int)read_u16(data + 9) - 32768;
        out->ry = switch_simple_y(data + 11);
    } else return 0;
    if (aux & 1) b |= BTN_VIEW;
    if (aux & 2) b |= BTN_MENU;
    if (aux & 0x10) b |= BTN_HOME;
    if (aux & 0x20) b |= BTN_SHARE;
    out->report_id = data[1];
    out->buttons = b;
    out->valid_mask = HIDPAD_VALID_GAME_BUTTONS | HIDPAD_VALID_LX | HIDPAD_VALID_LY |
                      HIDPAD_VALID_RX | HIDPAD_VALID_RY | HIDPAD_VALID_LT | HIDPAD_VALID_RT;
    return 1;
}

static int decode_classic_ps(hidpad_decoded_report_t *out, const uint8_t *data, size_t len)
{
    /* DS4 and DualSense share the basic report. Extended DS4 has two
     * transport bytes, DualSense has one and moves triggers before buttons. */
    const uint8_t *p;
    if (data[1] == 0x01 && (len == 11 || len == 65 || len == 79)) p = data + 2;
    else if (data[1] == 0x11 && len == 79) p = data + 4;
    else if (data[1] == 0x31 && len == 79) p = data + 3;
    else return 0;
    const uint8_t *keys = p + (data[1] == 0x31 ? 7 : 4);
    const uint8_t *triggers = p + (data[1] == 0x31 ? 4 : 7);
    unsigned hat = keys[0] & 15;
    if (hat > 8 && hat != 15) return 0;
    zero_bytes(out,sizeof(*out));
    out->report_id = data[1];
    out->lx = ps_axis(p[0]); out->ly = p[1] == 0 ? 32767 : -ps_axis(p[1]);
    out->rx = ps_axis(p[2]); out->ry = p[3] == 0 ? 32767 : -ps_axis(p[3]);
    out->lt = triggers[0] * 257u; out->rt = triggers[1] * 257u;
    uint32_t b = classic_hat(hat);
    if (keys[0] & 0x10) b |= BTN_X;
    if (keys[0] & 0x20) b |= BTN_A;
    if (keys[0] & 0x40) b |= BTN_B;
    if (keys[0] & 0x80) b |= BTN_Y;
    if (keys[1] & 1) b |= BTN_LB;
    if (keys[1] & 2) b |= BTN_RB;
    if (keys[1] & 0x10) b |= BTN_VIEW;
    if (keys[1] & 0x20) b |= BTN_MENU;
    if (keys[1] & 0x40) b |= BTN_LS;
    if (keys[1] & 0x80) b |= BTN_RS;
    if (keys[2] & 1) b |= BTN_HOME;
    if (keys[2] & 2) b |= BTN_SHARE;
    out->buttons = b;
    out->raw_buttons = read_u16(keys) | ((uint32_t)(keys[2] & 3) << 16);
    out->valid_mask = HIDPAD_VALID_GAME_BUTTONS | HIDPAD_VALID_LX | HIDPAD_VALID_LY |
                      HIDPAD_VALID_RX | HIDPAD_VALID_RY | HIDPAD_VALID_LT | HIDPAD_VALID_RT;
    return 1;
}

static int decode_classic_input(hidpad_instance_t *inst, const uint8_t *data, size_t len)
{
    hidpad_decoded_report_t *out = &inst->decoded_work;
    if (len < 3 || data[0] != 0xa1) return 0;
    if (inst->profile == DEVICE_PROFILE_CLASSIC_SWITCH)
        return data[1] != 0x21 && decode_classic_switch(out,data,len);
    if (data[1] == 2 && len == 3 && inst->phase == PHASE_READY &&
        inst->profile == DEVICE_PROFILE_CLASSIC_XBOX && data[2] <= 1) {
        zero_bytes(out,sizeof(*out));
        out->report_id = 2;
        out->valid_mask = HIDPAD_VALID_CONSUMER_BUTTONS;
        out->consumer_buttons = data[2] ? BTN_HOME : 0;
        return 1;
    }
    if (data[1] == 1 && (len == 17 || len == 18)) {
        if (inst->phase == PHASE_READY && inst->profile != DEVICE_PROFILE_CLASSIC_XBOX) return 0;
        const uint8_t *p = data + 2;
        if (read_u16(p+8) > 1023 || read_u16(p+10) > 1023 || p[12] > 8) return 0;
        /* Normalize 3.x packed buttons and 4.8 AC Back to the existing
         * Xbox decoder. On Classic the last bit means View, not Share. */
        uint8_t pad[16];
        memcpy(pad,p,13);
        unsigned b = p[13];
        if (len == 17) {
            pad[13] = (b & 3) | ((b & 12) << 1) | ((b & 0x30) << 2);
            pad[14] = ((b & 0xc0) >> 4) | ((p[14] & 3) << 5);
        } else {
            pad[13] = b;
            pad[14] = p[14] | ((p[15] & 1) << 2);
        }
        pad[15] = 0;
        if (!decode_xbox(out,pad,sizeof(pad))) return 0;
        out->report_id = 1;
        out->raw_buttons = read_u16(p+13);
        if (len == 18) out->raw_buttons |= (uint32_t)p[15] << 16;
        inst->profile = DEVICE_PROFILE_CLASSIC_XBOX;
        return 1;
    }
    if (inst->phase == PHASE_READY && inst->profile != DEVICE_PROFILE_CLASSIC_PS &&
        inst->profile != DEVICE_PROFILE_CLASSIC_PS5) return 0;
    if (!decode_classic_ps(out,data,len)) return 0;
    /* The common 0x01 packet cannot distinguish DS4 from DualSense. */
    if (data[1] == 0x31) inst->profile = DEVICE_PROFILE_CLASSIC_PS5;
    else if (data[1] == 0x11 || inst->profile != DEVICE_PROFILE_CLASSIC_PS5)
        inst->profile = DEVICE_PROFILE_CLASSIC_PS;
    return 1;
}

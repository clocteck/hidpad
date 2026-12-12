/* HIDP DATA/Input includes 0xa1 and the report ID. Layout references:
 * SDL HIDAPI ps4/ps5/xboxone, Linux hid-playstation and Bluepad32's
 * uni_hid_parser_ds5 / uni_hid_parser_xboxone (4.8 HID descriptor). */
static int16_t ps_axis(unsigned x)
{
    return x < 128 ? (int16_t)((int)x * 256 - 32768) : (int16_t)((x - 128) * 32767u / 127u);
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
    uint32_t b = 0;
    if (hat == 7 || hat == 0 || hat == 1) b |= BTN_UP;
    if (hat >= 1 && hat <= 3) b |= BTN_RIGHT;
    if (hat >= 3 && hat <= 5) b |= BTN_DOWN;
    if (hat >= 5 && hat <= 7) b |= BTN_LEFT;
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

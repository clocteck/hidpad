/* Runs on hidpad_worker under the same mutex as the BLE driver. No Lua BT API. */
#define CLASSIC_HID_CONTROL 0x0011u
#define CLASSIC_HID_INTERRUPT 0x0013u

static int classic_available(const hidpad_instance_t *inst)
{
    const module_bt_api_t *a = &inst->host->bt;
    return a->open && a->close && a->get_capabilities && a->event_poll && a->gap_scan && a->gap_connect &&
           a->gap_pair && a->gap_disconnect && a->l2cap_connect;
}

static int is_classic_profile(device_profile_t profile)
{
    return profile == DEVICE_PROFILE_CLASSIC_HID || profile == DEVICE_PROFILE_CLASSIC_PS ||
           profile == DEVICE_PROFILE_CLASSIC_XBOX;
}

static device_profile_t classic_profile(const char *name)
{
    if (text_contains(name, "xbox")) return DEVICE_PROFILE_CLASSIC_XBOX;
    if (text_equal(name, "Wireless Controller") || text_contains(name, "dualshock"))
        return DEVICE_PROFILE_CLASSIC_PS;
    return DEVICE_PROFILE_CLASSIC_HID;
}

static int classic_preferred(const hidpad_instance_t *inst)
{
    return inst->cold->preferred_metadata_valid && inst->cold->preferred_address[0] &&
           is_classic_profile(inst->cold->preferred_profile);
}

static void classic_addr_string(const uint8_t *a, char *out)
{
    static const char hex[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < 6; ++i) {
        out[3*i] = hex[a[i] >> 4];
        out[3*i+1] = hex[a[i] & 15];
        out[3*i+2] = i == 5 ? 0 : ':';
    }
}

static int classic_address(const char *s, uint8_t *out)
{
    if (!s || strlen(s) != 17) return 0;
    for (unsigned i = 0; i < 6; ++i) {
        int hi = hex_digit(s[3*i]), lo = hex_digit(s[3*i+1]);
        if (hi < 0 || lo < 0 || (i < 5 && s[3*i+2] != ':')) return 0;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 1;
}

static void classic_stats(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    if (bt->session && inst->host->bt.get_stats) {
        bt->stats.size = sizeof(bt->stats);
        if (inst->host->bt.get_stats(bt->session, &bt->stats) != MODULE_OK) bt->stats.size = 0;
    }
}

static void classic_release(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    if (bt->session) {
        classic_stats(inst);
        /* close cancels inquiry, paging and live ACL, then releases ownership. */
        (void)inst->host->bt.close(bt->session);
        bt->session = 0;
    }
    bt->control = bt->interrupt = 0;
    bt->deadline = 0;
    inst->scan_active = inst->state.connected = inst->state.connecting = inst->state.encrypted = 0;
    inst->conn_handle = 0xffff;
    clear_controls(inst);
}

static int classic_open(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    module_bt_config_t cfg = {.size = sizeof(cfg), .policy = MODULE_BT_POLICY_BALANCED,
                              .io_capability = MODULE_BT_IO_NONE, .event_depth = 16,
                              .options = MODULE_BT_OPT_RAM_BONDS};
    if (!classic_available(inst)) return MODULE_ERR_UNSUPPORTED;
    if (bt->session) return MODULE_OK;
    int rc = inst->host->bt.open(inst->owner_token, &cfg, &bt->session);
    if (rc != MODULE_OK) { bt->last_status = rc; return rc; }
    module_bt_capabilities_t caps = {.size = sizeof(caps)};
    rc = inst->host->bt.get_capabilities(bt->session,&caps);
    const uint32_t required = MODULE_BT_CAP_RAM_BONDS | MODULE_BT_CAP_ENCRYPTION;
    if (rc != MODULE_OK || (caps.flags & required) != required) {
        (void)inst->host->bt.close(bt->session);
        bt->session = 0;
        bt->last_status = rc != MODULE_OK ? rc : MODULE_ERR_UNSUPPORTED;
        return bt->last_status;
    }
    zero_bytes(&bt->stats,sizeof(bt->stats));
    bt->active = 1;
    inst->started = 1;
    inst->profile = DEVICE_PROFILE_CLASSIC_HID;
    inst->peer_addr_type = 0;
    return MODULE_OK;
}

static void classic_fail(hidpad_instance_t *inst, const char *message, int status)
{
    if (status) inst->cold->classic.last_status = status;
    classic_release(inst);
    set_error(inst, message);
    if (inst->auto_connect && !inst->manual_scan && classic_preferred(inst)) {
        /* An absent controller must not keep the shared radio paging.
         * Leave progressively longer Wi-Fi-only intervals between attempts. */
        uint32_t delay = inst->rescan_backoff_ms;
        if (delay < 5000u) delay = 5000u;
        schedule_rescan(inst,delay);
        inst->rescan_backoff_ms = delay >= 10000u ? 20000u : delay * 2u;
    }
}

static int classic_inquiry(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    /* Keep early replies even from clones with a non-HID device class. A single
     * inquiry covers both timing phases. Name requests never initiate pairing. */
    module_bt_scan_config_t cfg = {.size=sizeof(cfg), .duration_ms=16384,
                                   .max_results=6, .resolve_name=1};
    int rc = inst->host->bt.gap_scan(bt->session, &cfg);
    if (rc != MODULE_OK) return rc;
    bt->deadline = now_ms(inst) + 55000u; /* Up to six 5-second name requests. */
    inst->scan_active = 1;
    inst->phase = PHASE_SCANNING;
    mark_status_dirty(inst);
    return MODULE_OK;
}

static void classic_discovery(hidpad_instance_t *inst, const module_bt_event_t *e)
{
    char address[18];
    classic_addr_string(e->address, address);
    if (text_equal(address, "00:00:00:00:00:00") || text_equal(address, "FF:FF:FF:FF:FF:FF")) return;
    unsigned i = 0;
    while (i < inst->scan_result_count &&
           !text_equal(inst->cold->scan_results[i].address, address)) ++i;
    if (i == HIDPAD_MAX_SCAN_RESULTS) return;
    discovered_device_t *d = &inst->cold->scan_results[i];
    if (e->irq == MODULE_BT_IRQ_REMOTE_NAME) {
        if (i == inst->scan_result_count || e->status != MODULE_OK || !e->data_len) return;
        copy_text(d->name, sizeof(d->name), (const char *)e->data, e->data_len);
        d->profile = classic_profile(d->name);
    } else {
        if (i == inst->scan_result_count) {
            ++inst->scan_result_count;
            zero_bytes(d,sizeof(*d));
            copy_text(d->address,sizeof(d->address),address,17);
            d->profile = DEVICE_PROFILE_CLASSIC_HID;
            const char *name = (e->class_of_device & 0x1f00) == 0x500 ? "BT HID" : "BT";
            copy_text(d->name,sizeof(d->name),name,strlen(name));
        }
        inst->cold->classic.device_class[i] = e->class_of_device;
        d->rssi = e->rssi;
    }
    mark_status_dirty(inst);
}

static void classic_connect(hidpad_instance_t *inst, const char *address, const char *name)
{
    uint8_t peer[6];
    classic_pad_t *bt = &inst->cold->classic;
    if (!classic_address(address,peer)) { set_error(inst,"Invalid Classic address"); return; }
    clear_controls(inst);
    reset_gatt(inst);
    inst->conn_handle = 0xffff;
    inst->state.disconnect_reason = 0;
    inst->state.connected = inst->state.encrypted = 0;
    inst->last_error = NULL;
    copy_text(inst->state.address,sizeof(inst->state.address),address,17);
    copy_text(inst->state.name,sizeof(inst->state.name),name,strlen(name));
    bt->last_irq = bt->last_reason = 0;
    bt->last_status = MODULE_OK;
    int rc = classic_open(inst);
    inst->profile = classic_profile(name);
    if (inst->profile == DEVICE_PROFILE_CLASSIC_HID && classic_preferred(inst) &&
        text_equal(address,inst->cold->preferred_address)) inst->profile = inst->cold->preferred_profile;
    const uint32_t page_ms = inst->manual_scan ? 20000u : 5200u;
    if (rc == MODULE_OK) rc = inst->host->bt.gap_connect(bt->session,peer,page_ms);
    if (rc != MODULE_OK) { classic_fail(inst,"Classic page start failed",rc); return; }
    inst->state.connecting = 1;
    inst->phase = PHASE_CONNECTING;
    bt->deadline = now_ms(inst) + page_ms + 2000u;
    mark_status_dirty(inst);
}

static int16_t ps_axis(unsigned x)
{
    return x < 128 ? (int16_t)((int)x * 256 - 32768) : (int16_t)((x - 128) * 32767u / 127u);
}

/* HIDP DATA/Input includes the report ID. The extended DS4 packet has two
 * additional transport bytes before the same nine primary control bytes. */
static int decode_classic_ps(hidpad_decoded_report_t *out, const uint8_t *data, size_t len)
{
    if (len < 11 || data[0] != 0xa1) return 0;
    const uint8_t *p;
    if (data[1] == 0x01 && (len == 11 || len == 65)) p = data + 2;
    else if (data[1] == 0x11 && len == 79) p = data + 4;
    else return 0;
    unsigned hat = p[4] & 15;
    if (hat > 8 && hat != 15) return 0;
    zero_bytes(out,sizeof(*out));
    out->report_id = data[1];
    out->lx = ps_axis(p[0]); out->ly = p[1] == 0 ? 32767 : -ps_axis(p[1]);
    out->rx = ps_axis(p[2]); out->ry = p[3] == 0 ? 32767 : -ps_axis(p[3]);
    out->lt = p[7] * 257u; out->rt = p[8] * 257u;
    uint32_t b = 0;
    if (hat == 7 || hat == 0 || hat == 1) b |= BTN_UP;
    if (hat >= 1 && hat <= 3) b |= BTN_RIGHT;
    if (hat >= 3 && hat <= 5) b |= BTN_DOWN;
    if (hat >= 5 && hat <= 7) b |= BTN_LEFT;
    if (p[4] & 0x10) b |= BTN_X;
    if (p[4] & 0x20) b |= BTN_A;
    if (p[4] & 0x40) b |= BTN_B;
    if (p[4] & 0x80) b |= BTN_Y;
    if (p[5] & 1) b |= BTN_LB;
    if (p[5] & 2) b |= BTN_RB;
    if (p[5] & 0x10) b |= BTN_VIEW;
    if (p[5] & 0x20) b |= BTN_MENU;
    if (p[5] & 0x40) b |= BTN_LS;
    if (p[5] & 0x80) b |= BTN_RS;
    if (p[6] & 1) b |= BTN_HOME;
    if (p[6] & 2) b |= BTN_SHARE;
    out->buttons = b;
    out->raw_buttons = p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)(p[6] & 3) << 16);
    out->valid_mask = HIDPAD_VALID_GAME_BUTTONS | HIDPAD_VALID_LX | HIDPAD_VALID_LY |
                      HIDPAD_VALID_RX | HIDPAD_VALID_RY | HIDPAD_VALID_LT | HIDPAD_VALID_RT;
    return 1;
}

/* Includes the HIDP header and report ID. Both Xbox layouts use four
 * unsigned axes, two 10-bit triggers and a hat, but different button bits. */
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
    /* Discovery can be cancelled before the name arrives. Identify the
     * layout by the first complete input, then keep it for this session. */
    if (data[1] == 1 && (len == 17 || len == 18)) {
        if (inst->phase == PHASE_READY && inst->profile == DEVICE_PROFILE_CLASSIC_PS) return 0;
        const uint8_t *p = data + 2;
        if (read_u16(p+8) > 1023 || read_u16(p+10) > 1023 || p[12] > 8) return 0;
        uint8_t legacy[16];
        if (len == 17) {
            memcpy(legacy,p,13);
            unsigned b = p[13];
            legacy[13] = (b & 3) | ((b & 12) << 1) | ((b & 0x30) << 2);
            legacy[14] = ((b & 0xc0) >> 4) | ((p[14] & 3) << 5);
            legacy[15] = 0;
            p = legacy;
        }
        if (!decode_xbox(out,p,16)) return 0;
        out->report_id = 1;
        out->raw_buttons = data[15] | ((uint32_t)data[16] << 8);
        if (len == 18) out->raw_buttons |= (uint32_t)data[17] << 16;
        inst->profile = DEVICE_PROFILE_CLASSIC_XBOX;
        return 1;
    }
    if (inst->phase == PHASE_READY && inst->profile == DEVICE_PROFILE_CLASSIC_XBOX) return 0;
    if (!decode_classic_ps(out,data,len)) return 0;
    inst->profile = DEVICE_PROFILE_CLASSIC_PS;
    return 1;
}

static void classic_channel(hidpad_instance_t *inst, uint16_t psm)
{
    classic_pad_t *bt = &inst->cold->classic;
    int rc = inst->host->bt.l2cap_connect(bt->session, inst->conn_handle, psm, MODULE_BT_MAX_SDU);
    if (rc != MODULE_OK) { classic_fail(inst,"HID channel request failed",rc); return; }
    inst->phase = psm == CLASSIC_HID_CONTROL ? PHASE_CLASSIC_CONTROL : PHASE_CLASSIC_INTERRUPT;
    bt->deadline = now_ms(inst) + 8000u;
    mark_status_dirty(inst);
}

static void classic_event(hidpad_instance_t *inst, const module_bt_event_t *e)
{
    classic_pad_t *bt = &inst->cold->classic;
    if (!bt->session || e->session != bt->session || e->data_len > sizeof(e->data)) return;
    if (inst->conn_handle != 0xffff && e->conn_handle && e->conn_handle != inst->conn_handle) return;
    bt->last_irq = e->irq;
    bt->last_reason = e->reason;
    bt->last_status = e->status;
    switch (e->irq) {
    case MODULE_BT_IRQ_SCAN_RESULT:
    case MODULE_BT_IRQ_REMOTE_NAME:
        if (inst->scan_active) classic_discovery(inst,e);
        return;
    case MODULE_BT_IRQ_SCAN_DONE:
        if (!inst->scan_active) return;
        if (e->status != MODULE_OK) { classic_fail(inst,"Classic inquiry failed",e->status); return; }
        bt->deadline = 0;
        inst->scan_active = 0;
        inst->phase = PHASE_SELECT_DEVICE;
        finish_command(inst,NULL);
        mark_status_dirty(inst);
        return;
    case MODULE_BT_IRQ_CONNECTED: {
        if (inst->phase != PHASE_CONNECTING || !e->conn_handle) return;
        inst->conn_handle = e->conn_handle;
        inst->phase = PHASE_PAIRING;
        bt->deadline = now_ms(inst) + 13000u;
        int rc = inst->host->bt.gap_pair(bt->session,e->conn_handle);
        if (rc != MODULE_OK && rc != MODULE_ERR_BUSY) {
            classic_fail(inst,"Classic pairing request failed",rc); return;
        }
        mark_status_dirty(inst);
        return;
    }
    case MODULE_BT_IRQ_PAIR_DONE:
    case MODULE_BT_IRQ_SECURITY_UPDATE:
        if (e->status != MODULE_OK || (e->flags & 3) != 3) {
            if (e->irq == MODULE_BT_IRQ_PAIR_DONE || e->status != MODULE_OK || inst->state.encrypted) {
                inst->state.disconnect_reason = (uint16_t)e->reason;
                classic_fail(inst,e->reason == 0x08 ? "Classic link lost during pairing (0x08)" :
                             "Classic authentication or encryption failed",e->status);
            }
            return;
        }
        if (inst->phase == PHASE_PAIRING) {
            inst->state.encrypted = 1;
            classic_channel(inst,CLASSIC_HID_CONTROL);
        }
        return;
    case MODULE_BT_IRQ_PIN_REQUEST:
    case MODULE_BT_IRQ_CONFIRM_REQUEST:
    case MODULE_BT_IRQ_PASSKEY_REQUEST:
    case MODULE_BT_IRQ_PASSKEY_NOTIFY:
        classic_fail(inst,"This controller requires interactive pairing",MODULE_ERR_UNSUPPORTED);
        return;
    case MODULE_BT_IRQ_L2CAP_OPEN:
        if (e->status != MODULE_OK || !e->cid) {
            classic_fail(inst,e->psm == CLASSIC_HID_CONTROL ? "HID Control refused" : "HID Interrupt refused",e->status);
        } else if (e->psm == CLASSIC_HID_CONTROL && inst->phase == PHASE_CLASSIC_CONTROL) {
            bt->control = e->cid;
            classic_channel(inst,CLASSIC_HID_INTERRUPT);
        } else if (e->psm == CLASSIC_HID_INTERRUPT && inst->phase == PHASE_CLASSIC_INTERRUPT && e->cid != bt->control) {
            bt->interrupt = e->cid;
            inst->phase = PHASE_CLASSIC_INPUT;
            bt->deadline = now_ms(inst) + 10000u;
            mark_status_dirty(inst);
        }
        return;
    case MODULE_BT_IRQ_L2CAP_DATA:
        if (!bt->interrupt || e->cid != bt->interrupt || !inst->state.encrypted ||
            (inst->phase != PHASE_CLASSIC_INPUT && inst->phase != PHASE_READY)) return;
        remember_input_packet(inst,e->cid,e->data,e->data_len);
        if (!decode_classic_input(inst,e->data,e->data_len)) return;
        ++inst->input_notify_count;
        apply_decoded(inst,NULL,&inst->decoded_work);
        if (inst->phase != PHASE_READY) {
            inst->phase = PHASE_READY;
            inst->state.connected = 1;
            inst->state.connecting = 0;
            inst->manual_scan = 0;
            inst->rescan_backoff_ms = HIDPAD_RESCAN_MIN_MS;
            bt->deadline = 0;
            inst->last_error = NULL;
            finish_command(inst,NULL);
            mark_status_dirty(inst);
        }
        return;
    case MODULE_BT_IRQ_L2CAP_CLOSE:
        if (!e->cid || (e->cid != bt->control && e->cid != bt->interrupt)) return;
        classic_fail(inst,"HID channel closed",e->status);
        return;
    case MODULE_BT_IRQ_CONNECT_FAILED:
    case MODULE_BT_IRQ_DISCONNECTED:
        inst->state.disconnect_reason = (uint16_t)e->reason;
        classic_fail(inst,e->irq == MODULE_BT_IRQ_CONNECT_FAILED ?
                     "Classic page or ACL negotiation failed" : "Classic link lost",e->status);
        return;
    case MODULE_BT_IRQ_ERROR:
    case MODULE_BT_IRQ_OVERFLOW:
        classic_fail(inst,e->irq == MODULE_BT_IRQ_ERROR ? "Classic host error" :
                     "Classic event queue overflow",e->status);
        return;
    default: return;
    }
}

static void classic_poll(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    ++inst->cold->driver_poll_count;
    if (inst->auto_connect_dirty) {
        inst->auto_connect_dirty = 0;
        if (!inst->state.connected && !inst->state.connecting && !inst->scan_active) {
            if (!inst->auto_connect) inst->phase = PHASE_SELECT_DEVICE;
            else if (classic_preferred(inst)) {
                inst->manual_scan = 0;
                schedule_rescan(inst,0);
            }
        }
        mark_status_dirty(inst);
    }
    for (unsigned i = 0; bt->session && i < HIDPAD_EVENT_BUDGET; ++i) {
        bt->event.size = sizeof(bt->event);
        int rc = inst->host->bt.event_poll(bt->session,&bt->event);
        if (rc == MODULE_ERR_NOT_FOUND) break;
        if (rc != MODULE_OK) { classic_fail(inst,"Classic event poll failed",rc); return; }
        classic_event(inst,&bt->event);
    }
    if (bt->deadline && (int32_t)(now_ms(inst) - bt->deadline) >= 0) {
        const char *error = inst->phase == PHASE_CLASSIC_INPUT ?
            (inst->cold->last_report_len ? "Unknown Classic HID report format" : "No Classic HID input report") :
            inst->phase == PHASE_PAIRING ? "Classic pairing timed out" :
            inst->phase == PHASE_CONNECTING ? "Classic page timed out" :
            inst->scan_active ? "Classic inquiry timed out" : "HID channel timed out";
        classic_fail(inst,error,MODULE_ERR_IO);
    }
    if (inst->phase == PHASE_WAIT_RESCAN && (int32_t)(now_ms(inst)-inst->next_scan_ms) >= 0) {
        if (inst->auto_connect && !inst->manual_scan && classic_preferred(inst))
            classic_connect(inst,inst->cold->preferred_address,inst->cold->preferred_name);
        else { inst->phase = PHASE_SELECT_DEVICE; mark_status_dirty(inst); }
    }
}

static void classic_command(hidpad_instance_t *inst, worker_command_t command)
{
    classic_pad_t *bt = &inst->cold->classic;
    const module_bt_api_t *a = &inst->host->bt;
    if (command == WORKER_COMMAND_SCAN_CLASSIC || command == WORKER_COMMAND_SCAN) {
        if (inst->state.connected || inst->state.connecting) {
            finish_command(inst,"Disconnect the current controller first"); return;
        }
        if (!classic_available(inst)) {
            finish_command(inst,"Classic Bluetooth unavailable on this firmware"); return;
        }
        if (!bt->active) {
            if (inst->scan_active) (void)inst->host->ble.gap_scan_stop(inst->session);
            if (inst->host->ble.close(inst->session) != MODULE_OK) {
                finish_command(inst,"BLE transport busy"); return;
            }
            inst->session = 0;
        } else classic_release(inst);
        inst->scan_result_count = inst->scan_active = inst->auto_connect_dirty = 0;
        inst->manual_scan = 1;
        inst->state.address[0] = inst->state.name[0] = 0;
        inst->state.disconnect_reason = 0;
        inst->profile = DEVICE_PROFILE_HID;
        reset_gatt(inst);
        clear_controls(inst);
        if (command == WORKER_COMMAND_SCAN) {
            bt->active = 0;
            inst->started = 0;
            if (start_ble(inst,1) != MODULE_OK) {
                if (!inst->started) { bt->active = 1; inst->started = 1; }
                set_error(inst,"BLE restart failed");
            }
            return;
        }
        zero_bytes(bt,sizeof(*bt));
        bt->active = 1;
        int rc = classic_open(inst);
        if (rc == MODULE_OK) rc = classic_inquiry(inst);
        if (rc != MODULE_OK) classic_fail(inst,"Classic radio unavailable",rc);
        return;
    }
    if (command == WORKER_COMMAND_DISCONNECT || command == WORKER_COMMAND_FORGET) {
        const char *address = inst->state.address[0] ? inst->state.address :
            (classic_preferred(inst) ? inst->cold->preferred_address : "");
        uint8_t peer[6];
        if (command == WORKER_COMMAND_FORGET && (!a->gap_forget_device || !classic_address(address,peer))) {
            finish_command(inst,"No Classic controller selected"); return;
        }
        inst->manual_scan = 1;
        if (bt->session && inst->conn_handle != 0xffff)
            (void)a->gap_disconnect(bt->session,inst->conn_handle);
        classic_release(inst);
        inst->phase = PHASE_SELECT_DEVICE;
        if (command == WORKER_COMMAND_FORGET) {
            int rc = classic_open(inst);
            if (rc == MODULE_OK) rc = a->gap_forget_device(bt->session,peer);
            if (rc != MODULE_OK && rc != MODULE_ERR_NOT_FOUND) {
                finish_command(inst,"Cannot forget Classic controller"); return;
            }
            inst->cold->preferred_address[0] = 0;
            inst->cold->preferred_metadata_valid = 0;
            inst->state.address[0] = inst->state.name[0] = 0;
        }
        finish_command(inst,NULL);
        return;
    }
    if (command == WORKER_COMMAND_PAIR && inst->phase == PHASE_READY && inst->state.encrypted) {
        finish_command(inst,NULL); return;
    }
    if (command == WORKER_COMMAND_CONNECT && inst->scan_active &&
        inst->cold->command_device_valid && is_classic_profile(inst->cold->command_device.profile)) {
        /* The selected entry was copied under the mutex. Cancel remaining name
         * queries and start a new session so their events cannot affect paging. */
        classic_release(inst);
    }
    if (inst->state.connected || inst->state.connecting || inst->scan_active) {
        finish_command(inst,"Classic controller busy"); return;
    }
    if (command == WORKER_COMMAND_CONNECT && inst->cold->command_device_valid &&
        is_classic_profile(inst->cold->command_device.profile)) {
        inst->manual_scan = 1;
        classic_connect(inst,inst->cold->command_device.address,inst->cold->command_device.name);
    } else if (command == WORKER_COMMAND_RESCAN && inst->auto_connect && classic_preferred(inst)) {
        inst->manual_scan = 0;
        classic_connect(inst,inst->cold->preferred_address,inst->cold->preferred_name);
    } else finish_command(inst,"Select a Classic controller first");
}

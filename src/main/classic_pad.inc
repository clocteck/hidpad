/* Runs on hidpad_worker under the same mutex as the BLE driver. No Lua BT API. */
#define CLASSIC_HID_CONTROL 0x0011u
#define CLASSIC_HID_INTERRUPT 0x0013u

static int classic_available(const hidpad_instance_t *inst)
{
    const module_bt_api_t *a = &inst->host->bt;
    return a->open && a->close && a->get_capabilities && a->event_poll && a->gap_scan && a->gap_connect &&
           a->gap_pair && a->gap_disconnect && a->l2cap_connect;
}

static device_profile_t classic_profile(const char *name)
{
    if (text_equal(name, "Pro Controller") || text_equal(name, "Switch Pro Controller") ||
        text_equal(name, "Nintendo Switch Pro Controller")) return DEVICE_PROFILE_CLASSIC_SWITCH;
    if (text_contains(name, "xbox")) return DEVICE_PROFILE_CLASSIC_XBOX;
    if (text_contains(name, "dualsense")) return DEVICE_PROFILE_CLASSIC_PS5;
    if (text_equal(name, "Wireless Controller") || text_contains(name, "dualshock"))
        return DEVICE_PROFILE_CLASSIC_PS;
    return DEVICE_PROFILE_CLASSIC_HID;
}

static int classic_preferred(const hidpad_instance_t *inst)
{
    return inst->cold->preferred_metadata_valid && inst->cold->preferred_address[0] &&
           is_classic_profile(inst->cold->preferred_profile);
}

static int saved_xbox(const hidpad_instance_t *inst)
{
    return classic_preferred(inst) && inst->cold->preferred_profile == DEVICE_PROFILE_CLASSIC_XBOX;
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
    bt->peer_name_requested = bt->pro.step = 0;
    bt->missing_names = bt->reading_names = bt->name_in_flight = 0;
    bt->deadline = 0;
    inst->scan_active = inst->state.connected = inst->state.connecting = inst->state.encrypted = 0;
    inst->conn_handle = 0xffff;
    clear_controls(inst);
}

static int classic_open(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    module_bt_config_t cfg = {.size = sizeof(cfg), .policy = MODULE_BT_POLICY_LOW_POWER,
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

static int classic_inquiry(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    /* The first pass uses firmware gamepad-first resolution. On repeated
     * passes request names only for peers still missing one. */
    int supplement = inst->manual_scan && inst->rounds_left && inst->rounds_left < HIDPAD_MANUAL_ROUNDS &&
                     inst->host->bt.gap_remote_name;
    module_bt_scan_config_t cfg = {.size=sizeof(cfg),
                                   .duration_ms=inst->manual_scan ? HIDPAD_MANUAL_CLASSIC_MS : HIDPAD_AUTO_CLASSIC_MS,
                                   .max_results=HIDPAD_MAX_CLASSIC_RESULTS, .resolve_name=!supplement};
    inst->cold->bt_start_ms = now_ms(inst);
    inst->cold->bt_found_ms = inst->cold->bt_name_ms = 0;
    inst->cold->bt_name_done_ms = inst->cold->bt_name_peer = 0;
    inst->cold->bt_name_status = MODULE_OK;
    int rc = inst->host->bt.gap_scan(bt->session, &cfg);
    if (rc != MODULE_OK) return rc;
    bt->deadline = now_ms(inst) + cfg.duration_ms + cfg.max_results * 5000u + 3000u;
    inst->scan_active = 1;
    inst->phase = PHASE_SCANNING;
    mark_status_dirty(inst);
    return MODULE_OK;
}

static int classic_name_known(const char *name)
{
    return name[0] && !text_equal(name,"BT") && !text_equal(name,"BT HID");
}

static void classic_fail(hidpad_instance_t *inst, const char *message, int status)
{
    classic_pad_t *bt = &inst->cold->classic;
    int retry = inst->auto_connect && !inst->manual_scan;
    int was_ready = inst->phase == PHASE_READY;
    if (status) bt->last_status = status;
    classic_release(inst);
    set_error(inst,message);
    if (retry) {
        if (was_ready) inst->rescan_backoff_ms = HIDPAD_RESCAN_MIN_MS;
        schedule_rescan_with_backoff(inst);
    }
}

static void classic_discovery(hidpad_instance_t *inst, const module_bt_event_t *e)
{
    char address[18];
    classic_addr_string(e->address, address);
    if (text_equal(address, "00:00:00:00:00:00") || text_equal(address, "FF:FF:FF:FF:FF:FF")) return;
    unsigned i = 0, count = 0;
    for (; i < inst->scan_result_count; ++i) {
        const discovered_device_t *entry = &inst->cold->scan_results[i];
        if (!is_classic_profile(entry->profile)) continue;
        if (text_equal(entry->address,address)) break;
        ++count;
    }
    if (i == HIDPAD_MAX_SCAN_RESULTS || (i == inst->scan_result_count && count == HIDPAD_MAX_CLASSIC_RESULTS)) return;
    discovered_device_t *d = &inst->cold->scan_results[i];
    if (e->irq == MODULE_BT_IRQ_REMOTE_NAME) {
        if (i == inst->scan_result_count) return;
        /* SCAN_DONE reports inquiry status, independently of each name request. */
        if (inst->scan_active) {
            inst->cold->bt_name_done_ms = now_ms(inst);
            inst->cold->bt_name_peer = (uint16_t)((e->address[4] << 8) | e->address[5]);
            inst->cold->bt_name_status = e->status;
        }
        if (e->status != MODULE_OK || !e->data_len) return;
        if (!inst->manual_scan && e->data_len >= sizeof(d->name)) return;
        copy_text(d->name, sizeof(d->name), (const char *)e->data, e->data_len);
        d->profile = classic_profile(d->name);
        if (inst->scan_active && !inst->cold->bt_name_ms) inst->cold->bt_name_ms = inst->cold->bt_name_done_ms;
    } else {
        if (i == inst->scan_result_count) {
            ++inst->scan_result_count;
            zero_bytes(d,sizeof(*d));
            copy_text(d->address,sizeof(d->address),address,17);
            d->profile = DEVICE_PROFILE_CLASSIC_HID;
            const char *name = inst->manual_scan && classic_preferred(inst) && text_equal(inst->cold->preferred_address,address) &&
                inst->cold->preferred_name[0] ? inst->cold->preferred_name :
                (e->class_of_device & 0x1f00) == 0x500 ? "BT HID" : "BT";
            copy_text(d->name,sizeof(d->name),name,strlen(name));
        }
        if (!inst->cold->bt_found_ms) inst->cold->bt_found_ms = now_ms(inst);
        inst->cold->classic.device_class[i] = e->class_of_device;
        if (!classic_name_known(d->name)) inst->cold->classic.missing_names |= 1u << i;
        d->rssi = e->rssi;
    }
    mark_status_dirty(inst);
}

static void classic_connect(hidpad_instance_t *inst, const char *address, const char *name, int saved_attempt)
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
    zero_bytes(&bt->pro,sizeof(bt->pro));
    int rc = classic_open(inst);
    inst->profile = classic_profile(name);
    if (inst->profile == DEVICE_PROFILE_CLASSIC_HID && classic_preferred(inst) &&
        text_equal(address,inst->cold->preferred_address)) inst->profile = inst->cold->preferred_profile;
    const uint32_t page_ms = saved_attempt ? 5200u : 20000u;
    if (rc == MODULE_OK) rc = inst->host->bt.gap_connect(bt->session,peer,page_ms);
    if (rc != MODULE_OK) { classic_fail(inst,"Classic page start failed",rc); return; }
    inst->state.connecting = 1;
    inst->phase = PHASE_CONNECTING;
    bt->deadline = now_ms(inst) + page_ms + 2000u;
    mark_status_dirty(inst);
}

#include "switch_pro.inc"
#include "classic_reports.inc"

/* Selecting a device mid-inquiry can skip name resolution. Some controllers
 * need host output before the first input, so ask as soon as HID is open. */
static void classic_peer_name(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    uint8_t peer[6];
    if (!bt->peer_name_requested && !classic_name_known(inst->state.name) &&
        inst->host->bt.gap_remote_name && classic_address(inst->state.address,peer) &&
        inst->host->bt.gap_remote_name(bt->session,peer,5000u) == MODULE_OK)
        bt->peer_name_requested = 1;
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

static void classic_auto_connect(hidpad_instance_t *inst)
{
    const int saved = saved_xbox(inst);
    const discovered_device_t *match = NULL, *xbox = NULL;
    unsigned matches = 0, xboxes = 0;
    for (unsigned i = 0; i < inst->scan_result_count; ++i) {
        const discovered_device_t *d = &inst->cold->scan_results[i];
        if (d->profile != DEVICE_PROFILE_CLASSIC_XBOX) continue;
        if (saved && text_equal(d->address,inst->cold->preferred_address)) {
            match = d;
            matches = 1;
            break;
        }
        xbox = d;
        ++xboxes;
        if (saved && text_equal(d->name, inst->cold->preferred_name)) {
            match = d;
            ++matches;
        }
    }
    /* An original Xbox address or one unambiguous saved name takes
     * priority over BLE. Otherwise, prefer BLE over a new Classic Xbox. */
    discovered_device_t *ble = select_auto_device(inst);
    if (matches == 1) {
        classic_connect(inst,match->address,match->name,0);
    } else if (ble) {
        if (!select_transport(inst,0)) {
            schedule_rescan_with_backoff(inst);
            return;
        }
        inst->manual_scan = 0;
        if (!connect_device(inst,ble)) schedule_rescan_with_backoff(inst);
    } else if (xboxes == 1) {
        classic_connect(inst,xbox->address,xbox->name,0);
    } else {
        classic_release(inst);
        finish_command_kind(inst,WORKER_COMMAND_RESCAN,xboxes ? "Multiple Xbox controllers found" : "No controller found");
        schedule_rescan_with_backoff(inst);
    }
}

static void classic_scan_finished(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    bt->deadline = 0;
    inst->cold->bt_end_ms = now_ms(inst);
    inst->scan_active = 0;
    if (!inst->manual_scan && inst->auto_connect) {
        classic_auto_connect(inst);
        return;
    }
    if (inst->manual_scan && inst->rounds_left && --inst->rounds_left) {
        if (select_transport(inst,0) && !start_scan(inst)) finish_command(inst,"BLE scan start failed");
        return;
    }
    inst->phase = PHASE_SELECT_DEVICE;
    finish_command(inst,NULL);
    mark_status_dirty(inst);
}

/* Keep the worker responsive while the previous remote-name job exits. */
static void classic_read_names(hidpad_instance_t *inst)
{
    classic_pad_t *bt = &inst->cold->classic;
    if (bt->name_in_flight) return;
    unsigned index = HIDPAD_MAX_SCAN_RESULTS;
    for (unsigned i=0; i<inst->scan_result_count; ++i) {
        if (!(bt->missing_names & (1u << i))) continue;
        if (index == HIDPAD_MAX_SCAN_RESULTS) index = i;
        unsigned kind = bt->device_class[i] & 0x1f3cu;
        if (kind == 0x0504 || kind == 0x0508) { index = i; break; }
    }
    if (index == HIDPAD_MAX_SCAN_RESULTS) {
        bt->reading_names = 0;
        classic_scan_finished(inst);
        return;
    }
    uint8_t peer[6];
    if (classic_address(inst->cold->scan_results[index].address,peer)) {
        int rc = inst->host->bt.gap_remote_name(bt->session,peer,5000u);
        if (rc == MODULE_ERR_BUSY) return;
        if (rc == MODULE_OK) bt->name_in_flight = index + 1;
    }
    bt->missing_names &= ~(1u << index);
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
        if (inst->scan_active) {
            if (e->irq == MODULE_BT_IRQ_REMOTE_NAME && bt->name_in_flight) {
                char address[18];
                classic_addr_string(e->address,address);
                if (!text_equal(address,inst->cold->scan_results[bt->name_in_flight-1].address)) return;
                bt->name_in_flight = 0;
            }
            classic_discovery(inst,e);
        } else if (e->irq == MODULE_BT_IRQ_REMOTE_NAME &&
                 (inst->phase == PHASE_READY || inst->phase == PHASE_CLASSIC_INPUT) &&
                 e->status == MODULE_OK && e->data_len && e->data_len < sizeof(inst->state.name) &&
                 !classic_name_known(inst->state.name)) {
            char address[18];
            classic_addr_string(e->address,address);
            if (!text_equal(address,inst->state.address)) return;
            copy_text(inst->state.name,sizeof(inst->state.name),(const char *)e->data,e->data_len);
            classic_discovery(inst,e);
            if (inst->phase == PHASE_CLASSIC_INPUT && inst->profile == DEVICE_PROFILE_CLASSIC_HID &&
                classic_profile(inst->state.name) == DEVICE_PROFILE_CLASSIC_SWITCH) {
                inst->profile = DEVICE_PROFILE_CLASSIC_SWITCH;
                switch_pro_start(inst);
            }
            mark_status_dirty(inst);
        }
        return;
    case MODULE_BT_IRQ_SCAN_DONE:
        if (!inst->scan_active) return;
        if (e->status != MODULE_OK) { classic_fail(inst,"Classic inquiry failed",e->status); return; }
        if (inst->manual_scan && inst->rounds_left && inst->rounds_left < HIDPAD_MANUAL_ROUNDS &&
            inst->host->bt.gap_remote_name && bt->missing_names) {
            bt->reading_names = 1;
        } else {
            classic_scan_finished(inst);
        }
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
            if (inst->profile == DEVICE_PROFILE_CLASSIC_SWITCH) switch_pro_start(inst);
            else if (inst->profile == DEVICE_PROFILE_CLASSIC_HID) classic_peer_name(inst);
            mark_status_dirty(inst);
        }
        return;
    case MODULE_BT_IRQ_L2CAP_CAN_SEND:
        if (bt->pro.busy && e->cid == bt->interrupt) bt->pro.next_ms = now_ms(inst);
        return;
    case MODULE_BT_IRQ_L2CAP_DATA: {
        if (!bt->interrupt || e->cid != bt->interrupt || !inst->state.encrypted ||
            (inst->phase != PHASE_CLASSIC_INPUT && inst->phase != PHASE_READY)) return;
        const int reply = inst->profile == DEVICE_PROFILE_CLASSIC_SWITCH && e->data_len >= 2 &&
                          e->data[0] == 0xa1 && e->data[1] == 0x21;
        if (reply && !switch_pro_reply(inst,e->data,e->data_len)) return;
        remember_input_packet(inst,e->cid,e->data,e->data_len);
        device_profile_t previous = inst->profile;
        if (reply) {
            if (!decode_classic_switch(&inst->decoded_work,e->data,e->data_len)) return;
        } else {
            if (!decode_classic_input(inst,e->data,e->data_len)) return;
            if (inst->profile == DEVICE_PROFILE_CLASSIC_SWITCH && bt->pro.step == PRO_QUERY)
                bt->pro.step = PRO_IDLE;
        }
        if (previous != inst->profile) mark_status_dirty(inst);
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
            if (inst->profile == DEVICE_PROFILE_CLASSIC_SWITCH && !reply) switch_pro_live(inst);
            classic_peer_name(inst);
        }
        return;
    }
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
    for (unsigned i = 0; bt->session && i < HIDPAD_EVENT_BUDGET; ++i) {
        bt->event.size = sizeof(bt->event);
        int rc = inst->host->bt.event_poll(bt->session,&bt->event);
        if (rc == MODULE_ERR_NOT_FOUND) break;
        if (rc != MODULE_OK) { classic_fail(inst,"Classic event poll failed",rc); return; }
        classic_event(inst,&bt->event);
    }
    if (bt->reading_names) classic_read_names(inst);
    if (bt->deadline && (int32_t)(now_ms(inst) - bt->deadline) >= 0) {
        const char *error = inst->phase == PHASE_CLASSIC_INPUT ?
            (inst->cold->last_report_len ? "Unknown Classic HID report format" :
             bt->pro.mode_ack ? "Switch mode acknowledged but no HID input" :
             bt->pro.sent ? "No Switch HID input after initialization" :
             bt->pro.send_status ? "Switch HID output unavailable" : "No Classic HID input report") :
            inst->phase == PHASE_PAIRING ? "Classic pairing timed out" :
            inst->phase == PHASE_CONNECTING ? "Classic page timed out" :
            inst->scan_active ? "Classic inquiry timed out" : "HID channel timed out";
        classic_fail(inst,error,MODULE_ERR_IO);
    }
    if (bt->pro.step) switch_pro_poll(inst);
    if (inst->phase == PHASE_WAIT_RESCAN && (int32_t)(now_ms(inst)-inst->next_scan_ms) >= 0) {
        if (!inst->auto_connect || inst->manual_scan) {
            inst->phase = PHASE_SELECT_DEVICE;
            mark_status_dirty(inst);
        } else {
            if (!select_transport(inst,0)) {
                schedule_rescan_with_backoff(inst);
                return;
            }
            inst->manual_scan = 0;
            start_scan(inst);
        }
    }
}

static int enter_classic(hidpad_instance_t *inst)
{
    if (inst->state.connected || inst->state.connecting) {
        finish_command(inst,"Disconnect the current controller first"); return 0;
    }
    if (!classic_available(inst)) {
        finish_command(inst,"Classic Bluetooth unavailable on this firmware"); return 0;
    }
    classic_pad_t *bt = &inst->cold->classic;
    if (bt->active) classic_release(inst);
    else {
        if (inst->scan_active) (void)inst->host->ble.gap_scan_stop(inst->session);
        if (inst->host->ble.close(inst->session) != MODULE_OK) {
            finish_command(inst,"BLE transport busy"); return 0;
        }
        inst->session = 0;
    }
    inst->scan_active = inst->auto_connect_dirty = 0;
    inst->manual_scan = 1;
    inst->state.address[0] = inst->state.name[0] = 0;
    inst->state.disconnect_reason = 0;
    inst->profile = DEVICE_PROFILE_CLASSIC_HID;
    reset_gatt(inst);
    clear_controls(inst);
    bt->active = 1;
    return 1;
}

static void classic_scan(hidpad_instance_t *inst, worker_command_t command)
{
    if (!enter_classic(inst)) {
        if (command == WORKER_COMMAND_NONE) schedule_rescan_with_backoff(inst);
        return;
    }
    inst->manual_scan = command != WORKER_COMMAND_NONE;
    if (command == WORKER_COMMAND_SCAN_CLASSIC) {
        inst->rounds_left = 0;
        inst->scan_result_count = 0;
    }
    int rc = classic_open(inst);
    if (rc == MODULE_OK) rc = classic_inquiry(inst);
    if (rc != MODULE_OK) classic_fail(inst,"Classic radio unavailable",rc);
}

static void classic_command(hidpad_instance_t *inst, worker_command_t command)
{
    classic_pad_t *bt = &inst->cold->classic;
    const module_bt_api_t *a = &inst->host->bt;
    if (command == WORKER_COMMAND_DISCONNECT || command == WORKER_COMMAND_FORGET) {
        const char *address = inst->state.connected ? inst->state.address : inst->cold->preferred_address;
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
        classic_connect(inst,inst->cold->command_device.address,inst->cold->command_device.name,0);
    } else if (command == WORKER_COMMAND_RESCAN && inst->auto_connect && saved_xbox(inst)) {
        inst->manual_scan = 0;
        classic_connect(inst,inst->cold->preferred_address,inst->cold->preferred_name,1);
    } else finish_command(inst,"Select a Classic controller first");
}

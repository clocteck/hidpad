/* Reuse BLE regression checks and the driver's real worker command dispatcher. */
#include "hidpad_state_test.c"

static int classic_opened, pairing, psm, closed;
static uint32_t last_page_ms;
static int host_without_ram_bonds;
static int32_t bt_open(uint32_t owner, const module_bt_config_t *cfg, module_bt_session_t *s)
{
    (void)owner;
    if (test_inst.session || cfg->size != sizeof(*cfg) || cfg->options != MODULE_BT_OPT_RAM_BONDS) return MODULE_ERR_BUSY;
    *s = 17; ++classic_opened; return MODULE_OK;
}
static int32_t bt_close(module_bt_session_t s) { if (s == 17) ++closed; return MODULE_OK; }
static int32_t bt_caps(module_bt_session_t s, module_bt_capabilities_t *out)
{
    if (s != 17 || out->size != sizeof(*out)) return MODULE_ERR_INVALID_ARG;
    out->flags=MODULE_BT_CAP_ENCRYPTION |
               (host_without_ram_bonds ? MODULE_BT_CAP_PERSIST_BONDS : MODULE_BT_CAP_RAM_BONDS);
    return MODULE_OK;
}
static int32_t bt_scan(module_bt_session_t s, const module_bt_scan_config_t *cfg)
{ return s == 17 && cfg->size == sizeof(*cfg) && !cfg->class_mask &&
         cfg->resolve_name && cfg->duration_ms > 10240 ? MODULE_OK : MODULE_ERR_INVALID_ARG; }
static int32_t bt_connect(module_bt_session_t s, const uint8_t *a, uint32_t ms)
{ last_page_ms=ms; return s == 17 && ms && a[0] == 1 && a[5] == 6 ? MODULE_OK : MODULE_ERR_INVALID_ARG; }
static int32_t bt_pair(module_bt_session_t s, uint16_t h)
{ (void)s; pairing = h; return MODULE_OK; }
static int32_t bt_channel(module_bt_session_t s, uint16_t h, uint16_t port, uint16_t mtu)
{ (void)s; (void)h; psm = port; return mtu == 672 ? MODULE_OK : MODULE_ERR_INVALID_ARG; }
static int32_t bt_poll(module_bt_session_t s, module_bt_event_t *e)
{ (void)s; (void)e; return MODULE_ERR_NOT_FOUND; }
static int command(worker_command_t cmd, const char *address)
{
    if (prepare_command(&test_inst,cmd,address) != MODULE_OK) return 0;
    execute_worker_command(&test_inst,cmd);
    return test_cold.command_status != 3;
}
int main(void)
{
    const uint8_t basic[] = {0xa1,1,128,128,255,0,0x21,0x31,1,255,0};
    const uint8_t extended[] = {0xa1,0x11,0x80,0,128,128,128,128,8,0,0,0,0};
    module_bt_event_t e = {.size=sizeof(e), .session=17, .address={1,2,3,4,5,6}};
    int ble = run_tests();
    if (ble) return ble;
    setup(); test_inst.session=1; test_inst.scan_active=1;
    CHECK(!command(WORKER_COMMAND_SCAN_CLASSIC, 0) && test_inst.session==1);
    test_host.bt.open=bt_open; test_host.bt.close=bt_close; test_host.bt.get_capabilities=bt_caps;
    test_host.bt.gap_scan=bt_scan; test_host.bt.gap_connect=bt_connect;
    test_host.bt.gap_pair=bt_pair; test_host.bt.l2cap_connect=bt_channel;
    test_host.bt.event_poll=bt_poll; test_host.bt.gap_disconnect=test_disconnect;
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,0) && classic_opened==1 && test_inst.scan_active);
    e.irq=MODULE_BT_IRQ_SCAN_RESULT; e.class_of_device=0x2508;
    CHECK(classic_profile("BT HID") == DEVICE_PROFILE_CLASSIC_HID);
    CHECK(classic_profile("Xbox Wireless Controller") == DEVICE_PROFILE_CLASSIC_XBOX);
    classic_event(&test_inst,&e); classic_event(&test_inst,&e);
    CHECK(test_inst.scan_result_count==1 && !test_inst.state.connected);
    CHECK(test_cold.classic.device_class[0]==0x2508);
    e.irq=MODULE_BT_IRQ_REMOTE_NAME; e.data_len=19;
    memcpy(e.data,"Wireless Controller",19); classic_event(&test_inst,&e);
    CHECK(text_equal(test_cold.scan_results[0].name,"Wireless Controller"));
    e.data_len=0;
    e.irq=MODULE_BT_IRQ_SCAN_DONE; classic_event(&test_inst,&e);
    CHECK(command(WORKER_COMMAND_CONNECT,"01:02:03:04:05:06"));
    e.conn_handle=7; e.irq=MODULE_BT_IRQ_CONNECTED; classic_event(&test_inst,&e);
    CHECK(pairing==7 && !psm && test_inst.state.connecting && last_page_ms==20000);
    e.irq=MODULE_BT_IRQ_SECURITY_UPDATE; e.flags=3; classic_event(&test_inst,&e);
    CHECK(psm==0x11 && !test_inst.state.connected);
    e.irq=MODULE_BT_IRQ_PAIR_DONE; classic_event(&test_inst,&e);
    e.irq=MODULE_BT_IRQ_L2CAP_OPEN; e.psm=0x11; e.cid=0x40; classic_event(&test_inst,&e);
    CHECK(psm==0x13 && !test_inst.state.connected);
    e.psm=0x13; e.cid=0x41; classic_event(&test_inst,&e);
    e.irq=MODULE_BT_IRQ_L2CAP_DATA; memcpy(e.data,basic,sizeof(basic));
    e.data_len=5; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    e.data_len=sizeof(basic); e.cid=0x40; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    e.cid=0x41; classic_event(&test_inst,&e);
    CHECK(test_inst.state.connected && test_inst.state.encrypted && test_inst.phase==PHASE_READY);
    CHECK(test_inst.state.buttons==(BTN_A|BTN_UP|BTN_RIGHT|BTN_LB|BTN_VIEW|BTN_MENU|BTN_HOME));
    CHECK(test_inst.state.lt==65535 && test_inst.state.ry==32767 && test_inst.state.rx==32767);
    CHECK(test_cold.command_status==2);
    memcpy(e.data,extended,sizeof(extended)); e.data_len=79; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.buttons && test_inst.state.report_id==0x11);
    /* Separate classic gamepad payloads include HIDP and report ID. */
    CHECK(test_inst.profile==DEVICE_PROFILE_CLASSIC_PS);
    const uint8_t xbox[] = {0xa1,1,0,128,255,127,0,128,255,127,255,3,0,0,2,0x55,0x02,0};
    device_profile_t parsed;
    CHECK(parse_profile_text(profile_text(DEVICE_PROFILE_CLASSIC_XBOX), &parsed));
    CHECK(parsed == DEVICE_PROFILE_CLASSIC_XBOX && is_classic_profile(parsed));
    memcpy(e.data,xbox,sizeof(xbox)); e.data_len=17;
    classic_event(&test_inst,&e);
    CHECK(test_inst.profile==DEVICE_PROFILE_CLASSIC_PS && !test_inst.state.buttons);
    test_inst.phase=PHASE_CLASSIC_INPUT; test_inst.state.connected=0;
    test_inst.profile=DEVICE_PROFILE_CLASSIC_HID;
    e.data_len=3; e.data[1]=2; e.data[2]=1;
    classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    memcpy(e.data,xbox,sizeof(xbox)); e.data_len=17; e.data[14]=9;
    classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    e.data[14]=2; e.data[11]=4;
    classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    e.data[11]=3;
    classic_event(&test_inst,&e);
    CHECK(test_inst.profile==DEVICE_PROFILE_CLASSIC_XBOX);
    CHECK(test_inst.state.buttons==(BTN_A|BTN_X|BTN_LB|BTN_VIEW|BTN_RS|BTN_UP|BTN_RIGHT));
    CHECK(test_inst.state.lt==65535 && test_inst.state.lx==0 && test_inst.state.ly==0);
    e.data_len=3; e.data[1]=2; e.data[2]=1;
    classic_event(&test_inst,&e);
    CHECK((test_inst.state.buttons & (BTN_HOME|BTN_A))==(BTN_HOME|BTN_A));
    e.data[2]=0; classic_event(&test_inst,&e);
    CHECK(!(test_inst.state.buttons & BTN_HOME));
    memcpy(e.data,xbox,sizeof(xbox)); e.data_len=18; e.data[14]=0; e.data[15]=0x4a; e.data[16]=0x24;
    classic_event(&test_inst,&e);
    CHECK(test_inst.state.buttons==(BTN_B|BTN_X|BTN_LB|BTN_VIEW|BTN_LS));
    e.irq=MODULE_BT_IRQ_DISCONNECTED; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected && !test_inst.state.buttons);
    CHECK(command(WORKER_COMMAND_SCAN,0) && closed==1 && test_inst.session==1 && scans==1);
    e.irq=MODULE_BT_IRQ_DISCONNECTED;
    classic_event(&test_inst,&e);
    CHECK(!test_cold.classic.active && test_inst.scan_active);
    e.irq=MODULE_BT_IRQ_SCAN_DONE;
    module_ble_event_t done={.irq=MODULE_BLE_IRQ_SCAN_DONE};
    handle_event(&test_inst,&done);
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,0));
    CHECK(command(WORKER_COMMAND_DISCONNECT,0));
    CHECK(!test_inst.scan_active && test_cold.command_status==2 && closed==2);
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,0));
    e.irq=MODULE_BT_IRQ_SCAN_RESULT;
    e.conn_handle=0;
    classic_event(&test_inst,&e);
    CHECK(!command(WORKER_COMMAND_CONNECT,"01:02:03:04:05:07"));
    CHECK(test_inst.scan_active && test_cold.command_status==1);
    CHECK(command(WORKER_COMMAND_CONNECT,"01:02:03:04:05:06"));
    CHECK(!test_inst.scan_active && test_inst.state.connecting && closed==3);
    e.irq=MODULE_BT_IRQ_CONNECTED; e.conn_handle=9; classic_event(&test_inst,&e);
    e.irq=MODULE_BT_IRQ_PAIR_DONE; e.status=MODULE_ERR_IO; e.reason=8;
    classic_event(&test_inst,&e);
    CHECK(test_inst.state.disconnect_reason==8 && test_cold.command_status==3 && closed==4);
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,0));
    clock_ms+=60000; classic_poll(&test_inst);
    CHECK(!test_inst.scan_active && test_cold.command_status==3 && closed==5);
    /* Startup should not page before Wi-Fi can join. A known address gets
     * shorter attempts and longer pauses than a user-selected controller. */
    test_inst.started=0; test_inst.auto_connect=1; test_inst.manual_scan=0;
    test_inst.auto_connect_dirty=1; test_cold.preferred_metadata_valid=1;
    test_cold.preferred_profile=DEVICE_PROFILE_CLASSIC_XBOX;
    copy_text(test_cold.preferred_address,sizeof(test_cold.preferred_address),"01:02:03:04:05:06",17);
    clock_ms=300; last_page_ms=0;
    CHECK(driver_start(&test_inst)==MODULE_OK);
    classic_poll(&test_inst);
    CHECK(test_inst.phase==PHASE_WAIT_RESCAN && !last_page_ms);
    clock_ms=test_inst.next_scan_ms; CHECK(clock_ms==10000);
    classic_poll(&test_inst);
    CHECK(test_inst.state.connecting && last_page_ms==5200);
    clock_ms+=7300; classic_poll(&test_inst);
    CHECK(test_inst.phase==PHASE_WAIT_RESCAN && test_inst.next_scan_ms-clock_ms>=5000);
    clock_ms=test_inst.next_scan_ms; classic_poll(&test_inst);
    CHECK(test_inst.state.connecting);
    clock_ms+=7300; classic_poll(&test_inst);
    CHECK(test_inst.phase==PHASE_WAIT_RESCAN && test_inst.next_scan_ms-clock_ms>=10000);
    host_without_ram_bonds=1;
    int close_count=closed;
    CHECK(classic_open(&test_inst)==MODULE_ERR_UNSUPPORTED);
    CHECK(!test_cold.classic.session && closed==close_count+1);
    return 0;
}

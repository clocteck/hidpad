/* Reuse BLE regression checks and the driver's real worker command dispatcher. */
#include "hidpad_state_test.c"
#include "classic_reports_test.inc"

static int bt_resolutions;
static int32_t count_proc(void *ctx, uint32_t id, void **out)
{
    (void)ctx;
    if ((id >> 16) == (MODULE_PROC_BT_OPEN_V1 >> 16)) ++bt_resolutions;
    *out = (void *)count_proc;
    return MODULE_OK;
}
static unsigned external_allocs, internal_allocs, released;
static void *test_calloc(size_t n, size_t bytes, uint32_t caps)
{
    if (caps == (MODULE_HEAP_PSRAM | MODULE_HEAP_8BIT)) ++external_allocs;
    else ++internal_allocs;
    if (n != 1) return NULL;
    if (bytes == sizeof(test_inst)) return &test_inst;
    if (bytes == sizeof(test_cold)) return &test_cold;
    return NULL;
}
static void test_free(void *p)
{
    if (p == &test_inst || p == &test_cold) ++released;
}
static int32_t resolve_memory(void *ctx, uint32_t id, void **out)
{
    if (id == MODULE_PROC_HEAP_CALLOC_V1) *out = (void *)test_calloc;
    else if (id == MODULE_PROC_HEAP_FREE_V1) *out = (void *)test_free;
    else return count_proc(ctx, id, out);
    return MODULE_OK;
}
static int allocation_test(void)
{
    module_open_info_t info={.size=sizeof(info),.owner_token=1};
    void *instance=NULL;
    CHECK(module_create_v2(resolve_memory,NULL,&info,&instance)==MODULE_OK);
    CHECK(instance==&test_inst && test_inst.cold==&test_cold);
    CHECK(!internal_allocs && external_allocs==2);
    module_destroy_v1(instance);
    CHECK(released==2);
    return 0;
}

static int allow_classic;
static int lua_top(lua_State *L) { (void)L; return 2; }
static int lua_index(int index) { return index; }
static void *lua_pad(lua_State *L, int i) { (void)L; (void)i; return &test_inst; }
static int lua_number(lua_State *L, int i) { (void)L; (void)i; return 1; }
static int64_t lua_arg(lua_State *L, int i) { (void)L; return i==1 ? 5000 : allow_classic; }
static void lua_bool(lua_State *L, int value) { (void)L; (void)value; }
static void lua_int(lua_State *L, int64_t value) { (void)L; (void)value; }

static int firmware_gate_test(void)
{
    for (allow_classic=0; allow_classic<=1; ++allow_classic) {
        setup();
        test_inst.started=0; test_cold.resolve=count_proc; bt_resolutions=0;
        CHECK(resolve_host(count_proc,NULL)==MODULE_OK && bt_resolutions==0);
        s_host.lua.upvalue_index=lua_index; s_host.lua.touserdata=lua_pad;
        s_host.lua.gettop=lua_top; s_host.lua.isnumber=lua_number; s_host.lua.tointeger=lua_arg;
        s_host.lua.pushboolean=lua_bool; s_host.lua.pushinteger=lua_int;
        CHECK(l_start(NULL)==2 && test_inst.scan_ms==5000 && scans==1);
        CHECK((bt_resolutions>0)==allow_classic);
    }
    return 0;
}

static int classic_opened, pairing, psm, closed;
static uint32_t last_page_ms, last_inquiry_ms;
static unsigned page_count, classic_scans, last_peer;
static int host_without_ram_bonds;
static int32_t bt_open(uint32_t owner, const module_bt_config_t *cfg, module_bt_session_t *s)
{
    (void)owner;
    if (test_inst.session || cfg->size != sizeof(*cfg) || cfg->policy != MODULE_BT_POLICY_LOW_POWER || cfg->options != MODULE_BT_OPT_RAM_BONDS) return MODULE_ERR_BUSY;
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
{
    ++classic_scans;
    last_inquiry_ms=cfg->duration_ms;
    unsigned duration = test_inst.manual_scan ? 4000 : 3000;
    return s == 17 && cfg->size == sizeof(*cfg) && !cfg->class_mask &&
           (cfg->resolve_name || test_host.bt.gap_remote_name) &&
           cfg->duration_ms == duration ? MODULE_OK : MODULE_ERR_INVALID_ARG;
}
static int32_t bt_connect(module_bt_session_t s, const uint8_t *a, uint32_t ms)
{
    ++page_count; last_peer=a[5]; last_page_ms=ms;
    return s == 17 && ms && a[0] == 1 ? MODULE_OK : MODULE_ERR_INVALID_ARG;
}
static int32_t bt_pair(module_bt_session_t s, uint16_t h)
{ (void)s; pairing = h; return MODULE_OK; }
static unsigned name_requests;
static int32_t bt_name(module_bt_session_t s, const uint8_t *a, uint32_t ms)
{
    if (s == 17 && a[0] == 1 && a[5] == 6 && ms) ++name_requests;
    return MODULE_OK;
}
static int32_t bt_channel(module_bt_session_t s, uint16_t h, uint16_t port, uint16_t mtu)
{ (void)s; (void)h; psm = port; return mtu == 672 ? MODULE_OK : MODULE_ERR_INVALID_ARG; }
static int32_t bt_poll(module_bt_session_t s, module_bt_event_t *e)
{ (void)s; (void)e; return MODULE_ERR_NOT_FOUND; }
static int command(worker_command_t cmd, const char *address)
{
    if (prepare_command(&test_inst,cmd,address,NULL) != MODULE_OK) return 0;
    execute_worker_command(&test_inst,cmd);
    return test_cold.command_status != 3;
}
static void setup_both(void)
{
    setup();
    test_inst.session=1; test_inst.scan_ms=5000;
    test_host.bt.open=bt_open; test_host.bt.close=bt_close; test_host.bt.get_capabilities=bt_caps;
    test_host.bt.gap_scan=bt_scan; test_host.bt.gap_connect=bt_connect;
    test_host.bt.gap_pair=bt_pair; test_host.bt.l2cap_connect=bt_channel;
    test_host.bt.event_poll=bt_poll; test_host.bt.gap_disconnect=test_disconnect;
}

static void found_pad(unsigned suffix, const char *name)
{
    module_bt_event_t e={.irq=MODULE_BT_IRQ_SCAN_RESULT,.session=17,
                         .address={1,2,3,4,5,(uint8_t)suffix},.class_of_device=0x2508};
    classic_event(&test_inst,&e);
    if (!name) return;
    e.irq=MODULE_BT_IRQ_REMOTE_NAME; e.data_len=strlen(name);
    memcpy(e.data,name,e.data_len);
    classic_event(&test_inst,&e);
}

static const char xbox_name[]="Xbox Wireless Controller";
static void save_classic(device_profile_t profile, const char *name)
{
    copy_text(test_cold.preferred_address,18,"01:02:03:04:05:06",17);
    copy_text(test_cold.preferred_name,40,name,strlen(name));
    test_cold.preferred_metadata_valid=1;
    test_cold.preferred_profile=profile;
}

static void ble_finished(void)
{
    module_ble_event_t done={.irq=MODULE_BLE_IRQ_SCAN_DONE};
    clock_ms+=test_cold.scan_work.duration_ms;
    handle_event(&test_inst,&done);
}

static void finish_classic(void)
{
    module_bt_event_t done={.session=17,.irq=MODULE_BT_IRQ_SCAN_DONE};
    clock_ms+=last_inquiry_ms;
    classic_event(&test_inst,&done);
}

static int ble_to_classic(void)
{
    unsigned before=classic_scans;
    CHECK(test_inst.scan_active && !test_cold.classic.active);
    CHECK(test_cold.scan_work.duration_ms==(test_inst.manual_scan ? 3000 : 2000));
    ble_finished();
    clock_ms+=test_inst.manual_scan ? 199 : 499; driver_poll(&test_inst);
    CHECK(classic_scans==before && !test_cold.classic.active);
    ++clock_ms; driver_poll(&test_inst);
    CHECK(classic_scans==before+1 && last_inquiry_ms==(test_inst.manual_scan ? 4000 : 3000) && test_inst.scan_active && test_cold.classic.active);
    return 0;
}

static int auto_cadence_test(void)
{
    setup_both(); clock_ms=0xffffa000u; page_count=classic_scans=0;
    CHECK(start_scan(&test_inst));
    const unsigned waits[]={3000,9000,15000,24500,24500};
    for(unsigned i=0;i<5;i++){
        uint32_t start=clock_ms;
        CHECK(test_cold.scan_work.active==0);
        { int r=ble_to_classic(); if(r) return r; }
        found_pad(8,"Wireless Controller");
        finish_classic();
        CHECK(clock_ms-start==5500 && !page_count && !connects && !test_inst.scan_active);
        CHECK(test_inst.phase==PHASE_WAIT_RESCAN && test_inst.next_scan_ms-clock_ms==waits[i]);
        clock_ms+=waits[i]-1; driver_poll(&test_inst);
        CHECK(!test_inst.scan_active);
        ++clock_ms; driver_poll(&test_inst);
        CHECK(test_inst.scan_active && !test_cold.classic.active && scans==(int)i+2);
        if(i>=3) CHECK(clock_ms-start==30000);
    }
    uint32_t before=clock_ms;
    { int r=ble_to_classic(); if(r) return r; }
    clock_ms+=3100; /* Name lookup counts towards the steady start-to-start interval. */
    finish_classic();
    CHECK(test_inst.next_scan_ms-before==30000);
    return 0;
}

static int xbox_priority_test(void)
{
    const char *names[]={"Xbox Controller","Q34","Q36 for Android"};
    for(unsigned i=0;i<3;i++){
        setup_both(); clock_ms=20000; page_count=classic_scans=0;
        CHECK(start_scan(&test_inst));
        device();
        copy_text(test_cold.scan_results[0].name,40,names[i],strlen(names[i]));
        { int r=ble_to_classic(); if(r) return r; }
        CHECK(!page_count && !connects);
        found_pad(7,xbox_name);
        finish_classic();
        CHECK(connects==1 && !page_count && !test_cold.classic.active && test_inst.state.connecting);
    }
    setup_both(); clock_ms=20000; page_count=classic_scans=0;
    save_classic(DEVICE_PROFILE_CLASSIC_XBOX,xbox_name);
    CHECK(start_scan(&test_inst));
    device();
    { int r=ble_to_classic(); if(r) return r; }
    found_pad(7,xbox_name); found_pad(6,xbox_name);
    finish_classic();
    CHECK(last_peer==6 && page_count==1 && !connects);
    setup_both(); clock_ms=20000; page_count=classic_scans=0;
    save_classic(DEVICE_PROFILE_CLASSIC_PS5,"DualSense Wireless Controller");
    CHECK(start_scan(&test_inst));
    { int r=ble_to_classic(); if(r) return r; }
    found_pad(6,"DualSense Wireless Controller");
    finish_classic();
    CHECK(!page_count && test_inst.phase==PHASE_WAIT_RESCAN);
    setup_both(); clock_ms=20000; page_count=classic_scans=0;
    CHECK(start_scan(&test_inst));
    { int r=ble_to_classic(); if(r) return r; }
    found_pad(9,"DualSense Wireless Controller");
    found_pad(8,"XbOx Wireless Controller");
    finish_classic();
    CHECK(page_count==1 && last_peer==8 && test_inst.profile==DEVICE_PROFILE_CLASSIC_XBOX);
    CHECK(test_inst.state.connecting && !test_inst.state.connected && !test_cold.preferred_address[0]);
    return 0;
}

static int classic_name_recovery_test(void)
{
    module_bt_event_t failed={.session=17,.irq=MODULE_BT_IRQ_CONNECT_FAILED,.status=MODULE_ERR_IO};
    for(int i=0;i<4;i++){
        setup_both(); clock_ms=20000; page_count=classic_scans=0;
        if(i!=3) save_classic(DEVICE_PROFILE_CLASSIC_XBOX,xbox_name);
        CHECK(start_scan(&test_inst));
        { int r=ble_to_classic(); if(r) return r; }
        found_pad(6,NULL);
        found_pad(7,i==0 ? "Xbox Wireless Controller Pro" : xbox_name);
        found_pad(8,"XBOX Wireless Controller");
        CHECK(!page_count);
        if(i==2) found_pad(6,xbox_name);
        finish_classic();
        if(i==1 || i==3) {
            CHECK(page_count==0 && !test_inst.state.connecting);
        } else {
            CHECK(page_count==1 && last_peer==(i==2 ? 6 : 8) && test_inst.state.connecting);
            CHECK(text_equal(test_cold.preferred_address,"01:02:03:04:05:06"));
            classic_event(&test_inst,&failed);
            CHECK(!test_inst.state.connecting && test_inst.next_scan_ms-clock_ms==3000);
        }
    }
    setup_both(); clock_ms=20000; page_count=classic_scans=0;
    save_classic(DEVICE_PROFILE_CLASSIC_XBOX,xbox_name);
    CHECK(command(WORKER_COMMAND_RESCAN,NULL));
    CHECK(last_peer==6 && last_page_ms==5200 && page_count==1);
    classic_event(&test_inst,&failed);
    clock_ms=test_inst.next_scan_ms; driver_poll(&test_inst);
    { int r=ble_to_classic(); if(r) return r; }
    found_pad(8,xbox_name); finish_classic();
    CHECK(page_count==2 && last_peer==8);
    return 0;
}

static int auto_classic_guards_test(void)
{
    setup_both(); clock_ms=20000; page_count=classic_scans=0;
    CHECK(start_scan(&test_inst));
    ble_finished();
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    clock_ms+=500; driver_poll(&test_inst);
    CHECK(!classic_scans && test_inst.manual_scan && !test_inst.scan_active);
    setup_both(); clock_ms=20000;
    CHECK(start_scan(&test_inst));
    { int r=ble_to_classic(); if(r) return r; }
    found_pad(7,xbox_name);
    test_inst.auto_connect=0; test_inst.auto_connect_dirty=1;
    driver_poll(&test_inst);
    finish_classic();
    CHECK(!page_count && !test_cold.classic.session && test_inst.phase==PHASE_SELECT_DEVICE);
    return 0;
}

static int name_result_test(void)
{
    setup_both(); clock_ms=20000; page_count=0;
    CHECK(start_scan(&test_inst));
    CHECK(!ble_to_classic());
    found_pad(6,NULL);
    module_bt_event_t e={.session=17,.irq=MODULE_BT_IRQ_REMOTE_NAME,
        .address={1,2,3,4,5,6},.status=MODULE_ERR_NOT_FOUND};
    clock_ms+=5000;
    uint32_t failed_at=clock_ms;
    classic_event(&test_inst,&e);
    finish_classic();
    CHECK(test_cold.bt_name_done_ms==failed_at && !test_cold.bt_name_ms);
    CHECK(test_cold.bt_name_status==MODULE_ERR_NOT_FOUND && test_cold.bt_name_peer==0x0506);
    CHECK(!page_count && test_inst.phase==PHASE_WAIT_RESCAN);
    clock_ms=test_inst.next_scan_ms; driver_poll(&test_inst);
    CHECK(!ble_to_classic());
    CHECK(!test_cold.bt_name_done_ms && !test_cold.bt_name_peer);
    found_pad(7,"Wireless Controller");
    CHECK(test_cold.bt_name_status==MODULE_OK && test_cold.bt_name_done_ms==test_cold.bt_name_ms);
    CHECK(test_cold.bt_name_peer==0x0507);
    return 0;
}

static int manual_rounds_test(void)
{
    setup_both(); clock_ms=20000; page_count=classic_scans=0;
    module_ble_event_t adv={.irq=MODULE_BLE_IRQ_SCAN_RESULT,.data_len=6,.data={5,9,'X','b','o','x'}};
    copy_text(adv.address,18,"01:02:03:04:05:06",17);
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    for(int i=0;i<2;i++){
        CHECK(test_cold.scan_work.active==1 && test_cold.command_status==1);
        handle_event(&test_inst,&adv);
        { int r=ble_to_classic(); if(r) return r; }
        found_pad(6,i ? NULL : xbox_name);
        if(i==1) found_pad(8,"Wireless Controller");
        finish_classic();
        CHECK(!page_count && !connects);
        if(i==0) CHECK(test_inst.scan_active && !test_cold.classic.active);
    }
    CHECK(clock_ms==34400 && scans==2 && classic_scans==2 && test_inst.scan_result_count==3);
    CHECK(text_equal(test_cold.scan_results[1].name,xbox_name));
    CHECK(test_cold.scan_results[0].profile==DEVICE_PROFILE_XBOX &&
          test_cold.scan_results[1].profile==DEVICE_PROFILE_CLASSIC_XBOX);
    CHECK(!test_inst.scan_active && test_cold.command_status==2 && test_inst.phase==PHASE_SELECT_DEVICE);
    return 0;
}

static int cached_names_test(void)
{
    setup_both(); clock_ms=25000;
    test_host.bt.gap_remote_name=bt_name;
    name_requests=0;
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    CHECK(!ble_to_classic());
    found_pad(7,"Wireless Controller");
    finish_classic();
    CHECK(!ble_to_classic());
    found_pad(7,NULL);
    found_pad(6,NULL);
    finish_classic();
    driver_poll(&test_inst);
    CHECK(name_requests==1 && test_cold.classic.active && test_inst.scan_active);
    module_bt_event_t name={.session=17,.irq=MODULE_BT_IRQ_REMOTE_NAME,.address={1,2,3,4,5,6},.data_len=24};
    memcpy(name.data,xbox_name,24);
    classic_event(&test_inst,&name); driver_poll(&test_inst);
    CHECK(test_cold.classic.active && scans==2);
    CHECK(!test_inst.scan_active && name_requests==1 && test_cold.command_status==2);
    CHECK(test_inst.scan_result_count==2 && text_equal(test_cold.scan_results[1].name,xbox_name));
    return 0;
}

static int forgot_ble, forgot_classic;
static int32_t forget_ble_address(module_ble_session_t session, uint8_t type, const char *address)
{
    forgot_ble = session==1 && type==1 && text_equal(address,"01:02:03:04:05:06");
    return MODULE_ERR_NOT_FOUND;
}
static int32_t forget_classic_address(module_bt_session_t session, const uint8_t *address)
{
    forgot_classic = session==17 && address[0]==1 && address[5]==6;
    return MODULE_OK;
}
static int saved_transport_test(void)
{
    setup_both();
    test_host.ble.gap_forget_device=forget_ble_address;
    test_host.bt.gap_forget_device=forget_classic_address;
    copy_text(test_cold.preferred_address,18,"01:02:03:04:05:06",17);
    test_cold.preferred_metadata_valid=1; test_cold.preferred_addr_type=1;
    test_cold.preferred_profile=DEVICE_PROFILE_XBOX;
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,NULL));
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    test_inst.auto_connect_dirty=1;
    driver_poll(&test_inst);
    CHECK(!test_cold.classic.active && test_inst.scan_active && !test_inst.manual_scan);
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,NULL));
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    CHECK(command(WORKER_COMMAND_FORGET,NULL) && forgot_ble && !forgot_classic);
    CHECK(!test_cold.preferred_address[0]);
    test_inst.auto_connect=0;
    copy_text(test_cold.preferred_address,18,"01:02:03:04:05:06",17);
    test_cold.preferred_metadata_valid=1; test_cold.preferred_profile=DEVICE_PROFILE_CLASSIC_PS;
    CHECK(command(WORKER_COMMAND_FORGET,NULL) && forgot_classic);
    CHECK(!test_cold.preferred_address[0]);
    return 0;
}

static int32_t busy_close(module_ble_session_t session)
{ (void)session; return MODULE_ERR_BUSY; }

static int combined_scan_test(void)
{
    const char *address="01:02:03:04:05:06";
    module_ble_event_t adv={.irq=MODULE_BLE_IRQ_SCAN_RESULT,.data_len=6,.data={5,9,'X','b','o','x'}};
    module_ble_event_t done={.irq=MODULE_BLE_IRQ_SCAN_DONE};
    module_bt_event_t e={.irq=MODULE_BT_IRQ_SCAN_RESULT,.session=17,.address={1,2,3,4,5,6},.class_of_device=0x2508};
    copy_text(adv.address,sizeof(adv.address),address,17);
    setup_both();
    CHECK(start_scan(&test_inst) && test_cold.scan_work.duration_ms==2000);
    handle_event(&test_inst,&adv);
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL) && test_inst.manual_scan);
    CHECK(test_inst.scan_active && test_cold.command_status==1);
    handle_event(&test_inst,&done); /* Cancel completion for background discovery. */
    CHECK(!connects && scans==2 && test_cold.scan_work.duration_ms==3000);
    CHECK(test_inst.scan_active && !test_cold.classic.active && test_cold.command_status==1);
    handle_event(&test_inst,&adv);
    CHECK(!ble_to_classic());
    CHECK(!connects && test_cold.classic.active && test_inst.scan_active && test_inst.scan_result_count==1);
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    setup_both();
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    handle_event(&test_inst,&adv);
    test_host.ble.close=busy_close;
    ble_finished(); clock_ms+=200; driver_poll(&test_inst);
    CHECK(test_cold.command_status==3 && !test_inst.scan_active && test_inst.phase==PHASE_SELECT_DEVICE);
    CHECK(!test_cold.classic.active && command(WORKER_COMMAND_CONNECT,address) && connects==1);
    setup_both();
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL) && scans==1 && test_inst.scan_active);
    CHECK(test_cold.scan_work.duration_ms==3000 && !test_cold.classic.active);
    test_cold.preferred_metadata_valid=1;
    test_cold.preferred_profile=DEVICE_PROFILE_CLASSIC_XBOX;
    copy_text(test_cold.preferred_address,18,address,17);
    adv.data_len=0;
    handle_event(&test_inst,&adv);
    CHECK(test_inst.scan_result_count==0); /* Never apply a Classic identity to a BLE packet. */
    adv.data_len=6;
    test_inst.status_dirty=0;
    handle_event(&test_inst,&adv);
    CHECK(test_inst.scan_result_count==1 && test_inst.status_dirty);
    CHECK(prepare_command(&test_inst,WORKER_COMMAND_CONNECT,address,"classic")==MODULE_ERR_NOT_FOUND);
    CHECK(test_cold.command_status==1);
    CHECK(!ble_to_classic());
    CHECK(test_cold.classic.active && test_inst.scan_active && test_cold.command_status==1);
    CHECK(test_inst.scan_result_count==1 && !test_inst.session && !connects);
    classic_event(&test_inst,&e); classic_event(&test_inst,&e);
    CHECK(test_inst.scan_result_count==2 && text_equal(test_cold.scan_results[0].name,"Xbox"));
    e.irq=MODULE_BT_IRQ_REMOTE_NAME; e.data_len=19; memcpy(e.data,"DualSense Wireless",19);
    classic_event(&test_inst,&e);
    CHECK(test_inst.scan_result_count==2 && test_cold.scan_results[1].profile==DEVICE_PROFILE_CLASSIC_PS5);
    CHECK(prepare_command(&test_inst,WORKER_COMMAND_CONNECT,address,"ble")==MODULE_OK);
    CHECK(prepare_command(&test_inst,WORKER_COMMAND_CONNECT,address,"classic")==MODULE_ERR_BUSY);
    execute_worker_command(&test_inst,WORKER_COMMAND_CONNECT);
    CHECK(!test_cold.classic.active && test_inst.session==1 && connects==1 && scans==1);
    CHECK(test_inst.profile==DEVICE_PROFILE_XBOX && test_inst.state.connecting && !test_inst.scan_active);

    setup_both();
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    handle_event(&test_inst,&adv);
    CHECK(command(WORKER_COMMAND_CONNECT,address));
    handle_event(&test_inst,&done);
    CHECK(connects==1 && !test_cold.classic.active && !test_inst.scan_active);

    setup_both();
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    handle_event(&test_inst,&done);
    CHECK(!test_inst.scan_active && !test_cold.classic.active && test_cold.command_status==2);
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    handle_event(&test_inst,&adv);
    for(int round=0;round<2;round++){
        CHECK(!ble_to_classic());
        e.irq=MODULE_BT_IRQ_SCAN_RESULT; e.data_len=0; classic_event(&test_inst,&e);
        finish_classic();
    }
    CHECK(!test_inst.scan_active && test_cold.command_status==2 && test_inst.scan_result_count==2);
    CHECK(prepare_command(&test_inst,WORKER_COMMAND_CONNECT,address,"classic")==MODULE_OK);
    execute_worker_command(&test_inst,WORKER_COMMAND_CONNECT);
    CHECK(test_cold.classic.active && test_inst.state.connecting && !connects && last_page_ms==20000);
    setup_both();
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL));
    handle_event(&test_inst,&adv); handle_event(&test_inst,&done);
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL)==0);
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    CHECK(command(WORKER_COMMAND_SCAN_BOTH,NULL) && test_inst.scan_result_count==0);
    CHECK(!test_cold.classic.active && test_inst.scan_active && scans==2);
    return 0;
}

#include "switch_pro_test.inc"

int main(void)
{
    const uint8_t basic[] = {0xa1,1,128,128,255,0,0x21,0x31,1,255,0};
    const uint8_t extended[] = {0xa1,0x11,0x80,0,128,128,128,128,8,0,0,0,0};
    module_bt_event_t e = {.size=sizeof(e), .session=17, .address={1,2,3,4,5,6}};
    int allocation=allocation_test();
    if (allocation) return allocation;
    int gate=firmware_gate_test();
    if (gate) return gate;
    int ble = run_tests();
    if (ble) return ble;
    int reports=classic_reports_test();
    if (reports) return reports;
    int names=name_result_test();
    if(names) return names;
    int cache=cached_names_test();
    if(cache) return cache;
    int manual=manual_rounds_test();
    if(manual) return manual;
    int priority=xbox_priority_test();
    if(priority) return priority;
    int auto_xbox=auto_cadence_test();
    if (auto_xbox) return auto_xbox;
    int guards=auto_classic_guards_test();
    if (guards) return guards;
    int recovery=classic_name_recovery_test();
    if (recovery) return recovery;
    int saved=saved_transport_test();
    if (saved) return saved;
    int combined=combined_scan_test();
    if (combined) return combined;
    int pro=switch_pro_test();
    if (pro) return pro;
    classic_opened=pairing=psm=closed=0; last_page_ms=0; name_requests=0;
    setup(); test_inst.session=1; test_inst.scan_active=1;
    CHECK(!command(WORKER_COMMAND_SCAN_CLASSIC, 0) && test_inst.session==1);
    test_host.bt.open=bt_open; test_host.bt.close=bt_close; test_host.bt.get_capabilities=bt_caps;
    test_host.bt.gap_scan=bt_scan; test_host.bt.gap_connect=bt_connect;
    test_host.bt.gap_pair=bt_pair; test_host.bt.l2cap_connect=bt_channel;
    test_host.bt.event_poll=bt_poll; test_host.bt.gap_disconnect=test_disconnect;
    test_host.bt.gap_remote_name=bt_name;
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
    CHECK(name_requests==0);
    CHECK(test_inst.state.buttons==(BTN_A|BTN_UP|BTN_RIGHT|BTN_LB|BTN_VIEW|BTN_MENU|BTN_HOME));
    CHECK(test_inst.state.lt==65535 && test_inst.state.ry==32767 && test_inst.state.rx==32767);
    CHECK(test_cold.command_status==2);
    CHECK(worker_wait_ms(&test_inst)==20);
    test_inst.status_dirty=0;
    zero_bytes(e.data,79); e.data_len=79; e.data[0]=0xa1; e.data[1]=0x31; e.data[10]=8;
    classic_event(&test_inst,&e);
    CHECK(test_inst.profile==DEVICE_PROFILE_CLASSIC_PS5 && test_inst.status_dirty);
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
    copy_text(test_inst.state.name,sizeof(test_inst.state.name),"BT HID",6);
    classic_event(&test_inst,&e);
    CHECK(test_inst.profile==DEVICE_PROFILE_CLASSIC_XBOX);
    CHECK(name_requests==1 && test_inst.state.connected);
    classic_event(&test_inst,&e);
    CHECK(name_requests==1);
    module_bt_event_t name={.session=17,.conn_handle=7,.irq=MODULE_BT_IRQ_REMOTE_NAME,
                            .address={1,2,3,4,5,7},.data_len=24};
    memcpy(name.data,"Xbox Wireless Controller",24);
    classic_event(&test_inst,&name);
    CHECK(text_equal(test_inst.state.name,"BT HID"));
    name.address[5]=6; name.status=MODULE_ERR_IO;
    classic_event(&test_inst,&name);
    CHECK(test_inst.state.connected && text_equal(test_inst.state.name,"BT HID"));
    name.status=MODULE_OK; test_inst.status_dirty=0;
    classic_event(&test_inst,&name);
    CHECK(test_inst.status_dirty && text_equal(test_inst.state.name,"Xbox Wireless Controller"));
    CHECK(text_equal(test_cold.scan_results[0].name,test_inst.state.name));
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
    /* BLE runs during Wi-Fi startup. No background Classic in the first 10 s. */
    setup_both();
    save_classic(DEVICE_PROFILE_CLASSIC_XBOX,xbox_name);
    test_inst.started=0; test_inst.session=0;
    clock_ms=300; page_count=classic_scans=0;
    CHECK(driver_start(&test_inst)==MODULE_OK);
    ble_finished();
    CHECK(test_inst.phase==PHASE_WAIT_RESCAN && !page_count && !classic_scans);
    clock_ms=10000; driver_poll(&test_inst);
    CHECK(!ble_to_classic());
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    host_without_ram_bonds=1;
    int close_count=closed;
    CHECK(classic_open(&test_inst)==MODULE_ERR_UNSUPPORTED);
    CHECK(!test_cold.classic.session && closed==close_count+1);
    return 0;
}

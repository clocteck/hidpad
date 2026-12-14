/* Real discovery, pairing, channels and driver poll. Only the radio is mocked. */
static uint8_t pro_tx[50];
static unsigned pro_tx_count, pro_tx_len, pro_busy;
static int32_t pro_send(module_bt_session_t s, uint16_t cid, const void *data, size_t len)
{
    if (s != 17 || cid != 0x41 || !test_inst.state.encrypted || len > sizeof(pro_tx))
        return MODULE_ERR_INVALID_ARG;
    if (pro_busy) { --pro_busy; return MODULE_ERR_BUSY; }
    ++pro_tx_count;
    pro_tx_len = len;
    memcpy(pro_tx,data,len);
    return MODULE_OK;
}

static int open_pro_channels(const char *name)
{
    module_bt_event_t e={.session=17,.conn_handle=7};
    setup_both();
    test_host.bt.l2cap_send=pro_send;
    test_host.bt.gap_remote_name=bt_name;
    pro_tx_count=name_requests=0;
    CHECK(command(WORKER_COMMAND_SCAN_CLASSIC,NULL));
    found_pad(6,name);
    finish_classic();
    CHECK(command(WORKER_COMMAND_CONNECT,"01:02:03:04:05:06"));
    e.irq=MODULE_BT_IRQ_CONNECTED; classic_event(&test_inst,&e);
    e.irq=MODULE_BT_IRQ_PAIR_DONE; e.flags=3; classic_event(&test_inst,&e);
    e.irq=MODULE_BT_IRQ_L2CAP_OPEN; e.psm=0x11; e.cid=0x40; classic_event(&test_inst,&e);
    CHECK(!pro_tx_count);
    e.psm=0x13; e.cid=0x41; classic_event(&test_inst,&e);
    CHECK(test_inst.phase==PHASE_CLASSIC_INPUT);
    return 0;
}

static int switch_pro_test(void)
{
    device_profile_t profile;
    module_bt_event_t e={.session=17,.conn_handle=7,.irq=MODULE_BT_IRQ_L2CAP_DATA,.cid=0x41};
    CHECK(text_equal(profile_text(classic_profile("Pro Controller")),"classic-switch"));
    CHECK(parse_profile_text("classic-switch",&profile) && is_classic_profile(profile));
    CHECK(classic_profile("Other Pro Controller")==DEVICE_PROFILE_CLASSIC_HID);
    CHECK(!open_pro_channels("Pro Controller"));
    CHECK(!pro_tx_count);
    clock_ms+=2500; classic_poll(&test_inst);
    CHECK(pro_tx_count==1 && pro_tx_len==12 && pro_tx[0]==0xa2 && pro_tx[1]==1);
    CHECK(!pro_tx[2] && pro_tx[11]==2 && pro_tx[4]==1 && pro_tx[9]==0x40);
    e.data[0]=0xa1; e.data[1]=0x21; e.data[14]=0x82; e.data[15]=2;
    e.data_len=15; classic_event(&test_inst,&e);
    e.data_len=50; e.cid=0x40; classic_event(&test_inst,&e);
    e.cid=0x41; e.data[15]=3; classic_event(&test_inst,&e);
    CHECK(pro_tx_count==1 && !test_inst.state.connected);
    e.data[15]=2; classic_event(&test_inst,&e); classic_poll(&test_inst);
    CHECK(pro_tx_count==2 && pro_tx_len==13 && pro_tx[2]==1 && pro_tx[11]==3 && pro_tx[12]==0x30);
    e.data[14]=0x80; e.data[15]=3; classic_event(&test_inst,&e); classic_poll(&test_inst);
    CHECK(pro_tx_count==3 && pro_tx[2]==2 && pro_tx[11]==0x30 && pro_tx[12]==1);
    CHECK(test_cold.classic.pro.mode_ack==0x30 && test_cold.classic.pro.last_reply==3);
    CHECK(!test_inst.state.connected && !test_inst.input_notify_count && test_cold.command_status==1);

    /* Full Pro report with asymmetrical sticks and one of each pair of buttons. */
    const uint8_t full[]={0xa1,0x30,0x22,0x80,0x45,0x1a,0x86,0x00,0xf0,0xff,0,8,0x80,0};
    memcpy(e.data,full,sizeof(full)); e.data_len=sizeof(full)-1; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    e.data_len=50; classic_event(&test_inst,&e);
    CHECK(test_inst.state.connected && test_inst.state.report_id==0x30 && test_inst.input_notify_count==1);
    CHECK(test_inst.state.buttons==(BTN_A|BTN_X|BTN_RB|BTN_MENU|BTN_LS|BTN_HOME|BTN_UP|BTN_RIGHT));
    CHECK(test_inst.state.lx==-32768 && test_inst.state.ly==32767 && !test_inst.state.rx && !test_inst.state.ry);
    CHECK(test_inst.state.lt==65535 && !test_inst.state.rt);
    e.data[4]=0x8a; e.data[5]=0x25; e.data[6]=0x49;
    e.data[7]=0x23; e.data[8]=0x61; e.data[9]=0x45;
    classic_event(&test_inst,&e);
    CHECK(test_inst.state.buttons==(BTN_B|BTN_Y|BTN_LB|BTN_VIEW|BTN_RS|BTN_SHARE|BTN_DOWN|BTN_LEFT));
    CHECK(!test_inst.state.lt && test_inst.state.rt==65535);
    CHECK(test_inst.state.lx==(0x123-2048)*16 && test_inst.state.ly==(0x456-2048)*16);
    clock_ms+=11000; classic_poll(&test_inst);
    CHECK(test_inst.state.connected && pro_tx_count==3);
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL) && !test_inst.state.buttons);

    /* Busy output, no ACK, then a simple report. Don't keep changing modes. */
    pro_busy=1;
    CHECK(!open_pro_channels("Pro Controller") && !pro_tx_count);
    clock_ms+=2500; classic_poll(&test_inst);
    CHECK(!pro_tx_count);
    clock_ms+=100; classic_poll(&test_inst);
    CHECK(pro_tx_count==1 && !pro_tx[2]);
    clock_ms+=500; classic_poll(&test_inst);
    CHECK(pro_tx_count==2 && pro_tx[11]==3 && pro_tx[12]==0x30);
    const uint8_t simple[]={0xa1,0x3f,0x95,0x29,5,0,0x80,0,0,0xff,0xff,0,0x80};
    memcpy(e.data,simple,sizeof(simple)); e.data_len=sizeof(simple)-1; classic_event(&test_inst,&e);
    e.data_len=sizeof(simple); e.data[4]=9; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    e.data[4]=5; classic_event(&test_inst,&e); classic_poll(&test_inst);
    CHECK(test_inst.state.connected && test_inst.state.report_id==0x3f && test_inst.input_notify_count==1);
    CHECK(test_inst.state.buttons==(BTN_A|BTN_X|BTN_LB|BTN_VIEW|BTN_RS|BTN_SHARE|BTN_DOWN|BTN_LEFT));
    CHECK(!test_inst.state.lt && test_inst.state.rt==65535);
    CHECK(!test_inst.state.lx && test_inst.state.ly==32767 && test_inst.state.rx==32767 && !test_inst.state.ry);
    e.data[2]=0; e.data[3]=0; e.data[4]=8; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.buttons && !test_inst.state.rt);
    clock_ms+=11000; classic_poll(&test_inst);
    CHECK(test_inst.state.connected && pro_tx_count==3 && pro_tx[11]==0x30);

    /* A controller already sending short reports needs no mode change. */
    CHECK(!open_pro_channels("Pro Controller"));
    clock_ms+=200; classic_poll(&test_inst);
    memcpy(e.data,simple,sizeof(simple)); e.data_len=sizeof(simple);
    classic_event(&test_inst,&e);
    clock_ms+=12000; classic_poll(&test_inst);
    CHECK(!pro_tx_count && test_inst.state.connected && test_inst.state.report_id==0x3f);
    CHECK(!switch_pro_set_mode(&test_inst,0x31));
    CHECK(switch_pro_set_mode(&test_inst,0x30)); classic_poll(&test_inst);
    CHECK(pro_tx_count==1 && pro_tx[11]==3 && pro_tx[12]==0x30);
    CHECK(switch_pro_set_mode(&test_inst,0x3f)); classic_poll(&test_inst);
    CHECK(pro_tx_count==2 && pro_tx[11]==3 && pro_tx[12]==0x3f);
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    CHECK(!switch_pro_set_mode(&test_inst,0x30));

    /* An unacknowledged setup must stop immediately on a link loss. */
    CHECK(!open_pro_channels("Pro Controller"));
    clock_ms+=2500; classic_poll(&test_inst);
    CHECK(pro_tx_count==1);
    e.irq=MODULE_BT_IRQ_DISCONNECTED; e.data_len=0; classic_event(&test_inst,&e);
    clock_ms+=4000; classic_poll(&test_inst);
    CHECK(!test_cold.classic.session && pro_tx_count==1);

    /* Missing name at selection: never probe another device with Switch output. */
    CHECK(!open_pro_channels(NULL) && !pro_tx_count && name_requests==1);
    e.irq=MODULE_BT_IRQ_REMOTE_NAME; e.data_len=14; memcpy(e.data,"Pro Controller",14);
    const uint8_t other[]={1,2,3,4,5,7};
    memcpy(e.address,other,sizeof(other)); classic_event(&test_inst,&e);
    CHECK(!pro_tx_count);
    e.address[5]=6; classic_event(&test_inst,&e);
    clock_ms+=2500; classic_poll(&test_inst);
    CHECK(pro_tx_count==1 && test_inst.profile==profile);
    for (int i=0; i<110; ++i) { clock_ms+=100; classic_poll(&test_inst); }
    CHECK(!test_cold.classic.session && !test_inst.state.connected && test_cold.command_status==3);
    CHECK(pro_tx_count==5 && pro_tx[11]==3 && pro_tx[12]==0x3f);
    /* A NACK is diagnostic only. A delayed matching live packet can still
     * open the session without unlocking other controller formats. */
    CHECK(!open_pro_channels("Pro Controller"));
    clock_ms+=2500; classic_poll(&test_inst);
    clock_ms+=500; classic_poll(&test_inst);
    e.irq=MODULE_BT_IRQ_L2CAP_DATA; e.data_len=16;
    e.data[0]=0xa1; e.data[1]=0x21; e.data[14]=0; e.data[15]=3;
    classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected && !test_cold.classic.pro.mode_ack && !test_inst.input_notify_count);
    e.data[1]=1; e.data_len=11; e.data[6]=8; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected);
    memcpy(e.data,full,sizeof(full)); e.data_len=sizeof(full); classic_event(&test_inst,&e);
    CHECK(test_inst.state.connected && test_inst.state.report_id==0x30);
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    /* If full mode is acknowledged but silent, poll subcommand 00.
     * Two replies with different timers alone do not indicate live controls. */
    CHECK(!open_pro_channels("Pro Controller"));
    clock_ms+=2500; classic_poll(&test_inst);
    clock_ms+=500; classic_poll(&test_inst);
    e.irq=MODULE_BT_IRQ_L2CAP_DATA; e.data_len=50;
    memcpy(e.data,full,sizeof(full)); e.data[1]=0x21; e.data[14]=0x80; e.data[15]=3;
    classic_event(&test_inst,&e); classic_poll(&test_inst);
    CHECK(pro_tx[11]==0x30);
    e.data[15]=0x30; classic_event(&test_inst,&e); classic_poll(&test_inst);
    CHECK(pro_tx[11]==0x40);
    e.data[15]=0x40; classic_event(&test_inst,&e); classic_poll(&test_inst);
    CHECK(pro_tx[11]==0x48);
    clock_ms+=500; classic_poll(&test_inst);
    CHECK(!pro_tx[11] && pro_tx_len==12);
    e.data[15]=0; classic_event(&test_inst,&e);
    clock_ms+=80; classic_poll(&test_inst);
    e.data[2]++; classic_event(&test_inst,&e);
    CHECK(!test_inst.state.connected && !test_inst.input_notify_count);
    clock_ms+=80; classic_poll(&test_inst);
    e.data[4]^=4; classic_event(&test_inst,&e);
    CHECK(test_inst.state.connected && test_inst.state.report_id==0x21 && test_inst.input_notify_count==1);
    clock_ms+=80; classic_poll(&test_inst);
    e.data[4]^=4; classic_event(&test_inst,&e);
    CHECK(test_inst.state.buttons & BTN_A);
    memcpy(e.data,full,sizeof(full)); classic_event(&test_inst,&e);
    unsigned sent=pro_tx_count;
    clock_ms+=2500; classic_poll(&test_inst);
    CHECK(test_inst.state.connected && pro_tx_count==sent && test_inst.state.report_id==0x30);
    CHECK(command(WORKER_COMMAND_DISCONNECT,NULL));
    /* A previously confirmed query stream that stops must release keys. */
    CHECK(!open_pro_channels("Pro Controller"));
    test_cold.classic.pro.step=PRO_QUERY;
    test_cold.classic.pro.query_start=test_cold.classic.pro.next_ms=clock_ms;
    e.data[1]=0x21; e.data[14]=0x80; e.data[15]=0;
    classic_poll(&test_inst); classic_event(&test_inst,&e);
    clock_ms+=60; classic_poll(&test_inst);
    e.data[4]^=8; classic_event(&test_inst,&e);
    CHECK(test_inst.state.connected && test_inst.state.buttons);
    clock_ms+=1500; classic_poll(&test_inst);
    CHECK(!test_inst.state.connected && !test_inst.state.buttons && !test_cold.classic.session);
    CHECK(!open_pro_channels("Xbox Wireless Controller") && !pro_tx_count);
    clock_ms+=3500; classic_poll(&test_inst);
    CHECK(!pro_tx_count);
    return 0;
}

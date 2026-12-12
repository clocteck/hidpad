/* HIDP packets include the 0xa1 transaction byte and report ID. */
static int classic_reports_test(void)
{
    const uint8_t basic[] = {0xa1,1,128,0,255,128,0x15,0x92,0xfe,1,255};
    uint8_t ds5[79] = {0xa1,0x31,0x71,0,255,128,0,255,2,0xac,0x61,0x61,0x07};
    const uint8_t xbox[] = {0xa1,1,0,128,255,127,255,255,0,0,0,0,255,3,8,0x91,0x48,1};
    uint8_t guide[] = {0xa1,2,1};
    hidpad_decoded_report_t *out = &test_inst.decoded_work;

    setup();
    test_inst.phase = PHASE_CLASSIC_INPUT;
    test_inst.profile = DEVICE_PROFILE_CLASSIC_HID;
    CHECK(!decode_classic_input(&test_inst,ds5,sizeof(ds5)-1));
    CHECK(decode_classic_input(&test_inst,basic,sizeof(basic)));
    CHECK(test_inst.profile == DEVICE_PROFILE_CLASSIC_PS);
    CHECK(out->buttons == (BTN_X|BTN_DOWN|BTN_LEFT|BTN_RB|BTN_VIEW|BTN_RS|BTN_SHARE));
    CHECK(out->lt == 257 && out->rt == 65535 && out->raw_buttons == 0x029215);
    test_inst.phase = PHASE_READY;
    CHECK(decode_classic_input(&test_inst,ds5,sizeof(ds5)));
    CHECK(test_inst.profile == DEVICE_PROFILE_CLASSIC_PS5 && out->report_id == 0x31);
    CHECK(out->buttons == (BTN_A|BTN_B|BTN_UP|BTN_RIGHT|BTN_LB|BTN_MENU|BTN_LS|BTN_HOME|BTN_SHARE));
    CHECK(out->lx == -32768 && out->ly == -32767 && out->rx == 0 && out->ry == 32767);
    CHECK(out->lt == 65535 && out->rt == 514 && out->raw_buttons == 0x036161);
    CHECK(!decode_classic_input(&test_inst,xbox,sizeof(xbox)));
    ds5[10] = 0x6a;
    CHECK(!decode_classic_input(&test_inst,ds5,sizeof(ds5)));
    CHECK(decode_classic_input(&test_inst,basic,sizeof(basic)));
    memcpy(ds5,basic,sizeof(basic)); /* Some hosts pad the short report. */
    CHECK(decode_classic_input(&test_inst,ds5,sizeof(ds5)) && out->lt == 257);
    CHECK(test_inst.profile == DEVICE_PROFILE_CLASSIC_PS5);

    /* Xbox 4.8 puts AC Back (View) in the trailing consumer bit. Guide
     * reports must preserve both the axes and the rest of the gamepad. */
    test_inst.phase = PHASE_CLASSIC_INPUT;
    test_inst.profile = DEVICE_PROFILE_CLASSIC_HID;
    CHECK(decode_classic_input(&test_inst,xbox,sizeof(xbox)));
    CHECK(out->buttons == (BTN_UP|BTN_LEFT|BTN_A|BTN_Y|BTN_RB|BTN_MENU|BTN_RS|BTN_VIEW));
    CHECK(out->raw_buttons == 0x014891);
    apply_decoded(&test_inst,NULL,out);
    test_inst.phase = PHASE_READY;
    CHECK(decode_classic_input(&test_inst,guide,sizeof(guide)));
    apply_decoded(&test_inst,NULL,out);
    CHECK(test_inst.state.rt == 65535 && test_inst.state.rx == 32767);
    CHECK(decode_classic_input(&test_inst,xbox,sizeof(xbox)));
    apply_decoded(&test_inst,NULL,out);
    CHECK(test_inst.state.buttons == (out->buttons|BTN_HOME));
    guide[2] = 0;
    CHECK(decode_classic_input(&test_inst,guide,sizeof(guide)));
    apply_decoded(&test_inst,NULL,out);
    CHECK(!(test_inst.state.buttons & BTN_HOME) && (test_inst.state.buttons & BTN_VIEW));
    return 0;
}

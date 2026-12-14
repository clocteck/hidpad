"""Focused service tests with a Lua 5.4 runtime (pip install lupa)."""
import json
from pathlib import Path
from lupa import LuaRuntime

runtime = LuaRuntime(unpack_returned_tuples=True)
files = {}
def lua_value(value):
    return runtime.table_from({k: lua_value(v) for k, v in value.items()}) if isinstance(value, dict) else value
def python_value(value):
    return {k: python_value(v) for k, v in value.items()} if hasattr(value, "items") else value
def write(path, raw):
    files[path] = raw
    return True
runtime.globals().json = runtime.table_from({
    "decode": lambda raw: lua_value(json.loads(raw)),
    "encode": lambda value: json.dumps(python_value(value)),
})
runtime.globals().file = runtime.table_from({"getcontents": files.get, "putcontents": write})
source = (Path(__file__).parents[2] / "package/main.lua").read_text(encoding="utf-8")
assert not isinstance(runtime.eval("load")(source), tuple)
api = runtime.execute(source[:source.rindex("\nload_config()\n")] + """
return {state=state_snapshot, input=input_snapshot, command=handle_command,
 load=load_config, start=start_driver, language=read_language, poll=poll_driver, setup=function(driver) S.driver=driver end,
 error=function(value) S.last_error=value end}
""")
driver = runtime.execute("""
return {set_preferred=function() return true end,
 start=function(ms,enabled) duration=ms; allow_classic=enabled; return true,1 end,
 set_auto_connect=function(value) policy=value; return true end,
 scan=function(mode) scan_mode=mode; return true,16 end,
 connect=function(addr,mode) target=addr; transport=mode; return true,17 end, forget=function() return true,18 end,
 poll=function(target)
   for key,value in pairs(next_state) do target[key]=value end
   return target,true
 end}
""")
api.setup(driver)
for version, enabled in [(None, 0), ("unknown", 0), ("1.219", 0), ("1.22", 0),
                         ("1.220", 1), ("1.221", 1), ("2.000", 1)]:
    runtime.globals().fw = version
    runtime.execute("sys = fw and {version=function() return fw end} or nil")
    api.start()
    assert runtime.globals().allow_classic == enabled, version
    assert runtime.globals().duration == 3000
assert api.command("scan_devices", lua_value({"transport": "both"})) == (True, 16)
assert runtime.globals().scan_mode is None
assert api.state().config.auto_connect is True
# Stale configuration must not override the fixed Classic interval.
files["/sd/apps/hidpad/config.json"] = json.dumps({"classic_interval_ms":15, "deadzone":9})
api.load()
assert api.state().config.classic_interval_ms == 20
assert api.state().config.deadzone == 9
for value in (15, 16, 20):
    result, err = api.command("set_config",lua_value({"classic_interval_ms":value,"auto_connect":False}))
    assert not result and "fixed" in err
assert api.state().config.auto_connect is True
assert api.state().config.classic_interval_ms == 20
assert api.command("set_config", lua_value({"auto_connect": False}))[0]
assert runtime.globals().policy == 0
assert json.loads(files["/sd/apps/hidpad/config.json"])["auto_connect"] is False

files["/sd/apps/settings.json"] = '{"language":"en-US"}'
assert api.language() == "en"
files["/sd/settings.json"] = '{"locale":"zh_Hant"}'
assert api.language() == "zh-TW"
files["/sd/settings.json"] = "invalid"
assert api.language() == "en"

# A Classic request must never silently turn into a BLE scan on an older module.
assert not api.command("scan_devices", lua_value({"transport": "classic"}))[0]
runtime.globals().next_state = lua_value({"classic_supported": True, "transport": "ble"})
api.poll()
assert api.command("scan_devices", lua_value({"transport": "classic"})) == (True, 16)
assert runtime.globals().scan_mode == "classic"
assert api.command("scan_devices", lua_value({"transport": "both"})) == (True, 16)
assert runtime.globals().scan_mode == "both"
assert api.command("scan_devices", "") == (True, 16)
assert runtime.globals().scan_mode is None

# Connect accepted is not yet a successful connection and must not save a target.
accepted, token = api.command("connect_device", lua_value({"address": "01:02:03:04:05:06", "transport": "ble"}))
assert runtime.globals().target == "01:02:03:04:05:06" and runtime.globals().transport == "ble"
assert accepted and token == 17
assert api.state().config.preferred_address == ""
api.error("old connection error")
runtime.globals().next_state = lua_value({"connected": True, "ready": True, "started": True,
    "phase": "ready", "last_error": "", "address": "01:02:03:04:05:06", "name": "Xbox",
    "profile": "xbox", "command_id": 17, "command_kind": "connect", "command_status": "succeeded"})
api.poll()
assert api.state().last_error is None  # Same-table poll must clear the previous error.
assert api.state().config.preferred_address == "01:02:03:04:05:06"
assert api.input().last_report_hex is None

# An accepted or failed forget must leave the saved device intact.
assert api.command("forget", "")[0]
assert api.state().config.preferred_address != ""
runtime.globals().next_state = lua_value({"command_id": 18, "command_kind": "forget",
    "command_status": "failed", "command_error": "forget failed", "last_error": "forget failed"})
api.poll()
assert api.state().config.preferred_address != ""
assert api.state().last_error == "forget failed"
runtime.globals().next_state = lua_value({"connected": False, "ready": False, "phase": "select_device",
    "command_id": 19, "command_kind": "forget", "command_status": "succeeded", "last_error": ""})
api.poll()
assert api.state().config.preferred_address == ""

# Name-based reconnection saves a changed address only after real input is ready.
for phase, addr in [("ready", "01:02:03:04:1A:57"), ("scanning", ""), ("connecting","01:02:03:04:1A:58"),
                    ("waiting_input","01:02:03:04:1A:58"), ("ready","01:02:03:04:1A:58")]:
    runtime.globals().next_state = lua_value({"phase": phase, "name": "Xbox Wireless Controller",
        "profile": "classic-xbox", "transport": "classic", "address": addr, "ready": phase == "ready",
        "command_id": 20, "command_kind": "rescan", "command_status": "succeeded" if phase == "ready" else "pending"})
    api.poll()
    expected = addr if phase == "ready" else "01:02:03:04:1A:57"
    assert json.loads(files["/sd/apps/hidpad/config.json"])["preferred_address"] == expected

# A late remote-name response updates the same connected peer, even if the
# command already finished before the display name was available.
for name in ("BT HID", "Xbox Wireless Controller"):
    runtime.globals().next_state = lua_value({"phase": "ready", "ready": True, "connected": True,
        "address": "01:02:03:04:1A:59", "name": name, "profile": "classic-xbox", "transport": "classic",
        "command_id": 21, "command_kind": "connect", "command_status": "succeeded"})
    api.poll()
    saved = json.loads(files["/sd/apps/hidpad/config.json"])
    assert saved["preferred_address"] == "01:02:03:04:1A:59" and saved["preferred_name"] == name

# Correct the order of simple Switch face bits for one gamepad only,
# preserving the user's regular mapping, directions and all other pads.
pad_address = "01:02:03:04:1A:59"
assert api.command("set_config", lua_value({"switch_simple_order": {pad_address:"YXBA"}}))[0]
api.load()
for address, profile, report, raw, expected in [
    (pad_address,"classic-switch",63,128,16),
    (pad_address,"classic-switch",63,64,32),
    (pad_address,"classic-switch",63,32,64),
    (pad_address,"classic-switch",63,16,128),
    (pad_address,"classic-switch",63,0x8a1,0x851),
    (pad_address,"classic-switch",48,128,128),
    (pad_address,"classic-xbox",1,128,128),
    ("01:02:03:04:1A:58","classic-switch",63,128,128)]:
    runtime.globals().next_state = lua_value({"ready":True,"connected":True,"profile":profile,
        "transport":"classic","address":address,"report_id":report,"buttons":raw})
    api.poll()
    assert api.input().buttons == expected, (profile, report, raw, api.input().buttons)

runtime.execute("mode_changes=0")
driver.set_switch_mode = runtime.eval("function(value) mode_changes=mode_changes+1; desired_mode=value; return true end")
assert api.command("set_config",lua_value({"switch_report_modes":{pad_address:48}}))[0]
assert runtime.globals().mode_changes == 0
runtime.globals().next_state = lua_value({"connected":True, "ready":True, "address":pad_address,
                                         "profile":"classic-switch","report_id":63})
api.poll()
api.poll()
assert runtime.globals().mode_changes == 1 and runtime.globals().desired_mode == 48
assert api.command("set_config",lua_value({"switch_report_modes":{pad_address:63}}))[0]
assert runtime.globals().mode_changes == 2 and runtime.globals().desired_mode == 63

# First complete sequence recorded in full mode on a GameSir controller.
assert api.command("set_config", lua_value({"switch_full_order":{pad_address:"BAYX"},
                                          "switch_report_modes":{pad_address:48}}))[0]
api.load()
for raw, expected in [(32,16), (16,32), (128,64), (64,128), (1,1), (2,2), (4,4), (8,8), (0,0)]:
    runtime.globals().next_state = lua_value({"connected":True, "ready":True,"address":pad_address,
        "profile":"classic-switch","report_id":48,"buttons":raw,"lt":65535,"rt":65535})
    api.poll()
    assert api.input().buttons == expected and api.state().output.buttons == expected
    assert api.state().output.lt == 65535 and api.state().output.rt == 65535

# SD write failure does not silently commit the policy.
runtime.globals().file.putcontents = lambda path, raw: False
assert api.command("set_config",lua_value({"classic_interval_ms":15}))[0] is False
assert api.state().config.classic_interval_ms == 20
assert api.command("set_config", lua_value({"auto_connect": True}))[0] is False
assert api.state().config.auto_connect is False and runtime.globals().policy == 0
print("Lua service: command completion, stale error, language and persistence checks passed")

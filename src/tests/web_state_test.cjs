// Test the actual page's command/error logic without a browser or a device.
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict'),path=require('node:path');
class Element {
 constructor(tag=''){this.tagName=tag.toUpperCase();this.value='';this.children=[];this.style={};this.dataset={};this.classList={toggle(){},add(){},remove(){}};}
 get textContent(){return (this.text||'')+this.children.map(c=>c.textContent).join('');}
 set textContent(text){this.text=text;this.children=[];}
 querySelector(){return this.child||(this.child=new Element());}
 append(...children){for(const c of children){c.parent=this;this.children.push(c);}}
 remove(){this.parent.children=this.parent.children.filter(c=>c!==this);}
}
const html=fs.readFileSync(path.join(__dirname,'../../package/main.html'),'utf8');
const elements=new Map([...html.matchAll(/<(\w+)[^>]*\bid="([^"]+)"/g)].map(([,tag,id])=>[id,new Element(tag)]));
const el=id=>{if(id.startsWith('key-')&&!elements.has(id))elements.set(id,new Element());return elements.get(id);};
const script=html.match(/<script>([\s\S]*?)<\/script>/)[1];
new vm.Script(script);
const state={ok:true,classic_supported:true,transport:'ble',language:'en',enabled:true,auto_connect_supported:true,started:true,ready:true,connected:true,
 phase:'ready',config:{auto_connect:true},raw:{},output:{buttons:0},last_error:'',command_id:0,command_status:'none'};
let response,input,devices=[],posted,nextDelay;
const context=vm.createContext({document:{getElementById:el,createElement:tag=>new Element(tag),addEventListener(){},querySelectorAll:()=>[],documentElement:{},title:''},
 location:{pathname:'/hidpad/'},localStorage:{getItem:()=>null,setItem(){}},
 fetch:async(url,options)=>{
  if(options.body)posted=JSON.parse(options.body);
  const data=url.endsWith('/devices')?{ok:true,devices}:url.endsWith('/input')?input:response;
  return {ok:true,json:async()=>data};
 },setTimeout:(_,ms)=>{nextDelay=ms;return 1;},clearTimeout(){},console});
vm.runInContext(script.slice(0,script.indexOf('buildControls();translate('))+`
 globalThis.test={paintState,paintInput,command,refresh,busy:()=>busy,pending:()=>pendingCommand};`,context);
const test=context.test;
(async()=>{
 test.paintState({...state,ready:false,connected:false,phase:'error',last_error:'Pairing failed'});
 assert.equal(el('message').hidden,false);
 test.paintInput(state);
 assert.equal(el('message').hidden,true,'successful reconnection clears old error');
 assert.equal(el('scanDevices').disabled,true,'disconnect before scanning on a different transport');
 response={ok:true,command_id:42,state:{...state,command_id:42,command_kind:'disconnect',command_status:'pending'}};
 await test.command('disconnect');
 assert.equal(test.busy(),true);assert.equal(test.pending(),42);
 assert.equal(el('message').textContent,'Working…','queue acceptance must not show success');
 test.paintInput({...state,ready:false,connected:false,command_id:42,command_status:'failed',command_error:'disconnect failed',last_error:'disconnect failed'});
 assert.equal(test.busy(),false);assert.match(el('message').textContent,/disconnect failed/);
 test.paintInput({...state,command_id:42,command_status:'failed',command_error:'disconnect failed'});
 assert.equal(el('message').hidden,true,'historic failed command does not reappear after recovery');
 console.log('Web: async completion and recovered-error checks passed');

 const idle={...state,connected:false,ready:false,phase:'select_device'};
 test.paintState({...state,transport:'classic',classic_supported:true,config:{classic_interval_ms:15}});
 assert.match(html,/<span[^>]*id="classicInterval"[^>]*>20 ms<\/span>/);
 assert.doesNotMatch(html,/<select[^>]*id="classicInterval"|classic_interval_ms/);
 assert.equal(el('classicIntervalRow').hidden,false);
 test.paintState(idle);
 assert.equal(el('classicIntervalRow').hidden,true);
 const scan={...idle,manual_scan:true,scanning:true,phase:'scanning',command_id:43,command_kind:'scan',command_status:'pending'};
 const address='01:23:45:67:ab:cd';
 test.paintState({...idle,scanning:true,manual_scan:false,phase:'scanning'});
 assert.equal(el('scanDevices').disabled,false,'manual scan takes priority over background discovery');
 response={ok:true,command_id:43,state:scan};
 await el('scanDevices').onclick();
 assert.deepEqual(posted,{topic:'scan_devices',payload:{transport:'both'}});
 assert.ok(nextDelay>=300&&nextDelay<=500,'the first scan poll should not wait for the idle interval');
 assert.equal(el('disconnect').disabled,false,'allow stopping a manual scan during BLE discovery');
 assert.match(el('disconnect').textContent,/Stop scan/);
 assert.match(html,/BLE 3 秒.{0,10}经典蓝牙 4 秒.{0,12}2 轮/);
 assert.equal(el('connectDevice').disabled,true,'nothing to connect before discovery');
 const list=el('deviceList');
 const ble={address,transport:'ble',name:'Xbox Controller',rssi:-56,profile:'xbox'};
 const classic={address,transport:'classic',name:'',rssi:-128,profile:'classic-ps'};
 input=scan;devices=[ble];
 await test.refresh();
 assert.equal(list.children.length,1);
 const first=list.children[0];
 assert.match(first.textContent,/Xbox Controller/);
 assert.match(first.textContent,/BLE/);
 assert.match(first.textContent,/ABCD/);
 assert.doesNotMatch(first.textContent,/01:23|ab:cd/i);
 assert.equal(list.disabled,false);
 assert.equal(el('connectDevice').disabled,false,'select a controller during a pending BLE scan');
 input={...scan,transport:'classic'};devices=[ble,classic];
 await test.refresh();
 assert.equal(el('disconnect').disabled,false,'allow stopping a manual scan during Classic discovery');
 assert.equal(list.children.length,2,'same address on two transports must stay distinct');
 assert.equal(list.children[0],first,'polling must preserve radio controls');
 const second=list.children[1];
 assert.match(second.textContent,/Classic/);
 assert.match(second.textContent,/ABCD/);
 assert.doesNotMatch(second.textContent,/-128|undefined/);
 const radio=row=>row.children.find(c=>c.type==='radio');
 radio(first).checked=false;radio(second).checked=true;
 devices=[{...classic,name:'Wireless Controller'},ble];
 await test.refresh();
 assert.equal(list.children[1],second,'late name updates in place even when response order changes');
 assert.match(second.textContent,/Wireless Controller/);
 devices=[ble,classic];
 await test.refresh();
 assert.match(second.textContent,/Wireless Controller/,'a nameless repeat must not erase a known name');
 let finishPoll;
 input=new Promise(resolve=>{finishPoll=resolve;});
 const oldPoll=test.refresh();
 // Lua may still have the previous scan snapshot when it returns the new command ID.
 response={ok:true,command_id:44,state:scan};
 await el('connectDevice').onclick();
 assert.deepEqual(posted,{topic:'connect_device',payload:{address,transport:'classic'}});
 assert.equal(el('connectDevice').disabled,true,'a queued connection cannot be submitted twice');
 finishPoll(scan);await oldPoll;
 assert.equal(el('connectDevice').disabled,true,'a late scan response must not reopen the connection controls');
 test.paintInput({...state,command_id:44,command_status:'succeeded',address,name:'',transport:'classic'});
 assert.equal(el('device').textContent,'Wireless Controller');
 assert.equal(el('address').textContent,'ABCD');
 assert.match(el('transport').textContent,/Classic/);
 el('language').value='zh-CN';el('language').onchange();
 assert.equal(el('device').textContent,'Wireless Controller','changing language keeps the current controller');
 assert.equal(el('transport').textContent,'经典蓝牙');
 el('language').value='en';el('language').onchange();
 test.paintInput({...idle,last_error:'Failed to connect to 01:23:45:67:ab:cd'});
 assert.doesNotMatch(el('message').textContent,/01:23|ab:cd/i);
 assert.match(el('message').textContent,/ABCD/);
 console.log('Web: combined scan, incremental discovery, device identity and short address checks passed');

 test.paintState(state); // Clear the previous test's intentional BLE connection error.
 test.paintState({...idle,classic_supported:false});
 assert.match(el('classicUpgrade')?.textContent || '',/1\.220/,'show an upgrade hint even before scanning');
 assert.equal(el('classicUpgrade').hidden,false);
 assert.equal(el('scanDevices').disabled,false);
 assert.equal(el('message').hidden,true);
 test.paintState({...idle,classic_supported:true});
 assert.equal(el('classicUpgrade').hidden,true);
 test.paintState({...idle,classic_supported:false});
 response={ok:true,state:{...idle,classic_supported:false,scanning:true,phase:'scanning'}};
 devices=[];await el('scanDevices').onclick();
 assert.deepEqual(posted,{topic:'scan_devices',payload:{transport:'both'}},'capability checks belong to the service');
 assert.equal(list.children.length,0);
 input=idle;await test.refresh();
 assert.match(el('scanHint').textContent,/No controllers found/);
 assert.equal(el('connectDevice').disabled,true);
 devices=[{name:'Legacy BLE',address:'01234567abcd',rssi:-52}];
 response={ok:true,state:{...idle,classic_supported:false,scanning:true,phase:'scanning'}};
 await el('scanDevices').onclick();
 assert.match(list.textContent,/Legacy BLE/);
 assert.match(list.textContent,/ABCD/);
 assert.doesNotMatch(list.textContent,/01234567/);
 await el('connectDevice').onclick();
 assert.deepEqual(posted,{topic:'connect_device',payload:{address:'01234567abcd',transport:'ble'}});
 console.log('Web: empty result and legacy BLE checks passed');
 test.paintState({...scan,command_id:45});
 response={ok:true,command_id:46,state:{...idle,command_id:46,command_kind:'disconnect',command_status:'succeeded'}};
 await test.command('disconnect');
 assert.deepEqual(posted,{topic:'disconnect',payload:{}});
 assert.equal(el('scanDevices').disabled,false);
 test.paintState({...scan,command_id:47});
 test.paintInput({...idle,command_id:48,command_kind:'disconnect',command_status:'succeeded'});
 assert.equal(el('scanDevices').disabled,false,'a second client can end this scan');
 console.log('Web: manual scan cancellation checks passed');
})().catch(error=>{console.error(error);process.exitCode=1;});

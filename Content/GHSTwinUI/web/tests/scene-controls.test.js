const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');
function open(){const app=boot();app.window.twinNavigate('settings');app.flush();return app;}
test('the shared warehouse rail follows confirmed camera mode through navigation and rapid requests',()=>{
 for(const warehouseId of ['108','66']){
  const a=boot({search:'?liveInventory=1&warehouseId='+warehouseId,productionEntry:true});
  const nav=a.elements.navigation;
  const pick=mode=>a.listeners.click({target:nav.querySelector('[value="'+mode+'"]')});
  const selected=()=>nav.querySelectorAll('[name="view-mode"]').filter(input=>input.checked).map(input=>input.value);
  const overview=nav.querySelector('[data-action="overview"]');
  const resetLabels=()=>['title','aria-label'].map(attr=>overview.getAttribute(attr));
  assert.deepEqual(selected(),['3D']);
  assert.deepEqual(resetLabels(),['返回园区并恢复屋顶','返回园区并恢复屋顶']);
  a.window.twinSceneControls({viewMode:'2d',sequence:7});
  assert.deepEqual(selected(),['2D']);
  assert.deepEqual(resetLabels(),['查看全仓平面','查看全仓平面']);
  const original=nav.querySelector('[value="2D"]');
  const page=a.html();
  pick('3D');pick('2D');
  assert.deepEqual(a.commands.filter(c=>c.action==='viewMode'),[
   {action:'viewMode',value:'3d',sequence:8},{action:'viewMode',value:'2d',sequence:9}
  ]);
  a.window.twinSceneControls({viewMode:'3d',sequence:8});
  assert.deepEqual(selected(),['2D']);
  a.window.twinSceneControls({viewMode:'2d',sequence:9});
  assert.equal(a.html(),page);
  a.window.twinNavigate('devices');a.flush();
  assert.equal(nav.querySelector('[value="2D"]'),original);
  assert.deepEqual(selected(),['2D']);
  a.window.twinSceneControls({viewMode:'3d',sequence:9});
  assert.deepEqual(selected(),['3D']);
  assert.deepEqual(resetLabels(),['返回园区并恢复屋顶','返回园区并恢复屋顶']);
  a.window.twinSceneControls({viewMode:'unknown'});
  assert.deepEqual(selected(),['3D']);
 }
});
test('a replay camera request waits for native confirmation and the browser preview can switch locally',()=>{
 const a=boot(),nav=a.elements.navigation;
 const two=nav.querySelector('[value="2D"]');
 a.window.twinSceneControls({viewMode:'3d',sequence:10});
 a.window.twinReplayReceive({active:true,playing:true,duration:60,time:0,devices:[],events:[],markers:[]});
 a.listeners.click({target:two});
 assert.deepEqual(a.commands.at(-1),{action:'viewMode',value:'2d',sequence:10});
 assert.equal(two.checked,false);
 a.window.twinSceneControls({viewMode:'3d',sequence:10});
 assert.equal(two.checked,false);
 a.window.twinSceneControls({viewMode:'2d',sequence:10});
 assert.equal(two.checked,true);
 const p=boot();delete p.window.ue;
 const preview=p.elements.navigation.querySelector('[value="2D"]');
 p.listeners.click({target:preview});
 assert.equal(preview.checked,true);
 assert.ok(!p.commands.some(c=>c.action==='viewMode'));
});
test('scene settings start at 80/100 with four immediate layers and no apply button',()=>{
  const a=open(),s=a.window.twinState.settings;
  assert.equal(s.building,true);assert.equal(s.rackCapacity,.8);assert.equal(s.floorCapacity,1);
  assert.equal((a.html().match(/role="switch"/g)||[]).length,4);
  assert.ok(!a.html().includes('settings-apply'));assert.ok(a.html().includes('data-capacity="rackCapacity"'));
  assert.ok(a.html().includes('<h2>场景货物展示比例</h2>'));
  assert.ok(a.html().includes('aria-label="货架货物"'));assert.ok(a.html().includes('aria-label="地堆货物"'));
  a.window.twinSceneControls({inventoryMode:true});
  assert.ok(a.html().includes('<h2>未匹配货位展示比例</h2>'));
});
test('layer switch immediately sends its target and preserves hidden storage capacity',()=>{
 const a=open();a.window.twinState.settings.rackCapacity=.35;
 a.click({action:'toggle',key:'racks'});
 assert.equal(a.commands.filter(c=>c.action==='layers').at(-1).racks,false);
 assert.equal(a.window.twinState.settings.rackCapacity,.35);assert.ok(a.html().includes('disabled'));
});
test('slider coalesces rapid inputs and flushes final value without opening roof',()=>{
 const a=open();const input={dataset:{capacity:'rackCapacity'},value:'50',disabled:false,style:{setProperty(){}}};
 for(let i=0;i<100;i++){input.value=String(i);a.listeners.input({target:input});a.advance(1);}
 input.value='37';a.listeners.change({target:input});
 const sends=a.commands.filter(c=>c.action==='capacity');
 assert.ok(sends.length<=5);assert.equal(sends.at(-1).rack,.37);
 a.advance(100);assert.equal(a.commands.filter(c=>c.action==='capacity').at(-1).rack,.37);
 assert.ok(!a.commands.some(c=>c.action==='openWarehouse'));
});
test('layer edits continue the native sequence and discard older acknowledgements',()=>{
 const a=open();
 a.window.twinSceneControls({sequence:80,equipment:false});
 for(const key of ['equipment','racks','pois','building'])a.click({action:'toggle',key});
 const layers=a.commands.filter(c=>c.action==='layers');
 assert.deepEqual(layers.map(c=>c.sequence),[81,82,83,84]);
 a.window.twinSceneControls({sequence:81,equipment:false,building:true});
 assert.equal(a.window.twinState.settings.equipment,true);
 assert.equal(a.window.twinState.settings.building,false);
 a.window.twinSceneControls({sequence:84,building:true});
 assert.equal(a.window.twinState.settings.building,true);
});
test('restore defaults cancels a pending drag value and uses one reset action',()=>{
 const a=open();a.listeners.input({target:{dataset:{capacity:'floorCapacity'},value:'24',style:{setProperty(){}}}});
 a.click({action:'settings-reset'});a.advance(100);
 assert.equal(a.window.twinState.settings.floorCapacity,1);
 assert.equal(a.commands.filter(c=>['capacity','settingsReset'].includes(c.action)).at(-1).action,'settingsReset');
});
test('native state synchronizes auto-enabled layer and roof without refreshing business data',()=>{
 const a=open();a.window.twinSceneControls({building:true,racks:true,equipment:false,pois:false,density:'auto',rackCapacity:.4,floorCapacity:.6,roofClosed:false,roofOpening:false});
 assert.equal(a.window.twinState.settings.pois,false);assert.equal(a.window.twinState.settings.rackCapacity,.4);
 assert.ok(a.html().includes('屋顶已打开'));assert.ok(!a.html().includes('data-action="open-warehouse"'));
});

test('roof completion during a drag appears when the drag ends even if final ack is unchanged',()=>{
 const a=open();a.window.twinSceneControls({roofClosed:false,roofOpening:true});
 const input={dataset:{capacity:'rackCapacity'},value:'45',style:{setProperty(){}}};
 a.listeners.input({target:input});
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,rackCapacity:.45});
 assert.ok(a.html().includes('屋顶正在打开'));
 a.listeners.change({target:input});
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,rackCapacity:.45});
 assert.ok(a.html().includes('屋顶已打开'));assert.ok(!a.html().includes('屋顶正在打开'));
});

test('reverse roof restoration remains closing until the native closed state arrives',()=>{
 const a=open();
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,roofClosing:true});
 assert.equal(a.window.twinState.settings.roofClosing,true);
 assert.ok(a.html().includes('屋顶正在恢复'));
 assert.ok(!a.html().includes('屋顶已打开'));assert.ok(!a.html().includes('data-action="open-warehouse"'));
 a.window.twinSceneControls({roofClosed:true,roofOpening:false,roofClosing:false});
 assert.ok(a.html().includes('屋顶已关闭'));assert.ok(a.html().includes('data-action="open-warehouse"'));
 assert.ok(!a.html().includes('屋顶正在恢复'));
});

test('navigation reversing roof restoration shows opening and then fully open',()=>{
 const a=open();
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,roofClosing:true});
 a.window.twinSceneControls({roofClosed:false,roofOpening:true,roofClosing:false});
 assert.ok(a.html().includes('屋顶正在打开'));assert.ok(!a.html().includes('屋顶正在恢复'));
 assert.ok(!a.html().includes('data-action="open-warehouse"'));
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,roofClosing:false});
 assert.ok(a.html().includes('屋顶已打开'));
});

test('roof restoration during a capacity drag renders the final closed state after release',()=>{
 const a=open();
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,roofClosing:false});
 const input={dataset:{capacity:'floorCapacity'},value:'65',style:{setProperty(){}}};
 a.listeners.input({target:input});
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,roofClosing:true});
 a.window.twinSceneControls({roofClosed:true,roofOpening:false,roofClosing:false});
 a.listeners.change({target:input});
 assert.ok(a.html().includes('屋顶已关闭'));assert.ok(a.html().includes('data-action="open-warehouse"'));
 assert.equal(a.commands.filter(c=>c.action==='capacity').at(-1).floor,.65);
});

test('restoring display defaults preserves an in-progress roof restoration',()=>{
 const a=open();
 a.window.twinSceneControls({roofClosed:false,roofOpening:false,roofClosing:true});
 a.click({action:'settings-reset'});
 assert.equal(a.window.twinState.settings.roofClosing,true);
 assert.ok(a.html().includes('屋顶正在恢复'));assert.ok(!a.html().includes('屋顶已打开'));
 assert.equal(a.commands.at(-1).action,'settingsReset');
});

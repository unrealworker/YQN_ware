const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {boot:bootController}=require('./harness');
// These existing tests exercise scene browsing; verified ledger defaults have their own suite.
function boot(options){const app=bootController(options);app.window.twinState.filters.devices.view='scene';return app;}

function assertActiveDestination(app,page){
  const buttons=app.elements.navigation.querySelectorAll('[data-page]');
  const active=buttons.filter(b=>b.classList.contains('active')).map(b=>b.dataset.page);
  const current=buttons.filter(b=>b.getAttribute('aria-current')==='page').map(b=>b.dataset.page);
  assert.deepEqual(active,[page]);assert.deepEqual(current,[page]);
}
for(const [warehouse,id] of [['GHS','108'],['MPR','66']]){
  test(warehouse+' scene selections highlight their business destination and preserve the return history',()=>{
    const app=bootController({productionEntry:true,search:'?liveInventory=1&warehouseId='+id});
    const s=app.window.twinState;
    const device={kind:'device',id:'TEST-ROBOT',type:'agv',status:'idle'};
    const rack={kind:'rack',id:'TEST-RACK',inventory:{mappingStatus:'unmapped'}};
    const pallet={kind:'material',id:'TEST-PALLET',cadId:'TEST-SLOT',instanceIndex:5};
    const event=selection=>({connected:true,equipment:[device],facilities:[],selection});
    const pick=selection=>app.window.twinSelect(event(selection));
    app.window.twinNavigate('scene');assertActiveDestination(app,'scene');
    pick(rack);assertActiveDestination(app,'inventory');
    pick(device);assertActiveDestination(app,'devices');
    pick(pallet);assertActiveDestination(app,'inventory');
    app.window.twinBack();assert.equal(s.detail.id,device.id);assertActiveDestination(app,'devices');
    app.window.twinBack();assert.equal(s.detail.id,rack.id);assertActiveDestination(app,'inventory');
    app.window.twinBack();assert.equal(s.detail,null);assertActiveDestination(app,'scene');

    pick(device);pick(pallet);
    app.window.twinClearSelection();
    assert.equal(s.detail,null);assert.equal(s.stack.length,0);assertActiveDestination(app,'scene');
    pick(device);
    app.click({action:'nav',page:'orders'});
    app.window.twinReceive(event(device));
    assert.equal(s.detail,null);assert.equal(s.stack.length,0);assertActiveDestination(app,'orders');
    app.window.twinSelect(event(device));assertActiveDestination(app,'devices');
    app.window.twinBack();assertActiveDestination(app,'orders');
  });
}
test('a bound floor pallet highlights inventory while its area detail is open',()=>{
  const app=bootController({productionEntry:true,search:'?liveInventory=1&warehouseId=108'});
  app.window.GHSFloorZones={schemaVersion:1,instances:{'TEST-FLOOR-CAD':{zoneCode:'TEST-ZONE',sequence:2}},
    zones:{'TEST-ZONE':{palletCount:8,locationId:'72345'}}};
  const selection={kind:'material',cadId:'TEST-FLOOR-CAD',id:'TEST-FLOOR-PALLET'};
  app.window.twinSelect({connected:true,equipment:[],facilities:[],selection});
  assert.match(app.html(),/地堆区库存/);assertActiveDestination(app,'inventory');
  app.window.twinBack();assertActiveDestination(app,'overview');
});
test('rapid picks during a page transition preserve the last selection and its highlighted destination',()=>{
  const app=bootController({productionEntry:true,reducedMotion:false,search:'?liveInventory=1&warehouseId=66'});
  const robot={id:'TEST-MOBILE',kind:'device',type:'agv',status:'idle'};
  const pick=selection=>app.window.twinSelect({connected:true,equipment:[robot],facilities:[],selection});
  pick(robot);app.advance(30);
  pick({kind:'rack',id:'TEST-BAY'});app.advance(10);
  pick({kind:'material',id:'TEST-LOAD'});assertActiveDestination(app,'inventory');
  app.advance(300);
  assert.equal(app.window.twinState.detail.id,'TEST-LOAD');assertActiveDestination(app,'inventory');
  app.window.twinBack();app.window.twinBack();app.advance(300);
  assert.equal(app.window.twinState.detail.id,robot.id);assertActiveDestination(app,'devices');
});

test('rail zoom actions dispatch camera commands without changing business page or selection',()=>{
  const app=boot();app.window.twinNavigate('inventory');app.flush();
  const page=app.window.twinState.page,markup=app.html();
  app.click({action:'zoomIn'});app.click({action:'zoomOut'});
  assert.deepEqual(app.commands.slice(-2),[{action:'zoomIn'},{action:'zoomOut'}]);
  assert.equal(app.window.twinState.page,page);assert.equal(app.html(),markup);
  assert.ok(app.elements.navigation.innerHTML.indexOf('data-action="zoomIn"')<app.elements.navigation.innerHTML.indexOf('data-action="overview"'));
});

test('Chinese composition retains the live input and filters only the committed text',()=>{
  const app=boot();app.window.twinNavigate('devices');app.flush();
  const input={tagName:'INPUT',dataset:{search:'devices'},value:'cha',selectionStart:3,focus(){app.window.document.activeElement=this},setSelectionRange(){}};
  app.window.document.activeElement=input;
  app.window.document.querySelector=selector=>selector==='[data-search="devices"]'?input:null;
  const before=app.html();
  if(app.listeners.compositionstart)app.listeners.compositionstart({target:input});
  app.listeners.input({target:input,isComposing:true});
  assert.equal(app.window.twinState.filters.devices.query,'');
  assert.equal(app.html(),before);
  input.value='叉车';input.selectionStart=2;
  if(app.listeners.compositionend)app.listeners.compositionend({target:input});
  assert.equal(app.window.twinState.filters.devices.query,'叉车');
  assert.ok(app.html().includes('value="叉车"'));
});

test('all seven native navigation destinations render their business titles and report the active page',()=>{
  const app=boot();
  for(const [name,title]of[['overview','仓库运营总览'],['inventory','库存与货位'],['orders','今日出入库订单'],['devices','设备监控'],['alerts','设备告警中心'],['trace','订单追溯'],['settings','场景设置']]){
    app.window.twinNavigate(name);
    assert.ok(app.html().includes('<h1>'+title+'</h1>'),name);
    app.flush();
    assert.equal(app.commands.at(-1).action,'report');
    assert.equal(app.commands.at(-1).page,name);
  }
  assert.ok(app.commands.some(c=>c.action==='ready'));
});
test('native unknown device keeps model picture and missing telemetry, and does not reopen on refresh after back',()=>{
  const app=boot();
  const snapshot={connected:true,mapName:'GHS',equipment:[{id:'AGV-07',type:'agv',status:'unknown',available:false,progress:0}],facilities:[],selection:{kind:'device',id:'AGV-07'}};
  app.window.twinReceive(snapshot);
  assert.ok(app.html().includes('assets/agv.png'));
  assert.ok(app.html().includes('遥测未接入'));
  assert.ok(!app.html().includes('82%'));
  app.window.twinBack();app.window.twinReceive(snapshot);
  assert.equal(app.window.twinState.detail,null);
  app.flush();assert.equal(app.commands.at(-1).equipmentCount,1);
});
test('actual CAD material selection never displays the demonstration SKU as its inventory',()=>{
  const app=boot();app.window.twinReceive({equipment:[],facilities:[],selection:{kind:'material',id:'CAD-RACK-12',cadId:'DXF-07',instanceIndex:123,level:2,column:4}});
  assert.ok(app.html().includes('场景物料详情'));
  assert.ok(app.html().includes('DXF-07'));
  assert.ok(app.html().includes('货架层</dt><dd>2'));assert.ok(app.html().includes('货架列</dt><dd>4'));
  assert.ok(app.html().includes('库位编码未匹配'));assert.ok(!app.html().includes('data-action="material"'));
  assert.ok(!app.html().includes('480 件'));
});
test('native type chips and unmatched searches filter scene models using scene snapshot counts',()=>{
  const app=boot();app.window.twinReceive({equipment:[],facilities:[]});
  app.window.twinFilterType('charger');
  assert.equal(app.window.twinState.filters.devices.facility,true);
  assert.ok(app.html().includes('充电设施 0'));
  app.window.twinSearch('FORK-17');
  assert.equal(app.window.twinState.filters.devices.query,'FORK-17');
  assert.equal(app.window.twinState.filters.devices.facility,false);
  assert.ok(app.html().includes('没有匹配的设备'));
});
test('frequent native snapshot updates never render over focused search input',()=>{
  const app=boot();app.window.twinNavigate('devices');const original=app.html();
  app.window.document.activeElement={tagName:'INPUT'};
  app.window.twinReceive({equipment:[],facilities:[]});
  assert.equal(app.html(),original);
});
test('explicitly reselecting the same native object reopens details after back or navigation',()=>{
  const app=boot();
  const snapshot={equipment:[{id:'AGV-07',type:'agv',status:'unknown',available:false}],facilities:[],selection:{kind:'device',id:'AGV-07'}};
  app.window.twinReceive(snapshot);app.window.twinBack();
  app.window.twinReceive(snapshot);assert.equal(app.window.twinState.detail,null);
  app.window.twinSelect(snapshot);assert.equal(app.window.twinState.detail.id,'AGV-07');
  app.window.twinNavigate('inventory');app.window.twinReceive(snapshot);
  assert.equal(app.window.twinState.detail,null);
  app.window.twinSelect(snapshot);assert.equal(app.window.twinState.detail.id,'AGV-07');
  const rack={equipment:[],facilities:[],selection:{kind:'material',id:'CAD-A',instanceIndex:13}};
  app.window.twinSelect(rack);app.window.twinBack();app.window.twinSelect(rack);
  assert.equal(app.window.twinState.detail.id,'CAD-A');
});
test('native clear selection discards nested device and material details but preserves the business list',()=>{
  const app=boot({reducedMotion:false});app.window.twinNavigate('devices');app.flush();
  app.window.twinState.filters.devices.query='AGV';app.window.twinState.filters.devices.type='agv';
  app.elements.main.scrollTop=285;
  const snapshot={equipment:[{id:'AGV-07',type:'agv',status:'unknown'}],facilities:[]};
  app.window.twinSelect({...snapshot,selection:{kind:'device',id:'AGV-07'}});app.flush();
  app.window.twinSelect({...snapshot,selection:{kind:'material',id:'CAD-RACK-12',cadId:'DXF-07',instanceIndex:123}});app.flush();
  assert.equal(app.window.twinState.detail.kind,'material');assert.equal(app.window.twinState.stack.length,2);
  app.window.twinReceive({...snapshot,selection:null});
  const before=app.commands.length;app.window.twinClearSelection();app.flush();
  assert.equal(app.window.twinState.detail,null);assert.equal(app.window.twinState.stack.length,0);
  assert.equal(app.window.twinState.page,'devices');assert.equal(app.window.twinState.filters.devices.query,'AGV');
  assert.equal(app.window.twinState.filters.devices.type,'agv');assert.equal(app.elements.main.scrollTop,285);
  assert.ok(app.html().includes('<h1>设备监控</h1>'));
  assert.ok(app.commands.slice(before).every(command=>command.action==='report'));
  app.window.twinBack();app.flush();assert.equal(app.window.twinState.detail,null);
});
test('legacy material shortcuts remain explicit demos while rack shortcuts open verified inventory',()=>{
  const app=boot();app.window.twinReceive({equipment:[],facilities:[]});
  for(const query of ['SKU2038',' 电机安装支架 ','BH-M8','b20261018']){
    app.window.twinSearch(query);
    assert.equal(app.window.twinState.page,'inventory');
    assert.equal(app.window.twinState.detail.kind,'material-demo');
    assert.ok(!app.html().includes('>演示<'));assert.ok(app.html().includes('SKU2038'));
    assert.ok(!app.html().includes('data-action="focus"'));
  }
  app.window.twinSearch('A-03');
  assert.equal(app.window.twinState.page,'inventory');assert.equal(app.window.twinState.detail,null);
  assert.ok(app.html().includes('库存样例'));assert.ok(app.html().includes('data-unverified="inventory-design"'));
  app.window.twinSearch('SKU-NOT-EXISTS');
  assert.equal(app.window.twinState.page,'devices');assert.equal(app.window.twinState.detail,null);
  assert.ok(app.html().includes('没有匹配的设备'));
});
test('action visibility tolerates only fractional viewport rounding and reports raw overflow',()=>{
  const app=boot();app.window.devicePixelRatio=1.5;
  let bounds={left:0,top:480,right:480.5,bottom:1016.5,width:480.5,height:536.5};
  app.window.document.querySelector=selector=>selector==='.device-actions'?{getBoundingClientRect:()=>bounds}:null;
  app.window.twinNavigate('devices');app.flush();
  let report=app.commands.at(-1);
  assert.equal(report.detailActionsVisible,true);assert.equal(report.detailActionsStrictlyVisible,false);
  assert.equal(report.detailActionBounds.right,480.5);assert.equal(report.viewport.devicePixelRatio,1.5);
  bounds={...bounds,right:482};app.window.twinNavigate('devices');app.flush();
  report=app.commands.at(-1);assert.equal(report.detailActionsVisible,false);
  app.elements.navigation.scrollWidth=481;app.window.twinNavigate('devices');app.flush();
  assert.equal(app.commands.at(-1).overflow,true);
});
test('native technical map names never replace readable business page titles',()=>{
  const app=boot(),mapName='UEDPIE_0_GHS_CAD_NormalWarehouse_CADScene_WithLongTechnicalSuffix';
  app.window.twinReceive({connected:true,mapName,equipment:[],facilities:[]});
  for(const [page,title]of[['devices','设备监控'],['settings','场景设置']]){
    app.window.twinNavigate(page);
    assert.ok(app.html().includes('<h1>'+title+'</h1>'));
    assert.ok(!app.html().includes(mapName));
    assert.ok(app.html().includes(page==='devices'?'遥测未接入':'屋顶已关闭'));
  }
});
test('page navigation keeps outgoing content until fade-out and coalesces telemetry refreshes',()=>{
  const app=boot({reducedMotion:false}),old=app.html();
  app.window.twinNavigate('devices');assert.equal(app.html(),old);
  app.advance(60);app.window.twinReceive({equipment:[{id:'AGV-07',type:'agv'}],facilities:[]});
  assert.equal(app.html(),old);app.advance(19);assert.equal(app.html(),old);
  app.advance(1);assert.ok(app.html().includes('作业设备 1'));
  const entering=app.html();app.window.twinReceive({equipment:[],facilities:[]});
  assert.equal(app.html(),entering);app.advance(139);assert.equal(app.html(),entering);
  app.advance(1);assert.ok(app.html().includes('作业设备 0'));
  app.flush();assert.equal(app.commands.at(-1).page,'devices');
});
test('completed transition reports preserve measured exit entry and idle diagnostics',()=>{
  const app=boot({reducedMotion:false});app.window.twinNavigate('devices');app.flush();
  let transition=app.commands.at(-1).transition;
  assert.equal(transition.phase,'idle');assert.equal(transition.durationMs,220);
  assert.deepEqual(transition.recentPhases.map(sample=>sample.phase),['out','in','idle']);
  assert.deepEqual(transition.recentPhases.map(sample=>sample.atMs),[0,80,220]);
  assert.ok(transition.recentPhases.every(sample=>typeof sample.opacity==='number'));
  app.window.twinReceive({equipment:[],facilities:[]});app.flush();
  assert.deepEqual(app.commands.at(-1).transition.recentPhases,transition.recentPhases);
  app.window.twinNavigate('settings');app.flush();transition=app.commands.at(-1).transition;
  assert.deepEqual(transition.recentPhases.map(sample=>sample.phase),['out','in','idle']);
  assert.equal(transition.recentPhases.at(-1).displayedView,'scene');
});
test('unchanged telemetry keeps the displayed DOM while changed equipment updates it',()=>{
  const app=boot(),snapshot={equipment:[],facilities:[]};app.window.twinReceive(snapshot);app.window.twinNavigate('devices');
  let writes=0,html=app.elements.page.innerHTML;
  // Browsers normalize serialized markup; comparison must not depend on innerHTML round-tripping.
  Object.defineProperty(app.elements.page,'innerHTML',{get:()=>html+'\n',set:value=>{html=value;writes++;}});
  app.window.twinReceive(snapshot);assert.equal(writes,0);
  app.window.twinReceive({equipment:[{id:'AGV-07',type:'agv'}],facilities:[]});
  assert.equal(writes,1);assert.ok(app.html().includes('作业设备 1'));
});
test('rapid navigation during both transition phases settles on the final destination',()=>{
  const app=boot({reducedMotion:false}),old=app.html();
  app.window.twinNavigate('inventory');app.advance(60);app.window.twinNavigate('orders');
  assert.equal(app.html(),old);app.advance(60);assert.ok(app.html().includes('今日出入库订单'));
  app.advance(40);app.window.twinNavigate('devices');app.advance(20);app.window.twinNavigate('settings');
  app.flush();assert.ok(app.html().includes('<h1>场景设置</h1>'));
  assert.equal(app.window.twinState.page,'scene');assert.equal(app.commands.at(-1).page,'settings');
});

test('accepted navigation updates selection before the native bridge and repeats do not restart entry',()=>{
  const app=boot({reducedMotion:false}),order=[],enhancementPauses=[];
  app.window.TwinMotion={navigation:()=>order.push('selection:'+app.window.twinState.page),setTransitioning:value=>enhancementPauses.push(value),beforePaint(){},afterPaint(){},diagnostics:()=>({}),text:()=>app.html()};
  const original=app.window.ue.twin.command;
  app.window.ue.twin.command=json=>{const command=JSON.parse(json);if(command.action==='navigate')order.push('bridge:'+command.page);return original(json);};
  // Navigation lives outside #page and remains interactive while content fades.
  const button={dataset:{action:'nav',page:'devices'},insidePage:false};
  const activate=()=>app.listeners.click({target:{closest:()=>button}});
  activate();assert.deepEqual(order.slice(0,2),['selection:devices','bridge:devices']);
  app.advance(100);activate();app.advance(120);app.flush();
  const transition=app.commands.at(-1).transition;
  assert.deepEqual(transition.recentPhases.map(sample=>sample.phase),['out','in','idle']);
  assert.deepEqual(transition.recentPhases.map(sample=>sample.atMs),[0,80,220]);
  assert.deepEqual(enhancementPauses,[true,false]);
});
test('scroll and search focus survive navigating away and back, including queued refresh',()=>{
  const app=boot({reducedMotion:false});app.window.twinNavigate('devices');app.flush();
  const input={insidePage:true,tagName:'INPUT',dataset:{search:'devices'},selectionStart:2,selectionEnd:4,focus(){app.window.document.activeElement=this;},setSelectionRange(a,b){this.range=[a,b];}};
  app.elements.page.querySelector=()=>input;app.window.document.activeElement=input;app.elements.main.scrollTop=285;
  app.window.twinNavigate('orders');app.flush();app.window.document.activeElement=null;app.elements.main.scrollTop=94;
  app.window.twinNavigate('devices');app.advance(150);app.window.twinReceive({equipment:[],facilities:[]});app.flush();
  assert.equal(app.elements.main.scrollTop,285);assert.equal(app.window.document.activeElement,input);assert.deepEqual(input.range,[2,4]);
});

test('collapsing during page entry releases the enhancement pause before restoring the panel',()=>{
  const app=boot({reducedMotion:false}),states=[];
  let paused=false,visible=true;
  app.window.TwinMotion={navigation(){},beforePaint(){},afterPaint(){},diagnostics:()=>({}),text:()=>app.html(),
    setVisibility:value=>{visible=value;states.push(['visible',value]);},
    setTransitioning:value=>{paused=value;states.push(['paused',value]);}};
  app.window.twinNavigate('devices');app.advance(90);
  assert.equal(paused,true);
  app.window.twinSetVisibility(false);
  assert.equal(visible,false);assert.equal(paused,false);
  assert.deepEqual(states.slice(-2),[['visible',false],['paused',false]]);
  app.window.twinSetVisibility(true);app.flush();
  assert.equal(visible,true);assert.equal(paused,false);
  assert.ok(app.html().includes('设备监控'));
});
test('reduced motion skips delays and changing preference cancels an active transition safely',()=>{
  const immediate=boot();immediate.window.twinNavigate('devices');assert.ok(immediate.html().includes('<h1>设备监控</h1>'));
  const app=boot({reducedMotion:false});app.window.twinNavigate('orders');app.advance(50);app.reduceMotion();
  assert.ok(app.html().includes('今日出入库订单'));app.window.twinNavigate('settings');app.flush();
  assert.ok(app.html().includes('<h1>场景设置</h1>'));assert.equal(app.commands.at(-1).page,'settings');
});
test('enabling reduced motion during entry preserves scrolling performed on the new page',()=>{
  const app=boot({reducedMotion:false});app.window.twinState.scroll.devices=285;
  app.window.twinNavigate('devices');app.advance(150);assert.equal(app.elements.main.scrollTop,285);
  app.elements.main.scrollTop=440;app.reduceMotion();
  assert.equal(app.elements.main.scrollTop,440);app.flush();assert.equal(app.elements.main.scrollTop,440);
});
test('pagination leaves the old scroll position through fade-out and starts the new page at top',()=>{
  const app=boot({reducedMotion:false});app.window.twinNavigate('devices');app.flush();
  app.elements.main.scrollTop=420;const old=app.html();
  app.click({action:'page',scope:'devices',value:'2'});
  assert.equal(app.elements.main.scrollTop,420);assert.equal(app.html(),old);
  app.advance(120);assert.equal(app.elements.main.scrollTop,0);
  app.flush();assert.equal(app.window.twinState.filters.devices.page,2);
});
test('scene presets use the current warehouse images and expose the selected camera after each switch',()=>{
  const app=boot();app.window.twinNavigate('settings');
  const selected=()=>{
    const buttons=app.html().match(/<button\b[^>]*data-action="preset"[^>]*>/g)||[];
    assert.equal(buttons.length,4);
    for(const tag of buttons)assert.match(tag,/aria-pressed="(?:true|false)"/);
    return buttons.filter(tag=>tag.includes('aria-pressed="true"')).map(tag=>tag.match(/data-value="([^"]+)"/)[1]);
  };
  assert.deepEqual(selected(),['overview']);
  for(const [id,label,file]of[['racks','货架区','warehouse-racks'],['floor','地堆区','warehouse-storage']]){
    assert.ok(app.html().includes('>'+label+'<'));assert.ok(app.html().includes('assets/presets/'+file+'.webp'));
    assert.ok(fs.statSync(path.join(__dirname,'../assets/presets',file+'.webp')).size<100000);
    app.click({action:'preset',value:id});
    assert.equal(app.commands.at(-1).action,'preset');assert.equal(app.commands.at(-1).value,id);
    assert.deepEqual(selected(),[id]);
  }
  assert.ok(!app.html().includes('入库月台'));assert.ok(!app.html().includes('出库月台'));
});

test('MPR scene settings only expose native MPR camera, roof and layer controls',()=>{
  const app=boot({search:'?liveInventory=1&warehouseId=66',productionEntry:true});
  app.window.twinReceive({connected:true,warehouseId:'66',equipment:[],facilities:[]});
  app.window.twinNavigate('scene');
  assert.match(app.html(),/mpr-warehouse-overview/);
  for(const id of ['overview','top'])assert.ok(app.html().includes('data-action="preset" data-value="'+id+'"'));
  for(const key of ['building','pois'])assert.ok(app.html().includes('data-action="toggle" data-key="'+key+'"'));
  assert.doesNotMatch(app.html(),/assets\/presets\/warehouse-|data-key="(?:equipment|racks|settings.density)"|data-value="(?:racks|floor)"/);
  app.window.twinNavigate('devices');assert.match(app.html(),/当前场景未登记作业设备/);
  app.window.twinNavigate('alerts');assert.match(app.html(),/MPR_NJ_US/);
});

test('production device detail renders telemetry, task and event availability independently',()=>{
  const app=boot({search:'?liveInventory=1&warehouseId=108&devicePreviewHost=viewport',productionEntry:true});
  const row={id:'AGV-07',type:'agv',live:true,status:'unknown',available:false};
  app.window.twinSelect({connected:true,equipment:[row],facilities:[],selection:{kind:'device',id:row.id}});
  assert.match(app.html(),/<h1>AGV-07<\/h1>/);assert.match(app.html(),/剩余电量/);assert.doesNotMatch(app.html(),/>0%<|任务下发/);
  app.click({action:'tab',key:'deviceTab',value:'task'});assert.match(app.html(),/作业信息/);
  app.click({action:'tab',key:'deviceTab',value:'events'});assert.match(app.html(),/设备事件接口/);assert.doesNotMatch(app.html(),/行驶速度预警/);
  app.click({action:'photo',id:row.id,type:row.type});
  assert.deepEqual(app.commands.at(-1),{action:'devicePreviewOpen',id:'AGV-07',type:'agv'});
  assert.equal(app.window.twinState.detail.id,'AGV-07');
});

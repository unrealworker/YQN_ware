const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {boot}=require('./harness');
const dataPath=path.join(__dirname,'../../data/inventory');
const index=JSON.parse(fs.readFileSync(path.join(dataPath,'index.json'),'utf8'));
const frozen=index.locations.find(l=>l.code==='GHS-R24-69-02');
const empty=index.locations.find(l=>l.code.startsWith('GHS-R')&&l.state==='empty');
const shardFor=row=>({kind:'shard',shard:row.shard,...JSON.parse(fs.readFileSync(path.join(dataPath,row.shard),'utf8'))});
const acceptIndex=app=>app.window.GHSInventoryPayload({kind:'index',...index});
const scripts=app=>app.window.document.head.children;

test('normal index.html loads no legacy business data and keeps local replay as the default trace source',()=>{
 const app=boot({productionEntry:true});
 assert.equal(app.window.TwinBusinessData,undefined);
 assert.equal(app.window.GHSInventorySummary,undefined);
 assert.match(app.html(),/整仓库存摘要/);
 assert.match(app.html(),/正在读取/);
 assert.doesNotMatch(app.html(),/361,661|337,783|订单进度|告警 7 项/);
 app.window.twinNavigate('inventory');
 assert.match(app.html(),/正在连接库存接口/);
 assert.equal(scripts(app).length,0);
 app.window.twinNavigate('orders');assert.match(app.html(),/已完成拣货单号/);
 assert.doesNotMatch(app.html(),/今日出入库订单|SKU2038/);
 app.window.twinNavigate('trace');
 assert.match(app.html(),/本地回放/);assert.match(app.html(),/选择回放时段/);
 const replay=app.window.twinReplayUI;
 replay.field('start','2026-10-23T09:00:00');replay.field('end','2026-10-23T10:00:00');replay.handle('query');
 assert.equal((app.html().match(/data-id="TEST-OUT-/g)||[]).length,4);
 replay.handle('start',{id:'TEST-OUT-002'});
 assert.ok(app.commands.some(c=>c.action==='replayStart'&&c.orderId==='TEST-OUT-002'));
});

test('overview uses the small current snapshot summary without requesting the location index',()=>{
 const app=boot({inventory:true}),summary=app.window.GHSInventorySummary;
 assert.equal(summary.snapshotId,index.snapshotId);
 assert.deepEqual(JSON.parse(JSON.stringify(summary.summary)),index.summary);
 assert.equal(scripts(app).length,0);
 for(const text of ['361,661','361,097','23,232','10,061','库存总量 / 件'])assert.ok(app.html().includes(text),text);
 assert.doesNotMatch(app.html(),/337,783|14,373|货主数/);
 assert.doesNotMatch(app.html(),/演示/);
});

test('real index search, state filtering, paging and detail use the same source snapshot',()=>{
 const app=boot({inventory:true});app.window.twinNavigate('inventory');
 assert.equal(scripts(app).length,1);acceptIndex(app);scripts(app)[0].onload();
 assert.ok(app.html().includes(index.source.exportedAt));assert.match(app.html(),/库存快照/);
 assert.match(app.html(),/91,106/);assert.equal((app.html().match(/data-action="inventory-location"/g)||[]).length,20);
 app.click({action:'inventory-state',value:'empty'});assert.equal(app.window.twinState.filters.inventory.page,1);
 assert.doesNotMatch(app.html(),/inventory-state occupied/);
 app.click({action:'page',scope:'inventory',value:'2'});assert.equal(app.window.twinState.filters.inventory.page,2);
 app.click({action:'inventory-state',value:'all'});
 app.listeners.input({target:{dataset:{search:'inventory'},value:frozen.code,selectionStart:13}});
 assert.equal((app.html().match(/data-action="inventory-location"/g)||[]).length,1);
 app.click({action:'inventory-location',id:frozen.id});assert.match(app.html(),/正在读取库存明细/);
 app.window.GHSInventoryPayload(shardFor(frozen));scripts(app)[0].onload();
 assert.match(app.html(),/GHS-R24-69-02/);assert.match(app.html(),/inventory-state occupied/);
 assert.match(app.html(),/冻结/);assert.doesNotMatch(app.html(),/编码匹配 · 待复核/);
 assert.equal(app.commands.filter(c=>c.action==='focus').length,0,'business detail must not imply a scene match');
 app.click({action:'back'});assert.match(app.html(),/搜索库位/);
});

test('scene bridge shows truthful empty stock and identifies rule-derived mapping',()=>{
 const app=boot({inventory:true}),l=shardFor(empty).locations[empty.id];
 app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'material',id:'CAD-test',inventory:{mappingStatus:'mapped',source:index.source,location:l}}});
 assert.match(app.html(),/空货位/);assert.match(app.html(),/本次快照未关联库存记录/);
 assert.match(app.html(),/编码匹配 · 待复核/);
 assert.doesNotMatch(app.html(),/已现场确认|物料 SKU2038/);
 app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'material',id:'CAD-unmatched',inventory:{mappingStatus:'unmapped'}}});
 assert.match(app.html(),/库位编码未匹配/);assert.doesNotMatch(app.html(),/inventory-state empty/);
 app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'material',id:'CAD-unavailable',inventory:{mappingStatus:'unknown'}}});
 assert.match(app.html(),/库存明细暂不可用/);assert.doesNotMatch(app.html(),/库位编码未匹配/);
});

test('failed index remains stable until explicit retry instead of loading on each render',()=>{
 const app=boot({inventory:true});app.window.twinNavigate('inventory');scripts(app)[0].onerror();
 assert.equal(scripts(app).length,0);assert.match(app.html(),/库存文件读取失败/);
 for(let i=0;i<4;i++)app.window.TwinInventory.renderList({});
 assert.equal(scripts(app).length,0);
 app.click({action:'inventory-retry'});assert.equal(scripts(app).length,1);
 acceptIndex(app);scripts(app)[0].onload();assert.match(app.html(),/91,106/);
});

test('failed or wrong-snapshot shard is not displayed or automatically retried',()=>{
 const app=boot({inventory:true});acceptIndex(app);app.window.twinNavigate('inventory');
 app.click({action:'inventory-location',id:frozen.id});scripts(app)[0].onerror();
 assert.match(app.html(),/读取失败/);assert.equal(scripts(app).length,0);
 app.window.TwinInventory.renderLocation(frozen.id);assert.equal(scripts(app).length,0);
 app.click({action:'inventory-retry-location',id:frozen.id});
 app.window.GHSInventoryPayload({...shardFor(frozen),snapshotId:'wrong'});scripts(app)[0].onload();
 assert.match(app.html(),/校验失败/);assert.equal(scripts(app).length,0);assert.doesNotMatch(app.html(),/inventory-state occupied/);
 app.click({action:'inventory-retry-location',id:frozen.id});app.window.GHSInventoryPayload(shardFor(frozen));scripts(app)[0].onload();
 assert.match(app.html(),/inventory-state occupied/);
});

test('loaded scripts with no payload and absent location ids finish in a truthful error state',()=>{
 const app=boot({inventory:true});app.window.twinNavigate('inventory');scripts(app)[0].onload();
 assert.match(app.html(),/缺少有效数据/);assert.equal(scripts(app).length,0);
 app.click({action:'inventory-retry'});acceptIndex(app);scripts(app)[0].onload();
 app.click({action:'inventory-location',id:'absent'});assert.match(app.html(),/未找到该库位/);
 assert.equal(scripts(app).length,0);
});

test('invalid index identity and paths are rejected before listing anything',()=>{
 for(const change of [r=>({...r,shard:'../../bad.json'}),r=>({...r,shard:'999.json'}),r=>({...r,id:''})]){
  const app=boot({inventory:true});app.window.twinNavigate('inventory');
  app.window.GHSInventoryPayload({kind:'index',...index,locations:[change(index.locations[0])]});scripts(app)[0].onload();
  assert.match(app.html(),/校验失败/);assert.doesNotMatch(app.html(),/data-action="inventory-location"/);
 }
});

test('real-inventory scene control contract survives settings reset',()=>{
 const app=boot({inventory:true});app.window.twinSceneControls({inventoryMode:true});app.window.twinNavigate('scene');
 function checkControls(){
  assert.equal(app.window.twinState.settings.inventoryMode,true);
  for(const id of ['rackCapacity','floorCapacity'])assert.ok(app.html().includes('data-capacity="'+id+'"'));
 }
 checkControls();app.click({action:'settings-reset'});checkControls();
});

test('global business-code search opens inventory without pretending an unbound code is a scene object',()=>{
 const app=boot({inventory:true});app.window.twinSearch(frozen.code);
 assert.equal(app.window.twinState.page,'inventory');assert.equal(app.window.twinState.filters.inventory.query,frozen.code);
 acceptIndex(app);scripts(app)[0].onload();assert.match(app.html(),/GHS-R24-69-02/);
 app.window.twinSearch(frozen.id);assert.equal(app.window.twinState.filters.inventory.query,frozen.id);
 assert.equal(app.commands.filter(c=>c.action==='focus'||c.action==='select').length,0);
});

test('floor selection reads zone totals and SKU records through the snapshot shard, keyed by CAD id',()=>{
 const app=boot({inventory:true});
 const select=cadId=>app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'material',id:'selected-'+cadId,cadId,title:'GHS-G01-46',inventory:{mappingStatus:'unmapped'}}});
 select('CAD_24_41852B');
 assert.match(app.html(),/地堆区库存/);
 assert.match(app.html(),/GHS-G01-01/);
 assert.match(app.html(),/区内托位数<\/span><strong>17/);
 assert.match(app.html(),/本托序号<\/span><strong>01/);
 assert.match(app.html(),/正在读取库位索引/);
 const indexScript=scripts(app)[0];
 acceptIndex(app);indexScript.onload();
 const row=index.locations.find(r=>r.code==='GHS-G01-01');
 const shardScript=scripts(app)[0];
 app.window.GHSInventoryPayload(shardFor(row));shardScript.onload();
 assert.match(app.html(),/区内有库存/);assert.match(app.html(),/1,242/);
 assert.match(app.html(),/全区 SKU · 2/);assert.match(app.html(),/S03-BLACK/);
 select('CAD_24_4184BB');
 const emptyRow=index.locations.find(r=>r.code==='GHS-G01-15');
 const second=scripts(app)[0];
 if(second){app.window.GHSInventoryPayload(shardFor(emptyRow));second.onload();}
 assert.match(app.html(),/本次快照全区无库存/);
 select('CAD_24_4183C3');
 assert.match(app.html(),/GHS-G01-46/);assert.match(app.html(),/本次快照缺少该区档案/);
 assert.doesNotMatch(app.html(),/全区无库存|1,242|SKU2038/);
 select('unrelated-instance');
 assert.doesNotMatch(app.html(),/地堆区库存/);
});

const overviewResponse={warehouse_id:'108',source_mode:'adb',source_read_at_utc:'2026-11-30T08:55:00Z',
 complete_through_utc:null,freshness_status:'unverified',
 inventory:{location_count:3,stocked_location_count:1,empty_location_count:2,unverified_location_count:0,
  inventory_record_count:1,sku_count:1,quantity:4321,available_quantity:4320,allocation_quantity:1,
  freeze_quantity:0,wait_move_in_quantity:0,wait_move_out_quantity:0,inventory_updated_at_utc8:null}};

test('GHS overview waits for the native bridge and updates quantities only from its live response',async()=>{
 const app=boot({inventory:true,search:'?liveInventory=1'});
 assert.doesNotMatch(app.html(),/361,661|337,783/);
 assert.equal(app.commands.filter(c=>c.action==='inventoryApi').length,0);
 app.window.twinReceive({equipment:[],facilities:[]});
 await new Promise(resolve=>setImmediate(resolve));
 const calls=app.commands.filter(c=>c.action==='inventoryApi');
 assert.deepEqual(calls.map(c=>c.operation).sort(),['sceneSync','summary']);
 app.window.twinInventoryResponse({requestId:calls.find(c=>c.operation==='summary').requestId,ok:true,status:200,data:overviewResponse});
 await new Promise(resolve=>setImmediate(resolve));
 assert.match(app.html(),/4,321/);
 assert.equal((app.html().match(/接口读取/g)||[]).length,1);
 assert.match(app.html(),/接口读取\s+2026\.11\.30 16:55:00 北京时间/);
 assert.match(app.html(),/读取来源<\/span><strong>ADB · 仓库 108/);
 assert.match(app.html(),/完整数据截至<\/span>.*待核验/);
 assert.doesNotMatch(app.html(),/演示|361,661|337,783/);
 app.window.twinReceive({equipment:[],facilities:[]});
 assert.equal(app.commands.filter(c=>c.action==='inventoryApi').length,2);
});

test('a mapped rack pick shows its identity while WMS reads, rejects late detail and replaces placeholders only with the selected response',async()=>{
 const app=boot({productionEntry:true,clockEpoch:Date.UTC(2030,0,2)});
 const binding=column=>({locationId:String(100+column),locationCode:'TEST-RACK-'+column,cadId:'TEST-CAD',level:1,column,confidence:'rule_inferred'});
 const first=binding(1),second=binding(2),last=binding(3);
 const tick=()=>new Promise(resolve=>setImmediate(resolve));
 function select(b){
  app.window.twinSelect({connected:true,equipment:[],facilities:[],selection:{
   kind:'material',id:b.cadId+'-'+b.level+'-'+b.column,cadId:b.cadId,level:b.level,column:b.column,
   inventory:{mappingStatus:'mapped',mappingConfidence:b.confidence,location:{id:b.locationId,code:b.locationCode}}
  }});
 }
 const cached=new Set();
 async function pendingDetail(b,fixture){
  if(!cached.has(b.locationId)){
   const command=app.commands.filter(c=>c.operation==='locationSnapshot'&&c.locationId===b.locationId).at(-1);
   assert.ok(command,'a scene pick first reads the native snapshot');assert.equal(command.warehouseId,'108');
   const {inventory,...source}=fixture;
   const {items,location_id,location_code,warehouse_area_id,location_row,location_col,location_layer,...stock}=inventory;
   app.window.twinInventoryResponse({requestId:command.requestId,ok:true,status:200,data:{...source,
    location:{location_id,location_code,warehouse_area_id,location_row,location_col,location_layer,inventory:stock}}});
   cached.add(b.locationId);
  }
  await tick();app.advance(5000);await tick();
  assertLoading(b);
  const cmd=app.commands.filter(c=>c.operation==='detail').at(-1);
  assert.equal(cmd?.locationId,b.locationId);assert.equal(cmd.warehouseId,'108');return cmd;
 }
 function assertLoading(b){
  const html=app.html();
  assert.match(html,/data-read-state="loading"/);assert.match(html,/loc-placeholder/);
  assert.match(html,/读取中|正在读取/);assert.ok(html.includes(b.locationCode));assert.ok(html.includes(b.locationId));
  for(const label of ['空间坐标','件数','SKU 计数','可用库存','库存更新时间'])assert.ok(html.includes(label),label);
  assert.doesNotMatch(html.replace(/<[^>]+>/g,' ').replace(/\s+/g,' '),/SKU(?: 计数)? [0-9]+\b/);
  assert.doesNotMatch(html,/第 [0-9]+ [排列层]|>87<|>49<|>36<|TEST-SKU-A|UNLOADED-SKU|2030[.-]01[.-]01|LATE-SKU|>7,654</);
 }
 // Use distinct fixture values so late responses are visible in the rendered HTML.
 function data(b,sku,quantity){
  const time='2030-01-01T10:00:00.000+08:00';
  const amounts={quantity,available_quantity:quantity,allocation_quantity:0,freeze_quantity:0,wait_move_in_quantity:0,wait_move_out_quantity:0};
  return {warehouse_id:'108',source_mode:'adb',
   source_read_at_utc:'2030-01-02T01:00:00Z',freshness_status:'unverified',complete_through_utc:null,
   inventory:{location_id:b.locationId,location_code:b.locationCode,warehouse_area_id:'12',location_row:1,location_col:b.column,
    location_layer:b.level,...amounts,inventory_record_count:1,sku_count:1,inventory_updated_at_utc8:time,
    items:[{inventory_item_id:'201',sku,...amounts,updated_at_utc8:time}]}};
 }
 const succeed=(cmd,b,sku,quantity)=>app.window.twinInventoryResponse({requestId:cmd.requestId,ok:true,status:200,data:data(b,sku,quantity)});
 function assertCachedLastError(){
  const html=app.html();
  assert.match(html,/data-items-state="error"/);
  for(const value of [last.locationCode,last.locationId,'第 1 排','第 3 列','第 1 层','>49<','2030.01.01 10:00:00'])assert.ok(html.includes(value),value);
  assert.doesNotMatch(html,/LATE-SKU|TEST-SKU-A|UNLOADED-SKU|>7,654<|>87<|loc-placeholder/);
 }
 select(first);await tick();assertLoading(first);
 succeed(await pendingDetail(first,data(first,'TEST-SKU-A',87)),first,'TEST-SKU-A',87);await tick();
 const ready=app.html();
 assert.ok(ready.includes(first.locationCode));
 for(const value of ['第 1 排','第 1 列','第 1 层','>87<','TEST-SKU-A','2030.01.01 10:00:00'])assert.ok(ready.includes(value),value);
 assert.match(ready.replace(/<[^>]+>/g,' ').replace(/\s+/g,' '),/SKU 1\b/);
 select(second);await tick();assertLoading(second);
 const late=await pendingDetail(second,data(second,'LATE-SKU',7654));
 select(last);await tick();assertLoading(last);assert.ok(!app.html().includes(second.locationCode));
 succeed(late,second,'LATE-SKU',7654);await tick();assertLoading(last);
 const failed=await pendingDetail(last,data(last,'UNLOADED-SKU',49));
 app.window.twinInventoryResponse({requestId:failed.requestId,ok:false,status:503});await tick();
 assert.match(app.html(),/503|读取失败|暂不可用/);
 assert.ok(app.html().includes(last.locationCode));assert.ok(app.html().includes(last.locationId));
 assertCachedLastError();
 assert.deepEqual(app.commands.filter(c=>c.operation==='detail').map(c=>c.locationId),[first,second,last].map(b=>b.locationId));
 app.click({action:'inventory-live-retry-detail',id:last.locationId});await tick();assertLoading(last);
 const retry=await pendingDetail(last);assert.notEqual(retry.requestId,failed.requestId);
 succeed(retry,last,'RECOVERED-SKU',36);await tick();
 assert.match(app.html(),/RECOVERED-SKU/);assert.match(app.html(),/>36</);
 assert.doesNotMatch(app.html(),/LATE-SKU|TEST-SKU-A|正在读取库位明细/);
});

test('an initial hidden scene snapshot preloads the selected rack before any warehouse summary',async()=>{
 const app=boot({productionEntry:true});
 app.window.twinSetVisibility(false,true);
 await new Promise(resolve=>setImmediate(resolve));
 assert.equal(app.commands.filter(c=>c.action==='inventoryApi').length,0);
 const writes=app.window.twinGetPerformance().domWrites;
 app.window.twinReceive({equipment:[],facilities:[],selection:{kind:'rack',id:'RACK-8001',
  inventory:{mappingStatus:'mapped',locationId:'8001',locationCode:'TEST-R-01'}}});
 await new Promise(resolve=>setImmediate(resolve));
 assert.deepEqual(app.commands.filter(c=>c.action==='inventoryApi').map(c=>c.operation).sort(),['locationSnapshot','sceneSync']);
 const snapshot=app.commands.find(c=>c.operation==='locationSnapshot');
 assert.equal(snapshot.locationId,'8001');
 const {inventory,...source}=overviewResponse;
 app.window.twinInventoryResponse({requestId:snapshot.requestId,ok:true,status:200,data:{...source,
  location:{location_id:'8001',location_code:'TEST-R-01',inventory:{...inventory,inventory_record_count:1,sku_count:1}}}});
 await new Promise(resolve=>setImmediate(resolve));app.advance(5000);await new Promise(resolve=>setImmediate(resolve));
 assert.deepEqual(app.commands.filter(c=>c.action==='inventoryApi').map(c=>c.operation).sort(),['detail','locationSnapshot','sceneSync']);
 assert.equal(app.commands.find(c=>c.operation==='detail').locationId,'8001');
 assert.equal(app.window.twinGetPerformance().domWrites,writes);
 assert.equal(app.window.twinGetPerformance().visible,false);
});

async function replyToSummary(app,warehouseId){
 const tick=()=>new Promise(resolve=>setImmediate(resolve));
 await tick();app.advance(5000);await tick();
 const cmd=app.commands.filter(c=>c.operation==='summary').at(-1);
 assert.ok(cmd,'summary request exists');
 app.window.twinInventoryResponse({requestId:cmd.requestId,status:200,ok:true,data:{...overviewResponse,warehouse_id:warehouseId}});
 await tick();
}

test('MPR scene shows sync progress with the roof closed and retains the last matched count on rate limit',async()=>{
 const app=boot({productionEntry:true,search:'?liveInventory=1&warehouseId=66',clockEpoch:Date.UTC(2026,11,4)});
 app.window.twinReceive({equipment:[],facilities:[]});
 await replyToSummary(app,'66');
 app.window.twinNavigate('scene');
 const requests=()=>app.commands.filter(c=>c.operation==='sceneSync');
 assert.match(app.html(),/正在同步场景库存/);
 assert.equal(requests().length,1);
 assert.equal(requests()[0].warehouseId,'66');
 app.window.twinInventoryResponse({requestId:requests()[0].requestId,ok:true,status:200,
  data:{warehouse_id:'66',row_count:744535,mapped_count:44,rack_mapped_count:1200,rack_occupied_count:603}});
 await new Promise(resolve=>setImmediate(resolve));
 const status=()=>app.elements['scene-inventory-progress'].textContent;
 assert.equal(status(),'已读取 744,535 个库位，已匹配 44 个地堆区、1,200 个货架库位（有货 603 个）');
 app.window.twinNavigate('overview');app.click({action:'inventory-summary-refresh'});
 await replyToSummary(app,'66');app.window.twinNavigate('scene');
 assert.match(app.html(),/正在同步 · 上次已读取/);
 app.window.twinInventoryResponse({requestId:requests()[1].requestId,ok:false,status:429});
 await new Promise(resolve=>setImmediate(resolve));
 assert.equal(status(),'刷新受限 · 上次已读取 744,535 个库位，已匹配 44 个地堆区、1,200 个货架库位（有货 603 个）');
});

test('MPR keeps a first-load timeout visible until an explicit overview refresh',async()=>{
 const app=boot({productionEntry:true,search:'?liveInventory=1&warehouseId=66',clockEpoch:Date.UTC(2026,11,4)});
 app.window.twinReceive({equipment:[],facilities:[]});
 await replyToSummary(app,'66');
 app.window.twinNavigate('scene');
 const reads=()=>app.commands.filter(c=>c.operation==='sceneSync');
 app.window.twinInventoryResponse({requestId:reads()[0].requestId,ok:false,status:504});
 await new Promise(resolve=>setImmediate(resolve));
 const status=()=>app.elements['scene-inventory-progress'].textContent;
 assert.equal(status(),'库位接口超时 · 尚未取得场景库存');
 app.advance(11*60000);
 assert.equal(reads().length,1);
 app.window.twinNavigate('overview');app.click({action:'inventory-summary-refresh'});
 await replyToSummary(app,'66');app.window.twinNavigate('scene');
 assert.equal(reads().length,2);
 assert.match(app.html(),/正在同步场景库存/);
 app.window.twinInventoryResponse({requestId:reads()[1].requestId,ok:true,status:200,
  data:{warehouse_id:'66',row_count:744535,mapped_count:44}});
 await new Promise(resolve=>setImmediate(resolve));
 assert.equal(status(),'已读取 744,535 个库位，已匹配 44 个地堆区');
});

test('GHS sync starts with the panel collapsed and shows the actual count only with the roof fully open',async()=>{
 const app=boot({productionEntry:true,clockEpoch:Date.UTC(2026,11,1)});
 const reply=(cmd,data)=>app.window.twinInventoryResponse({requestId:cmd.requestId,ok:true,status:200,data});
 app.window.twinSetVisibility(false,true);
 app.window.twinReceive({equipment:[],facilities:[]});
 const reads=()=>app.commands.filter(c=>c.operation==='sceneSync');
 assert.equal(reads().length,1);
 await new Promise(resolve=>setImmediate(resolve));
 const summary=app.commands.find(c=>c.operation==='summary');
 assert.ok(summary,'the default overview starts reading even while collapsed');
 reply(summary,overviewResponse);await new Promise(resolve=>setImmediate(resolve));
 assert.equal(app.window.twinGetPerformance().visible,false);
 app.window.twinNavigate('scene');app.window.twinSetVisibility(true);
 assert.match(app.html(),/屋顶已关闭/);assert.doesNotMatch(app.html(),/scene-inventory-progress/);
 app.window.twinSceneControls({roofClosed:false,roofOpening:true});
 assert.doesNotMatch(app.html(),/scene-inventory-progress/);
 app.window.twinSceneControls({roofClosed:false,roofOpening:false});
 assert.match(app.html(),/正在同步场景库存/);
 const writes=app.window.twinGetPerformance().domWrites;
 reply(reads()[0],{warehouse_id:'108',row_count:91106,mapped_count:31000});await new Promise(resolve=>setImmediate(resolve));
 const displayed=()=>app.elements['scene-inventory-progress'].textContent;
 assert.equal(displayed(),'已读取 91,106 个库位');assert.equal(app.window.twinGetPerformance().domWrites,writes);
 app.window.twinReceive({equipment:[],facilities:[]});assert.equal(reads().length,1);
 app.window.twinNavigate('overview');app.click({action:'inventory-summary-refresh'});
 await replyToSummary(app,'108');assert.equal(reads().length,2);
 assert.equal(reads()[1].refresh,true);
 app.window.twinNavigate('inventory');
 assert.doesNotMatch(app.html(),/data-action="inventory-summary-refresh"|data-action="inventory-live-refresh"/);
 app.window.twinNavigate('scene');
 app.window.twinInventoryResponse({requestId:reads()[1].requestId,ok:false,status:503});await new Promise(resolve=>setImmediate(resolve));
 assert.match(displayed(),/同步失败 · 上次已读取 91,106 个库位/);
 app.windowListeners.pagehide();assert.equal(app.window.GHSLiveInventory.sceneSyncStatus().running,false);
 app.windowListeners.pageshow();app.advance(11*60000);
 assert.equal(reads().length,2);
});

const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');
const settle=()=>new Promise(resolve=>setImmediate(resolve));
const stock=(quantity,records=1)=>({quantity,available_quantity:quantity,allocation_quantity:0,freeze_quantity:0,
 wait_move_in_quantity:0,wait_move_out_quantity:0,inventory_record_count:records,sku_count:records,
 inventory_updated_at_utc8:'2026-12-07T18:00:00+08:00'});

async function setup(warehouseId){
 const app=boot({productionEntry:true,search:'?liveInventory=1&warehouseId='+warehouseId,clockEpoch:1796640000000});
 const source={warehouse_id:warehouseId,source_mode:'adb',source_read_at_utc:'2026-12-07T10:00:00Z',
  freshness_status:'unverified',complete_through_utc:null};
 const row={location_id:'4078851',location_code:'CACHED-'+warehouseId,warehouse_id:warehouseId,
  location_row:3,location_col:1,location_layer:1,warehouse_area_id:'513',inventory:stock(12)};
 const reply=(command,data)=>{
  assert.ok(command,'expected native command');
  app.window.twinInventoryResponse({requestId:command.requestId,ok:true,status:200,data});
 };
 app.window.twinReceive({equipment:[],facilities:[]});await settle();
 reply(app.commands.find(c=>c.operation==='summary'),{...source,inventory:{...stock(12),location_count:2,
  stocked_location_count:1,empty_location_count:1,unverified_location_count:0}});await settle();
 return {app,source,row,reply};
}

function assertLoading(app,row){
 const html=app.html();
 assert.ok(html.includes(row.location_code));assert.ok(html.includes(row.location_id));
 assert.match(html,/data-read-state="loading"/);assert.match(html,/loc-placeholder/);
 assert.match(html,/正在读取库位明细/);
 for(const label of ['空间坐标','件数','SKU 计数','可用库存','库存更新时间'])assert.ok(html.includes(label),label);
 assert.doesNotMatch(html,/第 3 排|>12<|REAL-SKU|本次查询无库存明细|无库存记录/);
}

for(const warehouseId of ['108','66']){
 test('warehouse '+warehouseId+' keeps listed location details loading until complete and preserves cached values on failure',async()=>{
  const {app,source,row,reply}=await setup(warehouseId);
  const empty={...row,location_id:'4078852',location_code:'EMPTY-'+warehouseId,inventory:stock(0,0)};
  app.window.twinNavigate('inventory');await settle();
  reply(app.commands.find(c=>c.operation==='page'),{...source,locations:[row,empty],next_after_location_id:null});await settle();
  app.click({action:'inventory-location',id:row.location_id,code:row.location_code});
  assertLoading(app,row);
  await settle();app.advance(5000);await settle();
  const first=app.commands.find(c=>c.operation==='detail');assert.ok(first);
  app.window.twinInventoryResponse({requestId:first.requestId,ok:false,status:503,error:'unavailable'});await settle();
  assert.match(app.html(),/第 3 排/);assert.match(app.html(),/>12</);
  assert.match(app.html(),/读取失败|暂不可用/);assert.doesNotMatch(app.html(),/loc-placeholder|本次查询无库存明细/);
  app.click({action:'inventory-live-retry-detail',id:row.location_id});await settle();
  assertLoading(app,row);app.advance(5000);await settle();
  const retry=app.commands.filter(c=>c.operation==='detail').at(-1);assert.notEqual(retry.requestId,first.requestId);
  const item={...stock(13),inventory_item_id:'9007199254740993',sku:'REAL-SKU-'+warehouseId,updated_at_utc8:null};
  reply(retry,{...source,source_read_at_utc:'2026-12-07T10:01:00Z',inventory:{...row,...stock(13),items:[item]}});await settle();
  assert.match(app.html(),/>13</);assert.match(app.html(),new RegExp('REAL-SKU-'+warehouseId));
  assert.doesNotMatch(app.html(),/正在读取|loc-placeholder|>12</);
  app.click({action:'back'});await settle();
  const before=app.commands.filter(c=>c.operation==='detail').length;
  app.click({action:'inventory-location',id:empty.location_id,code:empty.location_code});await settle();
  app.advance(5000);await settle();
  assert.match(app.html(),/空货位详情|无库存记录/);
  assert.equal(app.commands.filter(c=>c.operation==='detail').length,before,'zero inventory records need no detail HTTP');
 });

 test('warehouse '+warehouseId+' warms a scene-picked location from the native snapshot but waits for complete detail to display it',async()=>{
  const {app,source,row,reply}=await setup(warehouseId);
  app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'rack',id:'RACK-CACHED',inventory:{
   mappingStatus:'mapped',warehouseId,locationId:row.location_id,locationCode:row.location_code}}});await settle();
  const snapshot=app.commands.find(c=>c.operation==='locationSnapshot');assert.ok(snapshot);
  assert.equal(snapshot.locationId,row.location_id);
  reply(snapshot,{...source,location:row});await settle();
  assert.equal(app.window.GHSLiveInventory.cachedLocation(row.location_id).location.quantity,12);
  assertLoading(app,row);
  assert.equal(app.commands.filter(c=>c.operation==='page').length,0);
  app.advance(5000);await settle();
  const command=app.commands.find(c=>c.operation==='detail');assert.equal(command.locationId,row.location_id);
  reply(command,{...source,inventory:{...row,...stock(12),items:[{...stock(12),
   inventory_item_id:'9007199254740993',sku:'REAL-SKU-'+warehouseId,updated_at_utc8:null}]}});await settle();
  assert.match(app.html(),/第 3 排/);assert.match(app.html(),/>12</);
  assert.match(app.html(),new RegExp('REAL-SKU-'+warehouseId));
  assert.doesNotMatch(app.html(),/loc-placeholder|正在读取|本次查询无库存明细|无库存记录/);
 });
}

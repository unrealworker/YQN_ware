const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');
const tick=()=>new Promise(resolve=>setImmediate(resolve));

async function scene(warehouseId){
 const app=boot({productionEntry:true,search:'?liveInventory=1&warehouseId='+warehouseId,clockEpoch:Date.parse('2026-12-08T01:00:00Z')});
 const source={warehouse_id:warehouseId,source_mode:'adb',source_read_at_utc:'2026-12-08T00:59:00Z',
  freshness_status:'unverified',complete_through_utc:null};
 const stock=(quantity,records)=>({quantity,available_quantity:quantity,allocation_quantity:0,freeze_quantity:0,
  wait_move_in_quantity:0,wait_move_out_quantity:0,inventory_record_count:records,sku_count:records,
  inventory_updated_at_utc8:null});
 const reply=(command,data)=>app.window.twinInventoryResponse({requestId:command.requestId,ok:true,status:200,data});
 app.window.twinReceive({equipment:[],facilities:[]});await tick();
 const summary=app.commands.find(c=>c.operation==='summary');assert.ok(summary);
 reply(summary,{...source,inventory:{...stock(12,1),location_count:2,stocked_location_count:1,empty_location_count:1,unverified_location_count:0}});
 const sync=app.commands.find(c=>c.operation==='sceneSync');assert.ok(sync);
 reply(sync,{warehouse_id:warehouseId,row_count:2,mapped_count:2,from_cache:true});await tick();
 const picks=[];
 function pick(id,code){
  picks.push(id);
  app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'rack',id:'SCENE-'+id,
   inventory:{warehouseId,mappingStatus:'mapped',locationId:id,locationCode:code}}});
 }
 const row=(id,code,quantity,records)=>({warehouse_id:warehouseId,location_id:id,location_code:code,
  location_row:3,location_col:1,location_layer:1,warehouse_area_id:'450',inventory:stock(quantity,records)});
 return {app,source,stock,reply,pick,picks,row};
}

for(const warehouseId of ['108','66']){
 test('first scene pick of uncached empty location completes from native snapshot in warehouse '+warehouseId,async()=>{
  const {app,source,reply,pick,picks,row}=await scene(warehouseId);
  const id='4670524',code=warehouseId==='108'?'GHS-EMPTY-4670524':'MPR-EMPTY-4670524';
  assert.equal(app.window.GHSLiveInventory.cachedLocation(id),undefined);
  assert.equal(app.commands.filter(c=>c.operation==='page').length,0);
  pick(id,code);await tick();
  const snapshot=app.commands.find(c=>c.operation==='locationSnapshot'&&c.locationId===id);assert.ok(snapshot);
  assert.equal(app.commands.filter(c=>c.operation==='detail').length,0);
  reply(snapshot,{...source,location:row(id,code,null,0)});await tick();
  assert.equal(picks.length,1,'one scene click must suffice');
  assert.match(app.html(),/空货位详情/);assert.match(app.html(),/无库存记录/);
  assert.match(app.html(),new RegExp(code));
  assert.doesNotMatch(app.html(),/data-read-state="loading"|data-read-state="error"|loc-placeholder|正在读取|读取失败/);
  assert.equal(app.window.GHSLiveInventory.cachedLocation(id).itemsStatus,'ready');
  app.advance(10000);await tick();
  assert.equal(app.commands.filter(c=>c.operation==='detail').length,0,'no delayed detail request may escape after cache proves zero records');
 });

 test('first occupied scene pick preserves loading skeleton until its SKU details finish in warehouse '+warehouseId,async()=>{
  const {app,source,reply,pick,row,stock}=await scene(warehouseId);
  const id='4078851',code=warehouseId==='108'?'GHS-R01-03-01':'MPR-R01-03-01';
  pick(id,code);await tick();
  const snapshot=app.commands.find(c=>c.operation==='locationSnapshot'&&c.locationId===id);assert.ok(snapshot);
  assert.equal(app.commands.filter(c=>c.operation==='detail').length,0);
  reply(snapshot,{...source,location:row(id,code,12,1)});await tick();
  assert.match(app.html(),new RegExp(code));assert.match(app.html(),/data-read-state="loading"/);
  assert.match(app.html(),/正在读取库位明细/);assert.match(app.html(),/loc-placeholder/);
  assert.doesNotMatch(app.html(),/>12<|第 3 排|无库存记录|缓存数据/);
  app.advance(5000);await tick();
  const detail=app.commands.find(c=>c.operation==='detail'&&c.locationId===id);assert.ok(detail);
  assert.equal(app.commands.filter(c=>c.operation==='detail').length,1);
  assert.match(app.html(),/data-read-state="loading"/);assert.match(app.html(),/loc-placeholder/);
  reply(detail,{...source,inventory:{...row(id,code,12,1),...stock(12,1),items:[{
   inventory_item_id:'7707733',sku:'CACHED-BASICS-TEST-SKU',updated_at_utc8:null,
   quantity:12,available_quantity:12,allocation_quantity:0,freeze_quantity:0,wait_move_in_quantity:0,wait_move_out_quantity:0}]}});
  await tick();assert.match(app.html(),/CACHED-BASICS-TEST-SKU/);assert.match(app.html(),/>12</);assert.match(app.html(),/第 3 排/);
  assert.doesNotMatch(app.html(),/正在读取|读取失败|loc-placeholder/);
 });
}

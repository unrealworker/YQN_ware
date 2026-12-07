const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');
const settle=()=>new Promise(resolve=>setImmediate(resolve));

for(const warehouseId of ['108','66']){
 test('warehouse '+warehouseId+' filters stock before paging when its first 110 locations are empty',async()=>{
  const app=boot({productionEntry:true,search:'?liveInventory=1&warehouseId='+warehouseId});
  const source={warehouse_id:warehouseId,source_mode:'adb',source_read_at_utc:'2026-12-07T08:00:00Z',
   freshness_status:'unverified',complete_through_utc:null};
  const stock=quantity=>({quantity,available_quantity:quantity,allocation_quantity:0,freeze_quantity:0,
   wait_move_in_quantity:0,wait_move_out_quantity:0,inventory_record_count:quantity===0?0:1,
   sku_count:quantity===0?0:1,inventory_updated_at_utc8:null});
  const locations=Array.from({length:142},(_,i)=>{
   const id=i+1,state=id<=110||id>136?'empty':id===136?'unknown':'occupied';
   return {state,row:{location_id:String(id),location_code:state.toUpperCase()+'-'+id,
    inventory:stock(state==='occupied'?1:state==='empty'?0:null)}};
  });
  const reply=(command,data)=>app.window.twinInventoryResponse({requestId:command.requestId,ok:true,status:200,data});
  const pages=()=>app.commands.filter(c=>c.operation==='page');
  function replyPage(command){
   const matches=locations.filter(({state,row})=>Number(row.location_id)>Number(command.cursor)&&
    (!command.stateFilter||command.stateFilter==='all'||state===command.stateFilter));
   const rows=matches.slice(0,command.limit).map(r=>r.row);
   reply(command,{...source,locations:rows,next_after_location_id:matches.length>rows.length?rows.at(-1).location_id:null});
  }
  app.window.twinReceive({equipment:[],facilities:[]});await settle();
  const summary=app.commands.find(c=>c.operation==='summary');assert.ok(summary);
  reply(summary,{...source,inventory:{...stock(25),location_count:142,stocked_location_count:25,
   empty_location_count:116,unverified_location_count:1}});await settle();
  app.window.twinNavigate('inventory');await settle();
  replyPage(pages().at(-1));await settle();
  assert.match(app.html(),/EMPTY-1</);assert.doesNotMatch(app.html(),/OCCUPIED-111</);

  app.click({action:'inventory-state',value:'occupied'});await settle();
  const filtered=pages().at(-1);
  assert.equal(filtered.stateFilter,'occupied');assert.equal(filtered.cursor,'0');
  replyPage(filtered);await settle();
  assert.match(app.html(),/OCCUPIED-111</);assert.match(app.html(),/OCCUPIED-130</);
  assert.doesNotMatch(app.html(),/EMPTY-1<|本页没有符合条件/);
  assert.equal((app.html().match(/data-action="inventory-location"/g)||[]).length,20);

  app.click({action:'page',scope:'inventory',value:'2'});await settle();
  assert.match(app.html(),/OCCUPIED-131</);assert.match(app.html(),/OCCUPIED-135</);
  assert.doesNotMatch(app.html(),/OCCUPIED-111</);
  assert.equal((app.html().match(/data-action="inventory-location"/g)||[]).length,5);
  assert.match(app.html(),/data-value="3" disabled/);
  app.click({action:'inventory-state',value:'unknown'});await settle();
  assert.equal(pages().at(-1).stateFilter,'unknown');replyPage(pages().at(-1));await settle();
  assert.match(app.html(),/UNKNOWN-136</);assert.equal(app.window.twinState.filters.inventory.page,1);

  app.click({action:'inventory-state',value:'all'});await settle();
  assert.match(app.html(),/EMPTY-1</);assert.doesNotMatch(app.html(),/UNKNOWN-136</);
  assert.equal(app.commands.filter(c=>c.operation==='summary').length,1);
  assert.equal(app.commands.filter(c=>c.operation==='sceneSync').length,1);
 });
}

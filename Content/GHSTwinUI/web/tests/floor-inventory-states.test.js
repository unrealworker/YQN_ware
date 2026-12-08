const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');
const tick=()=>new Promise(resolve=>setImmediate(resolve));

function setup(){
 const app=boot({productionEntry:true,clockEpoch:Date.UTC(2040,5,3),search:'?liveInventory=1&warehouseId=108'});
 const zones={};const instances={};
 for(const [n,zone] of ['TEST-A','TEST-B','TEST-C'].entries()){
  zones[zone]={locationId:String(8001+n),palletCount:12+n};
  for(const sequence of ['01','02'])instances[zone+sequence]={zoneCode:zone,sequence};
 }
 app.window.GHSFloorZones={schemaVersion:1,zones,instances};
 const select=(zone,sequence='01')=>{const cadId=zone+sequence;app.window.twinSelect({connected:true,equipment:[],facilities:[],
  selection:{id:'MATERIAL:'+cadId,kind:'material',cadId}});};
 const requests=()=>app.commands.filter(c=>c.operation==='detail');
 async function latest(zone){
  for(let i=0;i<5&&requests().at(-1)?.locationId!==zones[zone].locationId;i++){await tick();app.advance(5000);}
  const cmd=requests().at(-1);assert.equal(cmd?.locationId,zones[zone].locationId);assert.equal(cmd.warehouseId,'108');return cmd;
 }
 const reply=async(cmd,data,status=200)=>{app.window.twinInventoryResponse({requestId:cmd.requestId,ok:status===200,status,data});await tick();};
 function data(zone,sku,qty){
  const amounts={quantity:qty||null,available_quantity:qty||null,allocation_quantity:qty?0:null,freeze_quantity:qty?0:null,wait_move_in_quantity:qty?0:null,wait_move_out_quantity:qty?0:null};
  return {warehouse_id:'108',source_mode:'adb',source_read_at_utc:'2040-06-03T05:00:00Z',freshness_status:'unverified',complete_through_utc:null,
   inventory:{...amounts,location_id:zones[zone].locationId,location_code:zone,warehouse_area_id:'513',
    inventory_record_count:qty?1:0,sku_count:qty?1:0,inventory_updated_at_utc8:qty?'2040-06-01T09:00:00+08:00':null,
    items:qty?[{...amounts,sku,inventory_item_id:'12345',updated_at_utc8:'2040-06-01T09:00:00+08:00'}]:[]}};
 }
 async function cache(result){
  await tick();
  const {inventory,...source}=result;
  const {items,location_id,location_code,warehouse_area_id,...stock}=inventory;
  const command=app.commands.filter(c=>c.operation==='locationSnapshot'&&c.locationId===location_id).at(-1);
  assert.ok(command,'the first scene selection reads its native snapshot');
  assert.equal(command.warehouseId,'108');
  await reply(command,{...source,location:{location_id,location_code,warehouse_area_id,inventory:stock}});
 }
 const text=()=>app.html().replace(/<[^>]+>/g,' ').replace(/\s+/g,' ');
 return {app,zones,select,requests,latest,reply,data,cache,text};
}

test('floor detail follows the selected pallet within a zone, rejects late zones, and retries as an empty zone',async()=>{
 const {app,zones,select,requests,latest,reply,data,cache,text}=setup();
 select('TEST-A');await cache(data('TEST-A','TEST-APPLE',734));const first=await latest('TEST-A');select('TEST-A','02');
 assert.match(app.html(),/data-read-state="loading"/);
 assert.ok(text().includes('TEST-A'));assert.match(text(),/02/);assert.match(text(),/读取/);
 assert.equal(requests().length,1);
 await reply(first,data('TEST-A','TEST-APPLE',734));
 assert.match(app.html(),/data-read-state="ready"/);
 assert.match(text(),/734/);assert.match(text(),/TEST-APPLE/);assert.match(text(),/02/);
 assert.match(text(),/全区/);assert.match(text(),/未提供/);
 select('TEST-A');await tick();assert.match(text(),/01/);assert.equal(requests().length,1);

 select('TEST-B');await cache(data('TEST-B','LATE-PLUM',938));const late=await latest('TEST-B');select('TEST-C','02');await tick();
 assert.match(text(),/TEST-C/);assert.doesNotMatch(text(),/TEST-APPLE|734|TEST-A/);
 await reply(late,data('TEST-B','LATE-PLUM',938));assert.doesNotMatch(text(),/LATE-PLUM|938|TEST-B/);
 await cache(data('TEST-C','UNLOADED-SKU',1));
 const failed=await latest('TEST-C');await reply(failed,{detail:{code:'test_unavailable'}},503);
 assert.match(app.html(),/data-read-state="error"/);
 assert.match(text(),/失败|暂不可用/);assert.match(text(),/TEST-C/);assert.doesNotMatch(text(),/无库存记录|LATE-PLUM|TEST-APPLE/);
 assert.match(app.html(),/data-action="inventory-floor-retry"/);
 app.click({action:'inventory-floor-retry'});await tick();app.advance(5000);await tick();
 assert.match(app.html(),/data-read-state="loading"/);
 const recovered=requests().at(-1);assert.equal(recovered.locationId,zones['TEST-C'].locationId);assert.notEqual(recovered.requestId,failed.requestId);
 await reply(recovered,data('TEST-C',null,0));
 assert.match(app.html(),/data-read-state="ready"/);
 assert.match(text(),/无库存|暂无库存|没有库存|空货位|无货/);assert.doesNotMatch(text(),/全区有货|LATE-PLUM|TEST-APPLE/);
 assert.deepEqual(requests().map(c=>c.locationId),['8001','8002','8003','8003']);
});

test('collapsed floor selection completes its code lookup and detail read before manual expansion',async()=>{
 const {app,zones,select,requests,reply,data,cache,text}=setup();
 const code='TEST-C';
 zones[code].locationId=null;
 app.window.twinSetVisibility(false);
 const writes=app.window.twinGetPerformance().domWrites;
 select(code);await tick();
 const lookup=app.commands.find(c=>c.operation==='lookupLocations');
 assert.equal(lookup?.query,code);
 await reply(lookup,{warehouse_id:'108',locations:[{location_id:'8200',location_code:code}]});
 const result=data(code,'FLOOR-READY',321);result.inventory.location_id='8200';
 await cache(result);
 app.advance(5000);await tick();
 const detail=requests().at(-1);assert.equal(detail?.locationId,'8200');
 await reply(detail,result);
 assert.equal(app.window.twinGetPerformance().domWrites,writes);
 assert.equal(app.window.twinGetPerformance().visible,false);
 app.window.twinSetVisibility(true);await tick();
 assert.match(app.html(),/data-read-state="ready"/);assert.match(text(),/FLOOR-READY/);
 assert.equal(requests().length,1);
});

test('retry resolves an unbound floor code again after ambiguous candidates or a mismatched detail',async()=>{
 const {app,zones,select,requests,reply,data,cache,text}=setup();
 const code='TEST-A';
 zones[code].locationId=null;
 const lookups=()=>app.commands.filter(c=>c.operation==='lookupLocations');
 const resolveCandidates=async(ids)=>{
  const lookup=lookups().at(-1);
  assert.equal(lookup.query,code);
  await reply(lookup,{warehouse_id:'108',locations:ids.map(id=>({location_id:id,location_code:code}))});
 };
 const retry=async()=>{
  assert.match(app.html(),/data-read-state="error"/);
  assert.match(app.html(),/data-action="inventory-floor-retry"/);
  app.click({action:'inventory-floor-retry'});
  await tick();
  assert.match(app.html(),/data-read-state="loading"/);
 };
 const nextDetail=async id=>{
  for(let i=0;i<5&&requests().at(-1)?.locationId!==id;i++){app.advance(5000);await tick();}
  const cmd=requests().at(-1);
  assert.equal(cmd?.locationId,id);
  return cmd;
 };
 select(code);await tick();await resolveCandidates(['8100','8101']);
 assert.match(app.html(),/没有唯一匹配/);assert.deepEqual(requests(),[]);
 await retry();await resolveCandidates(['8110']);
 const wrong=data(code,'STALE-PLUM',993);
 Object.assign(wrong.inventory,{location_id:'8110',location_code:'OTHER-ZONE'});
 await cache(wrong);
 await reply(await nextDetail('8110'),wrong);
 assert.match(app.html(),/不一致/);assert.doesNotMatch(text(),/STALE-PLUM|993/);
 await retry();await resolveCandidates(['8111']);
 const correct=data(code,'FRESH-PEAR',549);
 correct.inventory.location_id='8111';
 await cache(correct);
 await reply(await nextDetail('8111'),correct);
 assert.match(app.html(),/data-read-state="ready"/);
 assert.match(text(),/FRESH-PEAR/);assert.match(text(),/549/);
 assert.doesNotMatch(text(),/OTHER-ZONE|STALE-PLUM|993/);
 assert.equal(new Set(lookups().map(c=>c.requestId)).size,3);
 assert.deepEqual(requests().map(c=>c.locationId),['8110','8111']);
});

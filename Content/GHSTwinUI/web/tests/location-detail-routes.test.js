const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');

const tick=()=>new Promise(resolve=>setImmediate(resolve));
const source={mode:'api',sourceMode:'adb',readAt:'2030-01-02T01:00:00Z'};
function inventoryApp(warehouseId,rows,lookup=[]){
 const app=boot({productionEntry:true,search:'?liveInventory=1&warehouseId='+warehouseId});
 const reads=[],pageReads=[];
 app.window.twinReceive({equipment:[],facilities:[]});
 app.window.TwinInventory.setLiveClient({
  warehouseId,
  summary:async()=>({summary:{locationCount:rows.length},source}),
  page:async(cursor,limit,options)=>{
   const state=options.stateFilter||'all';pageReads.push({cursor,limit,state});
   return {rows:rows.filter(row=>state==='all'||row.state===state),nextCursor:null,source};
  },
  lookupLocations:async()=>lookup,
  detail:(id,options)=>new Promise((resolve,reject)=>reads.push({id,options,resolve,reject}))
 });
 app.window.twinNavigate('inventory');
 return {app,reads,pageReads};
}
function clickButton(app,action,id){
 const buttons=[...app.html().matchAll(/<button\b([^>]*)>/g)].map(match=>
  Object.fromEntries([...match[1].matchAll(/data-([a-z]+)="([^"]*)"/g)].map(([,key,value])=>[key,value])));
 const matches=buttons.filter(button=>button.action===action && (!id||button.id===id));
 assert.equal(matches.length,1,'expected one '+action+' button for '+(id||'this detail'));
 app.click(matches[0]);
}
function loading(app,id,code){
 const html=app.html();
 assert.ok(html.includes(id));
 if(code)assert.ok(html.includes(code));
 for(const label of ['正在读取库位明细','空间坐标','可用库存','库存更新时间'])assert.ok(html.includes(label),label);
 assert.match(html,/loc-placeholder/);
 assert.doesNotMatch(html,/场景构件|场景匹配|>6,543<|undefined/);
}
function record(id,code,warehouseId,empty=false){
 return {mappingStatus:'mapped',source,location:{id,code,warehouseId,state:empty?'empty':'occupied',
  fields:{location_row:7,location_col:3,location_layer:1},totals:{quantity:empty?0:6543},
  items:[],skuCount:0,recordCount:0}};
}

test('rapid scene picks while collapsed read only the latest queued rack and reuse it on expansion',async()=>{
 const {app,reads}=inventoryApp('108',[]);
 await tick();
 app.window.twinSetVisibility(false);
 const writes=app.window.twinGetPerformance().domWrites;
 function pick(id){
  app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'rack',id:'RACK-'+id,
   inventory:{mappingStatus:'mapped',locationId:id,locationCode:'CODE-'+id}}});
 }
 app.window.twinSelect({equipment:[],facilities:[],selection:{kind:'rack',id:'RACK-INCOMPLETE',
  inventory:{mappingStatus:'mapped',locationId:'9999'}}});
 await tick();
 assert.equal(reads.length,0,'incomplete rack bindings display an unmatched location and need no read');
 pick('9001');await tick();
 pick('9002');pick('9003');await tick();
 assert.deepEqual(reads.map(r=>r.id),['9001']);
 reads[0].resolve(record('9001','CODE-9001','108'));await tick();
 assert.deepEqual(reads.map(r=>r.id),['9001','9003']);
 reads[1].resolve(record('9003','CODE-9003','108'));await tick();
 assert.equal(app.window.twinGetPerformance().domWrites,writes);
 assert.equal(app.window.twinGetPerformance().visible,false);
 app.window.twinSetVisibility(true);await tick();
 assert.match(app.html(),/CODE-9003/);assert.match(app.html(),/>6,543</);
 assert.doesNotMatch(app.html(),/CODE-9001|CODE-9002|loc-placeholder/);
 assert.equal(reads.length,2);
});

for(const [warehouseId,code] of [['108','GHS-TMP-GA-01-03'],['66','MPR-TMP-03']]){
 test('filtered inventory row keeps its identity through loading, retry and empty detail in warehouse '+warehouseId,async()=>{
  const id='4100017';
  const {app,reads,pageReads}=inventoryApp(warehouseId,[{id,code,state:'empty',quantity:0,skuCount:4},
   {id:'4100018',code:'OCCUPIED-OTHER',state:'occupied',quantity:5,skuCount:1}]);
  await tick();
  app.click({action:'inventory-state',value:'empty'});
  assert.match(app.html(),/正在读取库位列表/);
  await tick();
  assert.deepEqual(pageReads,[{cursor:'0',limit:100,state:'all'},{cursor:'0',limit:100,state:'empty'}]);
  assert.doesNotMatch(app.html(),/OCCUPIED-OTHER/);
  clickButton(app,'inventory-location',id);
  loading(app,id,code);
  await tick();assert.equal(reads.length,1);assert.equal(reads[0].id,id);
  reads[0].reject({status:503});await tick();
  assert.ok(app.html().includes(code)&&app.html().includes(id));
  assert.match(app.html(),/读取失败|暂不可用/);
  assert.doesNotMatch(app.html(),/loc-placeholder|无库存记录/);
  clickButton(app,'inventory-live-retry-detail',id);
  loading(app,id,code);
  await tick();assert.equal(reads.length,2);assert.equal(reads[1].id,id);assert.ok(!reads[1].options?.refresh);
  reads[1].resolve(record(id,code,warehouseId,true));await tick();
  assert.match(app.html(),/空货位详情/);assert.doesNotMatch(app.html(),/loc-placeholder|场景匹配/);
  clickButton(app,'back');
  assert.match(app.html(),/库位列表/);assert.ok(app.html().includes(code));
  assert.equal(app.window.twinState.filters.inventory.state,'empty');
 });
}

for(const [query,knownCode] of [['GHS-REMOTE','GHS-REMOTE-13'],['4100028','']]){
 test('location search opens the same detail states for '+query,async()=>{
  const id='4100028',code='GHS-REMOTE-13';
  const {app,reads}=inventoryApp('108',[],[{id,code}]);
  await tick();
  app.window.twinSearch(query);
  app.advance(200);await tick();
  clickButton(app,'inventory-location',id);
  loading(app,id,knownCode);
  if(!knownCode)assert.ok(!app.html().includes(code));
  await tick();assert.deepEqual(reads.map(read=>read.id),[id]);
  reads[0].resolve(record(id,code,'108'));await tick();
  assert.ok(app.html().includes(code));assert.match(app.html(),/>6,543</);
  assert.match(app.html(),/第 7 排/);assert.doesNotMatch(app.html(),/loc-placeholder|场景匹配/);
  clickButton(app,'back');assert.equal(app.window.twinState.filters.inventory.query,query);
 });
}

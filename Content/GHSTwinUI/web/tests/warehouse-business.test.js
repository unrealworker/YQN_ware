const test=require('node:test');
const assert=require('node:assert/strict');
const {create}=require('../warehouse-business');
const now=Date.parse('2026-11-30T15:00:00Z');
const ds={dataset_id:'SET-1',warehouse_id:'108',start_ts_ms:now-3600000,end_ts_ms:now};
function harness(replies){
 const calls=[];
 const ui=create({now:()=>now,client:{business:async(op,params)=>{
  calls.push({op,params});const fn=replies[op];assert.ok(fn,op);return fn(params);
 }}});
 return {ui,calls,act:(cmd,value)=>ui.action({cmd,value})};
}
test('MPR order and dataset views reject a different warehouse and expose actual readiness on demand',async()=>{
 const calls=[];
 const ui=create({client:{warehouseId:'66',warehouseCode:'MPR_NJ_US',business:async op=>{
  calls.push(op);
  if(op==='order')return {warehouse_id:'108',order_code:'GHS-HIDDEN',items:[]};
  if(op==='datasets')return {datasets:[ds]};
  return {status:'ok',query_source_ready:false};
 }}});
 await ui.searchOrder('MPR-LOOKUP');
 assert.match(ui.render('orders'),/业务响应与当前查询不一致/);assert.doesNotMatch(ui.render('orders'),/GHS-HIDDEN/);
 await ui.action({cmd:'healthReady'});
 assert.match(ui.render('orders'),/MPR_NJ_US/);assert.match(ui.render('orders'),/可连接/);assert.match(ui.render('orders'),/未就绪/);
 await ui.action({cmd:'datasets'});assert.match(ui.render('trace'),/业务响应与当前查询不一致/);assert.doesNotMatch(ui.render('trace'),/SET-1/);
 assert.deepEqual(calls,['order','healthReady','datasets']);
});
test('order queries use the exact code and UTC window; a changed order clears prior locations',async()=>{
 const {ui,calls,act}=harness({orderLocations:p=>({order_code:p.orderCode,locations:[{location_code:'LOC-OLD'}]}),order:p=>({order_code:p.orderCode,items:[{sku:'<unsafe>'}],observed_events:[]})});
 ui.input('orderCode','OLD');await act('orderLocations');
 ui.input('orderStart','2026-11-30T08:00');ui.input('orderEnd','2026-11-30T08:30');
 await ui.searchOrder('NEW');
 assert.deepEqual(calls[1].params,{orderCode:'NEW',operationStartAt:'2026-11-30T08:00:00.000Z',operationEndAt:'2026-11-30T08:30:00.000Z'});
 assert.match(ui.render('orders'),/&lt;unsafe&gt;/);assert.doesNotMatch(ui.render('orders'),/LOC-OLD|时效与来源/);
});
test('dataset actions use frozen bounds, source order identity and server-issued opaque cursors',async()=>{
 const {ui,act,calls}=harness({datasets:()=>({datasets:[ds],next_cursor:null}),businessOrders:()=>({orders:[{business_type:'picking',order_key:'picking:987',order_id:'987',order_code:'PK-7'}],next_cursor:'opaque+='}),orderActions:()=>({actions:[],observed_action_count:0,segments:[]})});
 await act('datasets');await act('open',ds.dataset_id);await act('next','businessOrders');
 assert.equal(calls.at(-1).params.cursor,'opaque+=');
 await act('orderActivity','picking:987');
 assert.deepEqual(calls.at(-1).params,{datasetId:ds.dataset_id,limit:20,businessType:'picking',startTsMs:ds.start_ts_ms,endTsMs:ds.end_ts_ms,bucketSeconds:900,orderId:'987'});
 ui.input('actionEnd','2026-12-02T00:00');await act('view','orderActions');
 assert.match(ui.render('trace'),/须位于所选数据集/);assert.equal(calls.length,4);
});
test('chunk and quality views require a manifest and selection from the current dataset',async()=>{
 const {ui,act,calls}=harness({datasets:()=>({datasets:[ds]}),businessOrders:()=>({orders:[]}),manifest:()=>({dataset_id:ds.dataset_id,chunks:[{chunk_id:'chunk1'}]}),quality:()=>({status:'ok'}),chunk:()=>[{value:'RECORD-1'}]});
 await act('datasets');await act('open',ds.dataset_id);await act('chunk','bogus');
 assert.equal(calls.length,2);
 await act('view','quality');assert.deepEqual(calls.slice(-2).map(r=>r.op),['manifest','quality']);
 await act('view','manifest');await act('chunk','chunk1');assert.match(ui.render('trace'),/RECORD-1/);
});
test('explicit create and cancel clicks are scoped to the submitted job and never replayed on refresh',async()=>{
 const {ui,act,calls}=harness({createJob:()=>({job_id:'job1',created:true,state:'queued'}),job:()=>({job_id:'job1',state:'queued'}),cancelJob:()=>({job_id:'job1',state:'cancelled'})});
 await act('tab','jobs');ui.render('trace');ui.refresh('trace');assert.equal(calls.length,0);
 ui.input('scene','rev1');ui.input('key','operator-run-1');await act('createJob');await act('job');
 assert.equal(calls[0].params.idempotencyKey,'operator-run-1');
 await act('cancelJob','other');assert.equal(calls.length,2);
 await act('cancelJob','job1');await ui.refresh('trace');
 assert.deepEqual(calls.map(r=>r.op),['createJob','job','cancelJob','job','job']);
});
test('dataset storage errors display the actual service code and no invented orders',async()=>{
 const {ui,act}=harness({datasets:()=>{throw Object.assign(Error(),{code:'simulation_storage_not_ready',status:503});}});
 await act('datasets');assert.match(ui.render('trace'),/HTTP 503.*simulation_storage_not_ready/);
 assert.doesNotMatch(ui.render('trace'),/PK-|读取下一页|北京时间/);
});

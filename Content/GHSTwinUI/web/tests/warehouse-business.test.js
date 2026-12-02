const test=require('node:test');
const assert=require('node:assert/strict');
const {create}=require('../warehouse-business');
const now=Date.parse('2026-11-30T15:00:00Z');
const ds={dataset_id:'SET-1',warehouse_id:'108',start_ts_ms:now-3600000,end_ts_ms:now};
function harness(replies,options={}){
 const calls=[];
 const ui=create({...options,now:()=>now,client:{business:async(op,params)=>{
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
 assert.doesNotMatch(ui.render('trace','<button>本地回放</button>'),/本地回放/);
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
test('choosing an order location shows its own coordinates and returning reuses the matching order',async()=>{
 const rows=[{location_id:'101',location_code:'A',warehouse_area_id:'01'},{location_id:'102',location_code:'B',warehouse_area_id:'02',location_row:2,location_col:3,location_layer:4}];
 const {ui,act,calls}=harness({order:p=>({order_code:p.orderCode,items:[],observed_events:[],inactive_items:[]}),orderLocations:p=>({order_code:p.orderCode,locations:rows})});
 await ui.searchOrder('PK-7');await act('orderLocations');await act('pickOrderLocation','1');
 assert.match(ui.render('orders'),/库区 ID<\/span><strong>02/);assert.match(ui.render('orders'),/2 \/ 3 \/ 4/);
 await act('returnOrder');assert.match(ui.render('orders'),/拣货单详情/);assert.deepEqual(calls.map(c=>c.op),['order','orderLocations']);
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
test('the source switch belongs to the dataset entrance and selected order filters apply on demand',async()=>{
 const {ui,act,calls}=harness({datasets:()=>({datasets:[ds]}),businessOrders:()=>({orders:[]})});
 const source='<div class="tabs"><button>本地回放</button><button>接口记录</button></div>';
 const entry=ui.render('trace',source);
 assert.match(entry,/<h1>业务记录追溯<\/h1><\/header><section[^>]*><div class="tabs">[^]*?已发布数据集[^]*?准备任务<\/button><\/div><\/section>/);
 await act('tab','jobs');assert.doesNotMatch(ui.render('trace',source),/本地回放/);
 await act('tab','datasets');await act('datasets');await act('open',ds.dataset_id);
 assert.doesNotMatch(ui.render('trace',source),/本地回放|数据集时间窗口|订单概况/);
 assert.match(ui.render('trace'),/wb-dataset-summary[^]*SET-1[^]*wb-tabs[^]*业务类型[^]*应用筛选/);
 const before=calls.length;await act('setType','picking');assert.equal(calls.length,before);
 assert.match(ui.render('trace'),/aria-pressed="true" data-action="warehouse-business" data-cmd="setType" data-value="picking"/);
 await act('apply','businessOrders');assert.deepEqual(calls.at(-1).params,{datasetId:ds.dataset_id,limit:20,businessType:'picking'});
 await act('tab','datasets');assert.match(ui.render('trace',source),/本地回放/);
});
test('action table distinguishes an empty UTC interval from observed events and keeps further pages reachable',async()=>{
 const row={occurred_at_utc:'2026-11-30T14:28:33Z',action_type:'picking',order_id:'987',location_code:'LOC-7'};
 const {ui,act}=harness({datasets:()=>({datasets:[ds]}),businessOrders:()=>({orders:[]}),orderActions:p=>p.cursor?{actions:[row],segments:[],totals:{observed_order_ids_with_action:['picking:987']}}:{actions:[],segments:[],next_cursor:'opaque'}});
 await act('datasets');await act('open',ds.dataset_id);await act('view','orderActions');
 assert.match(ui.render('trace'),/行动时间（UTC）[^]*行动类型[^]*源订单 ID[^]*库位[^]*所选窗口无已观察行动/);
 assert.doesNotMatch(ui.render('trace'),/时段统计/);
 await act('next','orderActions');
 assert.match(ui.render('trace'),/<td>2026-11-30T14:28:33Z<\/td><td>拣货<\/td><td>987<\/td><td>LOC-7<\/td>/);
 assert.match(ui.render('trace'),/有行动的订单<\/span><strong>1<\/strong>/);
 assert.doesNotMatch(ui.render('trace'),/所选窗口无已观察行动/);
});
test('action panel expands on entry, respects manual width through filters and restores on exit',async()=>{
 const widths=[];
 const {ui,act}=harness({datasets:()=>({datasets:[ds]}),businessOrders:()=>({orders:[]}),orderActions:()=>({actions:[],segments:[]})},{setActionPanelWide:w=>widths.push(w)});
 await act('datasets');await act('open',ds.dataset_id);assert.equal(ui.actionPanelWide(),false);
 await act('view','orderActions');assert.equal(ui.actionPanelWide(),true);assert.match(ui.render('trace'),/收窄面板/);
 await act('actionWidth');assert.equal(ui.actionPanelWide(),false);assert.match(ui.render('trace'),/展开面板/);
 await act('apply','orderActions');await ui.refresh('trace');assert.deepEqual(widths,[true,false]);
 await act('actionWidth');await act('view','businessOrders');assert.doesNotMatch(ui.render('trace'),/收窄面板|展开面板/);
 await act('view','orderActions');await act('tab','datasets');assert.equal(ui.actionPanelWide(),false);
 assert.deepEqual(widths,[true,false,true,false,true,false]);
});

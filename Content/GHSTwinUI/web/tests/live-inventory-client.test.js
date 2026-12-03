const test = require('node:test');
const assert = require('node:assert/strict');
const {createClient, parse} = require('../live-inventory-client');

const common = {warehouse_id:'108',source_mode:'adb',freshness_status:'unverified',
  source_read_at_utc:'2026-11-30T08:54:23Z',complete_through_utc:null};
const qty = {quantity:8,available_quantity:0,allocation_quantity:0,freeze_quantity:8,
  wait_move_in_quantity:0,wait_move_out_quantity:0};
const stats = {...qty,inventory_record_count:1,sku_count:1,inventory_updated_at_utc8:null};
const summary = {...common,inventory:{...stats,location_count:3,stocked_location_count:1,empty_location_count:2,unverified_location_count:0}};
const row = {location_id:'9223372036854775807',location_code:'GHS-R01-01-01',location_length:2.438,warehouse_area_id:'413'};
const item = {...qty,inventory_item_id:'5',sku:'0007',updated_at_utc8:null};
const detailCommand = {operation:'detail',locationId:row.location_id};
const response = (values=stats, items=[item]) => ({...common,inventory:{...row,...values,items}});

test('adapts WMS totals, source time, signed 64-bit IDs and metre dimensions',()=>{
  const result = parse(detailCommand,response());
  assert.equal(result.source.exportedAt,common.source_read_at_utc);
  assert.equal(result.source.freshnessStatus,'unverified');
  assert.equal(result.location.fields.location_length_m,2.438);
  assert.deepEqual([result.location.id,result.location.state,result.location.items[0].sku],
    [row.location_id,'occupied','0007']);
  assert.equal(result.location.availableQuantity,0);
  assert.equal(parse({operation:'summary'},summary).summary.occupiedCount,1);
  assert.throws(()=>parse(detailCommand,{...response(),warehouse_id:'999'}), /invalid_inventory_response/);
  assert.throws(()=>parse({operation:'detail',locationId:'9'},response()), /invalid_inventory_response/);
  assert.throws(()=>parse({operation:'summary'},{...summary,inventory:{...summary.inventory,empty_location_count:3}}), /invalid_inventory_response/);
});

test('missing quantities and negative balances are unknown unless there are no records',()=>{
  for (const q of [null,-1]) {
    const result = parse(detailCommand,response({...stats,quantity:q,available_quantity:null},[{...item,quantity:q,available_quantity:null}]));
    assert.equal(result.location.state,'unknown');
    assert.equal(result.location.items[0].availableQuantity,null);
    assert.equal(result.location.totals.quantity,q);
  }
  const noRows = Object.fromEntries(Object.keys(qty).map(k=>[k,null]));
  const empty = parse(detailCommand,response({...stats,...noRows,inventory_record_count:0,sku_count:0},[]));
  assert.equal(empty.location.emptyReason,'no_inventory_record');
  assert.equal(empty.location.totals.quantity,0);
  assert.throws(()=>parse(detailCommand,response(stats,[])),/invalid_inventory_response/);
});

test('ODPS inventory preserves source, unknown counts and watermark on summaries, pages and details',()=>{
  const odps={...common,source_mode:'odps',source_partition:'20261201',source_read_at_utc:'2026-12-02T13:34:06.249+00:00'};
  const raw={...summary,...odps,inventory:{...summary.inventory,unverified_location_count:1,location_count:4}};
  const totals=parse({operation:'summary'},raw);
  assert.equal(totals.source.sourceMode,'odps');
  assert.equal(totals.source.completeThrough,null);
  assert.equal(totals.summary.unknownCount,1);
  const list=parse({operation:'page',cursor:'0',limit:1},{...odps,locations:[{...row,inventory:stats}],next_after_location_id:null});
  assert.equal(list.rows[0].id,row.location_id);
  assert.equal(parse(detailCommand,{...response(),...odps}).source.sourceMode,'odps');
  assert.throws(()=>parse({operation:'summary'},{...raw,source_mode:'example'}),/invalid_inventory_response/);
  assert.throws(()=>parse({operation:'summary'},raw,'66'),/invalid_inventory_response/);
});

test('page validates cursor progression, row counts and inclusion of inventory',()=>{
  const command = {operation:'page',cursor:'99',limit:20};
  const page = {...common,locations:[{...row,location_code:null,inventory:stats}],next_after_location_id:row.location_id};
  const result = parse(command,page);
  assert.equal(result.rows[0].code,null);
  assert.equal(result.nextCursor,row.location_id);
  assert.throws(()=>parse(command,{...page,next_after_location_id:'100'}),/invalid_inventory_response/);
  assert.throws(()=>parse({...command,cursor:row.location_id},page),/invalid_inventory_response/);
  assert.throws(()=>parse(command,{...page,locations:[row]}),/invalid_inventory_response/);
  assert.equal(parse(command,{...page,locations:[],next_after_location_id:null}).rows.length,0);
});

function harness(floorZones,warehouseId) {
  let clock = 0, serial = 0;
  const timers = new Map(), sent = [];
  const client = createClient({send:msg=>sent.push(msg),now:()=>clock,floorZones,warehouseId,
    setTimer:(fn,ms)=>{const id=++serial;timers.set(id,{at:clock+ms,fn});return id;},
    clearTimer:id=>timers.delete(id)});
  async function advance(ms){
    const until=clock+ms;
    for (;;) {
      await new Promise(resolve=>setImmediate(resolve));
      const due=[...timers].sort((a,b)=>a[1].at-b[1].at)[0];
      if (!due || due[1].at>until) break;
      clock=due[1].at;timers.delete(due[0]);due[1].fn();
    }
    clock=until;
  }
  const reply=(data,cmd=sent.at(-1))=>client.receive({requestId:cmd.requestId,ok:true,status:200,
    data:cmd.operation==='scenePage'?{source_mode:'adb',...data}:data});
  async function primeSource(){
    const s=client.summary();reply(summary);await s;await advance(5000);sent.length=0;
  }
  return {client,sent,advance,reply,primeSource};
}
test('MPR pins each WMS request to warehouse 66, rejects other warehouses and skips all GHS scene reads',async()=>{
 const {client,sent,advance,reply}=harness(undefined,'66');
 client.startSceneSync();
 assert.deepEqual(await client.lookupLocations('GHS-R'),[]);
 assert.equal(client.sceneSyncStatus().running,false);
 assert.equal(sent.length,0);
 const wrong=client.summary();
 assert.equal(sent[0].warehouseId,'66');reply(summary);
 await assert.rejects(wrong,/invalid_inventory_response/);
 const stock=client.detail(row.location_id);await advance(5000);
 const data=response();data.warehouse_id='66';data.inventory.location_code='MPR-P1';
 reply(data);assert.equal((await stock).location.warehouseCode,'MPR_NJ_US');
 const order=client.business('order',{orderCode:'X'});await advance(5000);
 reply({warehouse_id:'108',order_code:'X',planned_waypoints:[],items:[],inactive_items:[],observed_events:[]});
 await assert.rejects(order,/invalid_business_response/);
 const datasets=client.business('datasets',{});await advance(5000);
 reply({datasets:[{warehouse_id:'108',dataset_id:'foreign',start_ts_ms:1,end_ts_ms:2}]});
 await assert.rejects(datasets,/invalid_business_response/);
 await assert.rejects(client.business('integrity',{warehouseId:'108'}),/invalid_business_request/);
 const invalid=harness(undefined,'777');await assert.rejects(invalid.client.summary(),/unsupported_warehouse/);assert.equal(invalid.sent.length,0);
});
test('coalesces equal requests, honors explicit refresh and expires cached data',async()=>{
  const {client,sent,advance,reply}=harness();
  const a=client.summary(), b=client.summary({refresh:true});
  assert.equal(a,b);
  assert.equal(sent.length,1);
  reply(summary);
  assert.equal(await a,await client.summary());
  const refreshed=client.summary({refresh:true});
  await advance(5000);
  assert.equal(sent.length,2);
  reply(summary);await refreshed;
  await advance(60001);
  const expired=client.summary();assert.equal(sent.length,3);reply(summary);await expired;
  await assert.rejects(client.page('0',-1),/invalid_location_pagination/);
  await assert.rejects(client.detail('9223372036854775808'),/invalid_location_id/);
});

test('uses shared rate limit for pages and detail and waits for Retry-After before a single retry',async()=>{
  const {client,sent,advance,reply}=harness();
  const first=client.summary();
  client.receive({requestId:sent[0].requestId,status:429,ok:false,retryAfter:8,data:{detail:{code:'query_capacity_exceeded'}}});
  await advance(7999);assert.equal(sent.length,1);
  await advance(1);assert.equal(sent.length,2);
  const detail=client.detail(row.location_id);
  client.receive({requestId:sent[1].requestId,status:429,ok:false,retryAfter:7,data:{detail:{code:'query_capacity_exceeded'}}});
  await assert.rejects(first,e=>e.status===429&&e.retryAfter===7&&e.code==='query_capacity_exceeded');
  await advance(6999);assert.equal(sent.length,2);
  await advance(1);assert.equal(sent[2].operation,'detail');reply(response());await detail;
});

test('pagination can synchronously reuse only fresh pages of the exact size and source',async()=>{
 const {client,advance,reply,sent}=harness();
 const data={...common,locations:[{...row,inventory:stats}],next_after_location_id:null};
 const read=client.page();reply(data);const loaded=await read;
 assert.equal(client.cachedPage(),loaded);
 assert.equal(client.cachedPage('0',21),undefined);
 assert.equal(client.cachedPage('0',20,{sourceMode:'odps',sourcePartition:'20261202'}),undefined);
 assert.equal(harness(undefined,'66').client.cachedPage(),undefined);
 await advance(60000);assert.equal(client.cachedPage(),undefined);
 const again=client.page();reply(data);await again;
 const refresh=client.page('0',20,{refresh:true});
 assert.equal(client.cachedPage(),undefined);
 await advance(5000);client.receive({requestId:sent.at(-1).requestId,status:503,ok:false});
 await assert.rejects(refresh);assert.equal(client.cachedPage(),undefined);
});

test('inventory displays verified batches in twenty-row pages and rebuilds the continuation after refresh',async()=>{
 const inventory=require('../inventory');
 const {client,advance,sent,reply,primeSource}=harness();
 const tick=()=>new Promise(resolve=>setImmediate(resolve));
 const draw=n=>inventory.renderList({page:n});
 const batch=(start,n,next,label='BIN')=>({...common,locations:Array.from({length:n},(_,i)=>({
  ...row,location_id:String(start+i),location_code:label+'-'+(start+i),inventory:stats
 })),next_after_location_id:next});
 function codes(html){
  return [...html.matchAll(/class="list-row inventory-result"[^>]*data-code="([^"]+)"/g)].map(match=>match[1]);
 }
 await primeSource();inventory.setLiveClient(client);
 try{
  draw(1);await tick();assert.deepEqual(sent.map(cmd=>[cmd.operation,cmd.cursor,cmd.limit]),[['page','0',100]]);
  reply(batch(1,100,'100'));await tick();
  for(let n=1;n<=5;n++){
   const html=draw(n),rows=codes(html);
   assert.equal(rows.length,20);assert.deepEqual([rows[0],rows.at(-1)],['BIN-'+(n*20-19),'BIN-'+(n*20)]);
   assert.doesNotMatch(html,/loc-loading-rows/);
  }
  await tick();assert.equal(sent.length,1);
  assert.match(draw(6),/loc-loading-rows/);await advance(5000);
  assert.deepEqual([sent[1].cursor,sent[1].limit,sent[1].sourceMode],['100',100,'adb']);
  reply(batch(101,23,'123'));await tick();assert.equal(codes(draw(6)).length,20);
  assert.deepEqual(codes(draw(7)),['BIN-121','BIN-122','BIN-123']);
  assert.match(draw(8),/loc-loading-rows/);await advance(5000);assert.equal(sent[2].cursor,'123');
  client.receive({requestId:sent[2].requestId,ok:false,status:503});await tick();
  assert.match(draw(8),/库位列表读取失败/);assert.doesNotMatch(draw(8),/本页没有符合条件/);
  assert.equal(codes(draw(4))[0],'BIN-61');inventory.refreshList('page');
  assert.match(draw(4),/第 4 页/);await advance(5000);assert.equal(sent[3].cursor,'0');
  reply(batch(1,100,'100','NEW'));await tick();assert.equal(codes(draw(4))[0],'NEW-61');
  // Even an unchanged boundary must not resurrect the unexpired pre-refresh continuation.
  assert.match(draw(6),/loc-loading-rows/);await advance(5000);assert.equal(sent[4].cursor,'100');
  reply(batch(101,1,null,'NEW'));await tick();assert.deepEqual(codes(draw(6)),['NEW-101']);
  assert.match(draw(6),/data-value="7" disabled>下一页/);
 }finally{inventory.setLiveClient(null);}
});

test('timeout clears the pending request and late responses cannot replace a subsequent read',async()=>{
  const {client,sent,advance,reply}=harness();
  const first=client.summary(), stale=sent[0];
  const timedOut=assert.rejects(first,/inventory_timeout/);
  await advance(40000);await timedOut;
  const next=client.summary();reply(summary,stale);
  client.receive({requestId:sent.at(-1).requestId,status:503,ok:false,data:{detail:{code:'source_query_failed'}}});
  await assert.rejects(next,e=>e.status===503&&e.code==='source_query_failed');
});

test('summary, page and detail accept a native result at 35 seconds',async()=>{
  for(const [read,data] of [
    [c=>c.summary(),summary],
    [c=>c.page(),{...common,locations:[],next_after_location_id:null}],
    [c=>c.detail(row.location_id),response()],
  ]){
    const {client,advance,reply}=harness();
    const result=read(client);await advance(35000);reply(data);
    assert.equal((await result).source.sourceMode,'adb');
  }
});

test('business responses enforce warehouse, order, dataset and job identity',async()=>{
 for(const [op,params,body] of [
  ['order',{orderCode:'PK'},{warehouse_id:'108',order_code:'OTHER',planned_waypoints:[]}],
  ['datasets',{},{datasets:[{dataset_id:'d',warehouse_id:'109',start_ts_ms:0,end_ts_ms:1}]}],
  ['businessOrders',{datasetId:'A'},{warehouse_id:'108',dataset_id:'B',orders:[]}],
  ['job',{jobId:'A'},{warehouse_id:'108',job_id:'B'}],
 ]){
  const {client,reply}=harness();
  const pending=client.business(op,params);reply(body);
  await assert.rejects(pending,/invalid_business_response/);
 }
});

test('local native lookup bypasses the inventory network queue and returns identity only',async()=>{
 const {client,sent,reply}=harness();
 const foreground=client.summary(),lookup=client.lookupLocations('GHS-R');
 assert.deepEqual(sent.map(s=>s.operation),['summary','lookupLocations']);
 reply({warehouse_id:'108',locations:[{location_id:'44',location_code:'GHS-R-21',quantity:1000}]},sent[1]);
 assert.deepEqual(await lookup,[{id:'44',code:'GHS-R-21'}]);reply(summary,sent[0]);await foreground;
 const bad=client.lookupLocations('GHS-R');reply({warehouse_id:'109',locations:[]});
 await assert.rejects(bad,/invalid_location_search_response/);
});

test('both order endpoints can retry after a slow rate-limit response and accept native results after 65s',async()=>{
 for(const operation of ['order','orderLocations']){
  const {client,sent,advance,reply}=harness();
  const read=client.business(operation,{orderCode:'PK'});
  await advance(64000);
  client.receive({requestId:sent[0].requestId,status:429,ok:false,retryAfter:8});
  await advance(8000);assert.equal(sent.length,2);
  await advance(67000);
  reply({warehouse_id:'108',order_code:'PK',planned_waypoints:[],observed_events:[],items:[],inactive_items:[],locations:[]});
  assert.equal((await read).order_code,'PK');
 }
});

test('202 job writes accept explicit requests and do not automatically retry or reuse a prior success',async()=>{
 const {client,sent,advance}=harness(),params={jobId:'JOB'};
 const first=client.business('cancelJob',params);
 client.receive({requestId:sent[0].requestId,ok:true,status:202,data:{job_id:'JOB',state:'cancelling'}});
 assert.equal((await first).state,'cancelling');
 const second=client.business('cancelJob',params);await advance(5000);
 assert.equal(sent.length,2);
 client.receive({requestId:sent[1].requestId,ok:false,status:429,retryAfter:5});
 await assert.rejects(second,e=>e.status===429);
 await advance(15000);assert.equal(sent.length,2);
});

test('inventory and business reads share their request order and minimum spacing',async()=>{
 const {client,sent,advance,reply}=harness();
 const first=client.business('healthReady'),second=client.summary(),third=client.business('job',{jobId:'J'});
 assert.deepEqual(sent.map(s=>s.operation),['healthReady']);reply({status:'ok'});await first;
 await advance(5000);assert.equal(sent[1].operation,'summary');reply(summary);await second;
 await advance(5000);assert.equal(sent[2].operation,'job');reply({warehouse_id:'108',job_id:'J',state:'running'});await third;
});

test('bulk scene sync yields to foreground work, reads the rack range first and fills the prefix once per round',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();client.startSceneSync();
 assert.deepEqual(sent.map(c=>c.operation),['sceneSyncPlan']);
 reply({warehouse_id:'108',start_after_location_id:'600'});
 const summaryRead=client.summary(),orderRead=client.business('healthReady');
 reply(summary);await summaryRead;
 await advance(5000);assert.deepEqual(sent.map(c=>c.operation),['sceneSyncPlan','summary','healthReady']);
 reply({status:'ok'});await orderRead;
 await advance(5000);assert.deepEqual([sent.at(-1).operation,sent.at(-1).cursor,sent.at(-1).limit],['scenePage','600',20]);
 reply({warehouse_id:'108',row_count:20,next_after_location_id:'991'});await advance(1);
 const foreground=client.detail(row.location_id);
 await advance(4999);assert.equal(sent.at(-1).operation,'detail');reply(response());await foreground;
 await advance(5000);assert.equal(sent.at(-1).cursor,'991');assert.equal(sent.at(-1).limit,40);
 reply({warehouse_id:'108',row_count:15,next_after_location_id:null});await advance(0);
 assert.equal(client.sceneSyncStatus().rounds,0);await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).endCursor],['0','600']);
 reply({warehouse_id:'108',row_count:5,next_after_location_id:'500'});await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).endCursor],['500','600']);
 reply({warehouse_id:'108',row_count:1,next_after_location_id:null});await advance(0);
 assert.equal(client.sceneSyncStatus().rows,41);assert.equal(client.sceneSyncStatus().rounds,1);
 const after=sent.length;await advance(59999);assert.equal(sent.length,after);
 await advance(1);assert.equal(sent.at(-1).cursor,'0');assert.equal(sent.at(-1).limit,1);
 reply({warehouse_id:'108',row_count:1,next_after_location_id:'3'});await advance(5000);
 assert.equal(sent.at(-1).cursor,'600');assert.equal(sent.at(-1).limit,20);
 assert.equal(sent.filter(c=>c.operation==='sceneSyncPlan').length,1);client.stopSceneSync();
});
test('failed background page retries its last confirmed cursor, respects 503 Retry-After and pause',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();reply({warehouse_id:'109',start_after_location_id:'70'});await advance(250);
 assert.equal(sent.at(-1).cursor,'0');
 reply({warehouse_id:'108',row_count:20,next_after_location_id:'998'});await advance(5000);
 assert.equal(sent.at(-1).cursor,'998');
 client.receive({requestId:sent.at(-1).requestId,status:503,ok:false,retryAfter:48,data:{detail:{code:'source_not_ready'}}});
 await advance(0);assert.equal(client.sceneSyncStatus().lastError.code,'source_not_ready');
 client.stopSceneSync();client.startSceneSync();
 await advance(47999);assert.equal(sent.length,3);
 await advance(1);assert.equal(sent.at(-1).cursor,'998');
 reply({warehouse_id:'108',row_count:500,next_after_location_id:'998'});await advance(0);
 assert.equal(client.sceneSyncStatus().lastError.code,'invalid_scene_page');
 assert.equal(client.sceneSyncStatus().rows,20);
 client.stopSceneSync();await advance(100000);assert.equal(sent.length,4);
});
test('91,106 rows complete one round without reading detail and 429 resumes at the same integer-string cursor',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();reply({warehouse_id:'108',start_after_location_id:'0'});await advance(250);
 let consumed=0;
 while(consumed<91106){
  const command=sent.at(-1);assert.equal(command.operation,'scenePage');assert.equal(command.cursor,String(consumed));
  if(consumed===20){
   const before=sent.length;
   client.receive({requestId:command.requestId,status:429,ok:false,retryAfter:8});
   await advance(7999);assert.equal(sent.length,before);await advance(1);
   assert.equal(sent.at(-1).cursor,command.cursor);
  }
  const count=Math.min(command.limit,91106-consumed);consumed+=count;
  reply({warehouse_id:'108',row_count:count,next_after_location_id:consumed===91106?null:String(consumed)});
  await advance(5000);
 }
 const progress=client.sceneSyncStatus();
 assert.deepEqual([progress.rows,progress.pages,progress.rounds,progress.lastError],[91106,186,1,null]);
 assert.equal(sent.length,188);client.stopSceneSync();
});

test('scene retries gateway deadlines and native timeouts at smaller page sizes from the same cursor',async()=>{
 const {client,sent,advance,reply,primeSource}=harness();await primeSource();
 client.startSceneSync();reply({warehouse_id:'108',start_after_location_id:'88'});await advance(250);
 reply({warehouse_id:'108',row_count:20,next_after_location_id:'109'});await advance(5000);
 assert.equal(sent.at(-1).limit,40);
 await advance(20570);
 client.receive({requestId:sent.at(-1).requestId,status:504,ok:false,retryAfter:27,data:{detail:{code:'source_query_deadline_exceeded'}}});
 await advance(26999);assert.equal(sent.length,3);await advance(1);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).limit],['109',20]);
 await advance(40000);assert.equal(client.sceneSyncStatus().lastError.code,'inventory_timeout');
 await advance(9999);assert.equal(sent.length,4);await advance(1);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).limit],['109',20]);
 reply({warehouse_id:'108',row_count:20,next_after_location_id:'451'});await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).limit],['451',40]);client.stopSceneSync();
});

test('a missing plan falls back to cursor zero and ignores a late plan response',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();await advance(3000);
 assert.equal(sent[1].cursor,'0');
 reply({warehouse_id:'108',start_after_location_id:'180'},sent[0]);
 await advance(35000);
 reply({warehouse_id:'108',row_count:0,next_after_location_id:null});
 await advance(0);
 assert.equal(client.sceneSyncStatus().rounds,1);
 assert.equal(client.sceneSyncStatus().lastError,null);client.stopSceneSync();
});

test('prefix acknowledgement crossing the planned boundary is rejected without increasing progress',async()=>{
 const {client,sent,advance,reply,primeSource}=harness();await primeSource();
 client.startSceneSync();reply({warehouse_id:'108',start_after_location_id:'9007199254740992'});await advance(250);
 reply({warehouse_id:'108',row_count:1,next_after_location_id:null});await advance(5000);
 assert.equal(sent.at(-1).endCursor,'9007199254740992');
 reply({warehouse_id:'108',row_count:7,next_after_location_id:'9007199254740993'});await advance(5000);
 assert.equal(client.sceneSyncStatus().lastError.code,'invalid_scene_page');
 assert.equal(client.sceneSyncStatus().rows,1);assert.equal(sent.at(-1).cursor,'0');
 reply({warehouse_id:'108',row_count:6,next_after_location_id:null});await advance(0);
 assert.equal(client.sceneSyncStatus().rounds,1);assert.equal(client.sceneSyncStatus().rows,7);client.stopSceneSync();
});

test('bound floor zones get a bounded early read after the first rack page, without advancing warehouse totals',async()=>{
 const floorZones={schemaVersion:1,zones:{A:{locationId:'9007199254740993',palletCount:2},B:{locationId:'9007199254740994',palletCount:5},C:{locationId:null,palletCount:4}}};
 const {client,sent,advance,reply,primeSource}=harness(floorZones);await primeSource();
 client.startSceneSync();reply({warehouse_id:'108',start_after_location_id:'800'});await advance(250);
 assert.equal(sent.at(-1).cursor,'800');
 reply({warehouse_id:'108',row_count:20,next_after_location_id:'823'});await advance(1);
 const foreground=client.detail(row.location_id);await advance(4999);
 assert.equal(sent.at(-1).operation,'detail');reply(response());await foreground;
 await advance(5000);
 const floor=sent.at(-1);
 assert.deepEqual([floor.operation,floor.cursor,floor.endCursor,floor.limit],['scenePage','9007199254740992','9007199254740994',2]);
 reply({warehouse_id:'108',row_count:2,next_after_location_id:null});await advance(5000);
 const progress=client.sceneSyncStatus();assert.deepEqual([progress.rows,progress.pages,progress.cursor],[20,1,'823']);
 assert.equal(sent.at(-1).cursor,'823');assert.equal(sent.at(-1).limit,40);assert.equal(sent.at(-1).endCursor,undefined);
 client.stopSceneSync();
});

test('a failed floor preload respects server backoff and resumes the main rack scan at its prior cursor',async()=>{
 const {client,sent,advance,reply,primeSource}=harness({schemaVersion:1,zones:{A:{locationId:'4403106',palletCount:5}}});await primeSource();
 client.startSceneSync();reply({warehouse_id:'108',start_after_location_id:'99'});await advance(250);
 reply({warehouse_id:'108',row_count:20,next_after_location_id:'120'});await advance(5000);
 assert.equal(sent.at(-1).endCursor,'4403106');
 client.receive({requestId:sent.at(-1).requestId,ok:false,status:503,retryAfter:18});
 await advance(17999);assert.equal(sent.length,3);await advance(1);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).limit],['120',40]);
 assert.equal(client.sceneSyncStatus().lastError,null);client.stopSceneSync();
});

test('ODPS list cursor and cache stay tied to their source even when two partitions return the same ID',async()=>{
 const {client,sent,advance,reply}=harness(undefined,'66');
 const first='20261201',second='20261202';
 const pageData=(partition,id,next)=>({...common,warehouse_id:'66',source_mode:'odps',source_partition:partition,
  locations:[{...row,location_id:id,inventory:stats}],next_after_location_id:next});
 const pinned=sourcePartition=>({sourceMode:'odps',sourcePartition});
 const oldHead=client.page();reply(pageData(first,'10','10'));await oldHead;
 const oldMore=client.page('10');await advance(5000);
 const oldRequest=sent.at(-1);assert.equal(oldRequest.sourcePartition,first);
 const newHead=client.page('0',20,{refresh:true});await advance(5000);
 assert.equal(sent.at(-1).sourcePartition,undefined);reply(pageData(second,'10','10'));await newHead;
 reply(pageData(first,'15',null),oldRequest);await oldMore;
 await assert.rejects(client.page('10'),/unknown_location_cursor/);
 const cached=await client.page('10',20,pinned(first));assert.equal(cached.rows[0].id,'15');
 assert.equal(client.cachedPage('10',20,pinned(first)),cached);
 assert.equal(client.cachedPage('10',20,pinned(second)),undefined);
 assert.equal(client.cachedPage('10'),undefined);
 const newMore=client.page('10',20,pinned(second));await advance(5000);
 assert.equal(sent.at(-1).sourcePartition,second);assert.equal(sent.at(-1).warehouseId,'66');
 reply(pageData(first,'20',null));await assert.rejects(newMore,/inventory_source_changed/);
 const retry=client.page('10',20,pinned(second));await advance(5000);reply(pageData(second,'22',null));
 assert.equal((await retry).rows[0].id,'22');
});

test('scene pins the priority scan, floor preload and wrap to one discovered ODPS partition while the foreground moves on',async()=>{
 const {client,sent,advance,reply}=harness({schemaVersion:1,zones:{A:{locationId:'250',palletCount:2}}});
 const src=partition=>({warehouse_id:'108',source_mode:'odps',source_partition:partition});
 const first='20261201',second='20261202';
 client.startSceneSync();reply({warehouse_id:'108',start_after_location_id:'100'});await advance(250);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).limit,sent.at(-1).sourcePartition],['0',1,undefined]);
 reply({...src(first),row_count:1,next_after_location_id:'3'});await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).sourcePartition],['100',first]);
 reply({...src(first),row_count:4,next_after_location_id:'200'});await advance(0);
 const head=client.summary();await advance(5000);reply({...summary,...src(second)});await head;await advance(5000);
 assert.deepEqual([sent.at(-1).endCursor,sent.at(-1).sourcePartition],['250',first]);
 reply({...src(first),row_count:1,next_after_location_id:null});await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).sourcePartition],['200',first]);
 reply({...src(first),row_count:2,next_after_location_id:null});await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).endCursor,sent.at(-1).sourcePartition],['0','100',first]);
 reply({...src(first),row_count:3,next_after_location_id:null});await advance(0);
 assert.equal(client.sceneSyncStatus().rows,9);assert.equal(client.sceneSyncStatus().rounds,1);
 await advance(60000);assert.equal(sent.at(-1).sourcePartition,undefined);assert.equal(sent.at(-1).limit,1);
 reply({...src(second),row_count:1,next_after_location_id:'3'});await advance(5000);
 assert.deepEqual([sent.at(-1).cursor,sent.at(-1).sourcePartition],['100',second]);
 reply({...src(first),row_count:4,next_after_location_id:'200'});await advance(0);
 assert.equal(client.sceneSyncStatus().lastError.code,'inventory_source_changed');
 assert.equal(client.sceneSyncStatus().rows,0);client.stopSceneSync();
});

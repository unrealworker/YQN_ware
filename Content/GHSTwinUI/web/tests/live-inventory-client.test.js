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

function harness() {
  let clock = 0, serial = 0;
  const timers = new Map(), sent = [];
  const client = createClient({send:msg=>sent.push(msg),now:()=>clock,
    setTimer:(fn,ms)=>{const id=++serial;timers.set(id,{at:clock+ms,fn});return id;},
    clearTimer:id=>timers.delete(id)});
  async function advance(ms){
    const until=clock+ms;
    for (;;) {
      await Promise.resolve();
      const due=[...timers].sort((a,b)=>a[1].at-b[1].at)[0];
      if (!due || due[1].at>until) break;
      clock=due[1].at;timers.delete(due[0]);due[1].fn();
    }
    clock=until;
  }
  const reply=(data,cmd=sent.at(-1))=>client.receive({requestId:cmd.requestId,ok:true,status:200,data});
  return {client,sent,advance,reply};
}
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

test('timeout clears the pending request and late responses cannot replace a subsequent read',async()=>{
  const {client,sent,advance,reply}=harness();
  const first=client.summary(), stale=sent[0];
  await advance(20000);await assert.rejects(first,/inventory_timeout/);
  const next=client.summary();reply(summary,stale);
  client.receive({requestId:sent.at(-1).requestId,status:503,ok:false,data:{detail:{code:'source_query_failed'}}});
  await assert.rejects(next,e=>e.status===503&&e.code==='source_query_failed');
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

test('bulk scene sync yields each slot to foreground work, reads 500 at a time and restarts after one minute',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();client.startSceneSync();
 const summaryRead=client.summary(),orderRead=client.business('healthReady');
 reply(summary);await summaryRead;
 await advance(5000);assert.deepEqual(sent.map(c=>c.operation),['summary','healthReady']);
 reply({status:'ok'});await orderRead;
 await advance(5000);assert.deepEqual([sent.at(-1).operation,sent.at(-1).cursor,sent.at(-1).limit],['scenePage','0',500]);
 reply({warehouse_id:'108',row_count:500,next_after_location_id:'991'});await advance(1);
 const foreground=client.detail(row.location_id);
 await advance(4999);assert.equal(sent.at(-1).operation,'detail');reply(response());await foreground;
 await advance(5000);assert.equal(sent.at(-1).cursor,'991');
 reply({warehouse_id:'108',row_count:15,next_after_location_id:null});await advance(0);
 assert.equal(client.sceneSyncStatus().rows,515);assert.equal(client.sceneSyncStatus().rounds,1);
 const after=sent.length;await advance(59999);assert.equal(sent.length,after);
 await advance(1);assert.equal(sent.at(-1).cursor,'0');client.stopSceneSync();
});
test('failed background page retries its last confirmed cursor, respects 503 Retry-After and pause',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();await advance(250);
 reply({warehouse_id:'108',row_count:500,next_after_location_id:'998'});await advance(5000);
 assert.equal(sent.at(-1).cursor,'998');
 client.receive({requestId:sent.at(-1).requestId,status:503,ok:false,retryAfter:48,data:{detail:{code:'source_not_ready'}}});
 await advance(0);assert.equal(client.sceneSyncStatus().lastError.code,'source_not_ready');
 client.stopSceneSync();client.startSceneSync();
 await advance(47999);assert.equal(sent.length,2);
 await advance(1);assert.equal(sent.at(-1).cursor,'998');
 reply({warehouse_id:'108',row_count:500,next_after_location_id:'998'});await advance(0);
 assert.equal(client.sceneSyncStatus().lastError.code,'invalid_scene_page');
 assert.equal(client.sceneSyncStatus().rows,500);
 client.stopSceneSync();await advance(100000);assert.equal(sent.length,3);
});
test('91,106 rows complete one round without reading detail and 429 resumes at the same integer-string cursor',async()=>{
 const {client,sent,advance,reply}=harness();
 client.startSceneSync();await advance(250);
 let consumed=0;
 while(consumed<91106){
  const command=sent.at(-1);assert.equal(command.operation,'scenePage');assert.equal(command.cursor,String(consumed));
  if(consumed===500){
   const before=sent.length;
   client.receive({requestId:command.requestId,status:429,ok:false,retryAfter:8});
   await advance(7999);assert.equal(sent.length,before);await advance(1);
   assert.equal(sent.at(-1).cursor,command.cursor);
  }
  const count=Math.min(500,91106-consumed);consumed+=count;
  reply({warehouse_id:'108',row_count:count,next_after_location_id:consumed===91106?null:String(consumed)});
  await advance(5000);
 }
 const progress=client.sceneSyncStatus();
 assert.deepEqual([progress.rows,progress.pages,progress.rounds,progress.lastError],[91106,183,1,null]);
 assert.equal(sent.length,184);client.stopSceneSync();
});

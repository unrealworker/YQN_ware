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

test('a cold empty scene selection resolves from its basic snapshot without a detail read',async()=>{
 const {client,sent,reply}=harness();
 const empty={...Object.fromEntries(Object.keys(qty).map(k=>[k,null])),inventory_record_count:0,sku_count:0,inventory_updated_at_utc8:null};
 const read=client.detail(row.location_id);
 assert.deepEqual(sent.map(command=>command.operation),['locationSnapshot']);
 reply({...common,location:{...row,inventory:empty}});
 const result=await read;
 assert.equal(result.itemsStatus,'ready');assert.deepEqual(result.location.items,[]);
 assert.equal(result.location.quantity,0);assert.equal(sent.length,1);
 assert.equal(client.cachedLocation(row.location_id),result);
});

test('a snapshot proves no item rows only when the record count is zero',()=>{
 const zero={...Object.fromEntries(Object.keys(qty).map(k=>[k,0])),inventory_record_count:0,sku_count:0,inventory_updated_at_utc8:null};
 const command={operation:'locationSnapshot',locationId:row.location_id};
 const result=parse(command,{...common,location:{...row,inventory:zero}});
 assert.equal(result.itemsStatus,'ready');assert.deepEqual(result.location.items,[]);
 const withRows=parse(command,{...common,location:{...row,inventory:{...zero,inventory_record_count:1,sku_count:1}}});
 assert.equal(withRows.itemsStatus,'unloaded');assert.equal(withRows.location.items,undefined);
});

test('a cold nonempty selection reads the snapshot once and retains the existing SKU request',async()=>{
 const {client,sent,reply,advance}=harness();
 const read=client.detail(row.location_id),same=client.locationSnapshot(row.location_id);
 assert.equal(sent.length,1);
 reply({...common,location:{...row,inventory:stats}});await same;await advance(0);
 assert.deepEqual(sent.map(command=>command.operation),['locationSnapshot','detail']);
 reply(response());assert.equal((await read).location.items[0].sku,'0007');
});

test('a native snapshot cache miss falls back to the original detail path but invalid data does not',async()=>{
 for(const code of ['inventory_snapshot_unavailable','inventory_snapshot_location_missing']){
  const {client,sent,reply,advance}=harness();
  const read=client.detail(row.location_id);
  client.receive({requestId:sent[0].requestId,ok:false,status:503,error:code});await advance(0);
  assert.deepEqual(sent.map(command=>command.operation),['locationSnapshot','detail']);
  reply(response());assert.equal((await read).location.items.length,1);
 }
 const {client,sent,reply}=harness();
 const read=client.detail(row.location_id);
 reply({...common,warehouse_id:'66',location:{...row,inventory:stats}});
 await assert.rejects(read,/invalid_inventory_response/);assert.equal(sent.length,1);
});

test('a newer occupied page cannot be erased by an older empty scene snapshot',async()=>{
 const {client,sent,reply,advance}=harness();
 const read=client.detail(row.location_id),snapshotCommand=sent[0];
 const newer={...common,source_read_at_utc:'2026-12-07T00:00:00Z'};
 const page=client.page();reply({...newer,locations:[{...row,inventory:stats}],next_after_location_id:null});await page;
 const zero={...Object.fromEntries(Object.keys(qty).map(k=>[k,0])),inventory_record_count:0,sku_count:0,inventory_updated_at_utc8:null};
 reply({...common,location:{...row,inventory:zero}},snapshotCommand);await advance(0);
 assert.equal(sent.at(-1).operation,'detail');assert.equal(client.cachedLocation(row.location_id).location.quantity,8);
 reply({...response(),...newer});assert.equal((await read).location.items.length,1);
});

test('refresh during a cold scene lookup prevents a late empty result or cache miss from starting a detail read',async()=>{
 for(const missing of [false,true]){
  const {client,sent,reply,advance}=harness();
  const read=client.detail(row.location_id),snapshotCommand=sent[0];
  const rejected=assert.rejects(read,/inventory_source_changed/);
  const update=client.refreshOverview();reply(summary);await advance(0);
  reply({warehouse_id:'108',row_count:1,mapped_count:1});await update;
  if(missing)client.receive({requestId:snapshotCommand.requestId,ok:false,status:503,error:'inventory_snapshot_unavailable'});
  else reply({...common,location:{...row,inventory:{...stats,...Object.fromEntries(Object.keys(qty).map(k=>[k,0])),inventory_record_count:0,sku_count:0}}},snapshotCommand);
  await rejected;
  assert.equal(client.cachedLocation(row.location_id),undefined);
  assert.equal(sent.filter(command=>command.operation==='detail').length,0);
 }
});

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

test('filtered pages reject a response from the unfiltered inventory stream',()=>{
 const command={operation:'page',cursor:'0',limit:20,stateFilter:'empty'};
 const data={...common,locations:[{...row,inventory:stats}],next_after_location_id:null};
 assert.throws(()=>parse(command,data),/invalid_inventory_response/);
 assert.equal(parse({...command,stateFilter:'occupied'},data).rows.length,1);
 assert.equal(parse({...command,stateFilter:'unknown'},{...data,locations:[{...row,inventory:{...stats,quantity:null}}]}).rows[0].state,'unknown');
});

function harness(warehouseId,store) {
  let clock = 0, serial = 0;
  const timers = new Map(), sent = [];
  const client = createClient({send:msg=>sent.push(msg),now:()=>clock,warehouseId,store,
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
  const reply=(data,cmd=sent.at(-1))=>client.receive({requestId:cmd.requestId,ok:true,status:200,data});
  async function primeSource(){
    const result=client.summary();reply(summary);await result;await advance(5000);sent.length=0;
  }
  async function primeLocation(raw={...row,inventory:stats}){
    const result=client.locationSnapshot(raw.location_id);
    reply({...common,warehouse_id:warehouseId||'108',location:raw});
    await result;sent.length=0;
  }
  return {client,sent,advance,reply,primeSource,primeLocation};
}

test('cached page basics are available immediately while full SKU details load separately',async()=>{
 const {client,sent,reply}=harness();
 const read=client.page();reply({...common,locations:[{...row,location_row:3,location_col:1,location_layer:1,inventory:stats}],next_after_location_id:null});await read;
 const cached=client.cachedLocation(row.location_id);
 assert.equal(cached.location.quantity,8);assert.equal(cached.location.skuCount,1);
 assert.equal(cached.location.fields.location_row,3);assert.equal(cached.itemsStatus,'unloaded');
 assert.equal(cached.location.items,undefined);
 assert.equal(await client.locationSnapshot(row.location_id),cached);assert.equal(sent.length,1);
 const details=client.detail(row.location_id);assert.equal(sent.at(-1).operation,'detail');
 assert.equal(client.cachedLocation(row.location_id),cached);
 reply(response());const full=await details;
 assert.equal(client.cachedLocation(row.location_id),full);assert.equal(full.location.items[0].sku,'0007');
 assert.equal(await client.locationSnapshot(row.location_id),full);
});

test('cache-only location reads bypass the network queue and validate identity and source',async()=>{
 const {client,sent,reply}=harness();
 const overview=client.summary(),cached=client.locationSnapshot(row.location_id);
 assert.deepEqual(sent.map(c=>c.operation),['summary','locationSnapshot']);
 reply({...common,location:{...row,inventory:stats}},sent[1]);
 assert.equal((await cached).location.id,row.location_id);
 reply(summary,sent[0]);await overview;
 const command={operation:'locationSnapshot',locationId:row.location_id};
 for(const data of [
  {...common,warehouse_id:'66',location:{...row,inventory:stats}},
  {...common,location:{...row,location_id:'1',inventory:stats}},
  {...common,source_mode:'example',location:{...row,inventory:stats}},
  {...common,source_mode:'odps',location:{...row,inventory:stats}}
 ])assert.throws(()=>parse(command,data),/invalid_inventory_response/);
 for(const id of ['bad','9223372036854775808'])await assert.rejects(client.locationSnapshot(id),/invalid_location_id/);
});

test('zero records prove an empty detail but zero quantity with records still loads SKU details',async()=>{
 for(const recordCount of [0,1]){
  const {client,sent,reply}=harness();
  const values={...Object.fromEntries(Object.keys(qty).map(k=>[k,0])),inventory_record_count:recordCount,sku_count:recordCount,inventory_updated_at_utc8:null};
  const read=client.page();reply({...common,locations:[{...row,inventory:values}],next_after_location_id:null});await read;
  const detail=client.detail(row.location_id);
  if(recordCount){assert.equal(sent.length,2);reply(response(values,[{...item,...values}]));}
  else assert.equal(sent.length,1);
  assert.equal((await detail).location.items.length,recordCount);
 }
});

test('refresh clears cached basics and late snapshot reads cannot restore the old generation',async()=>{
 const {client,sent,reply,advance}=harness();
 const page=client.page();reply({...common,locations:[{...row,inventory:stats}],next_after_location_id:null});await page;
 const stale=client.locationSnapshot('7'),staleCommand=sent.at(-1);
 const update=client.refreshOverview();reply(summary);await advance(0);
 reply({warehouse_id:'108',row_count:1,mapped_count:1});await update;
 assert.equal(client.cachedLocation(row.location_id),undefined);
 reply({...common,location:{...row,location_id:'7',inventory:stats}},staleCommand);
 await assert.rejects(stale,/inventory_source_changed/);assert.equal(client.cachedLocation('7'),undefined);
});

test('newer page basics take precedence over an older durable detail without combining snapshots',async()=>{
 const old=parse(detailCommand,response());
 const store={read:async()=>({data:old,revision:0}),write:async()=>{},replace:async()=>{}};
 const {client,sent,reply,advance}=harness('108',store);
 const page=client.page();reply({...common,source_read_at_utc:'2026-12-07T00:00:00Z',locations:[{...row,inventory:{...stats,quantity:12}}],next_after_location_id:null});await page;
 const read=client.detail(row.location_id);await advance(0);
 assert.equal(sent.at(-1).operation,'detail');assert.equal(client.cachedLocation(row.location_id).location.quantity,12);
 assert.equal(client.cachedLocation(row.location_id).location.items,undefined);
 reply({...response(),source_read_at_utc:'2026-12-07T00:00:01Z'});await read;
 assert.equal(client.cachedLocation(row.location_id).location.quantity,8);
 assert.equal(client.cachedLocation(row.location_id).location.items.length,1);
});

test('an older in-flight full detail cannot overwrite newer cached basics',async()=>{
 const {client,sent,reply,primeLocation}=harness();
 await primeLocation();
 const detail=client.detail(row.location_id),command=sent.at(-1);
 const page=client.page();reply({...common,source_read_at_utc:'2026-12-07T00:00:00Z',locations:[{...row,inventory:{...stats,quantity:12}}],next_after_location_id:null});await page;
 reply(response(),command);
 await assert.rejects(detail,/inventory_source_changed/);
 assert.equal(client.cachedLocation(row.location_id).location.quantity,12);
 assert.equal(client.cachedLocation(row.location_id).location.items,undefined);
});

test('a detail waiting for its durable write cannot replace a newer page snapshot',async()=>{
 let finishWrite;
 const writing=new Promise(resolve=>{finishWrite=resolve;});
 const store={read:async()=>({revision:0}),write:()=>writing,replace:async()=>{}};
 const {client,sent,reply,advance,primeLocation}=harness('108',store);
 await primeLocation();
 const detail=client.detail(row.location_id);await advance(0);
 reply(response());await advance(0);
 const page=client.page();reply({...common,source_read_at_utc:'2026-12-07T00:00:00Z',locations:[{...row,inventory:{...stats,quantity:12}}],next_after_location_id:null});await page;
 finishWrite();await assert.rejects(detail,/inventory_source_changed/);
 assert.equal(client.cachedLocation(row.location_id).location.quantity,12);
 assert.equal(client.cachedLocation(row.location_id).location.items,undefined);
});

test('page requests isolate each warehouse state cache and continuation source',async()=>{
 const {client,sent,reply}=harness();
 const page=(partition,q)=>({...common,source_mode:'odps',source_partition:partition,
  locations:[{...row,location_id:'10',inventory:{...stats,quantity:q}}],next_after_location_id:'10'});
 const all=client.page('0',20);reply(page('20261201',8));const allData=await all;
 const occupied=client.page('0',20,{stateFilter:'occupied'});
 assert.equal(sent.at(-1).stateFilter,'occupied');reply(page('20261202',8));const occupiedData=await occupied;
 const empty=client.page('0',20,{stateFilter:'empty'});
 assert.equal(sent.at(-1).stateFilter,'empty');reply(page('20261203',0));const emptyData=await empty;
 assert.equal(client.cachedPage('0',20),allData);
 assert.equal(client.cachedPage('0',20,{stateFilter:'all'}),allData);
 assert.equal(client.cachedPage('0',20,{stateFilter:'occupied'}),occupiedData);
 assert.equal(client.cachedPage('0',20,{stateFilter:'empty'}),emptyData);
 assert.equal(client.cachedPage('0',20,{stateFilter:'unknown'}),undefined);
 for(const [stateFilter,sourcePartition] of [['all','20261201'],['occupied','20261202'],['empty','20261203']]){
  const next=client.page('10',20,{stateFilter});
  assert.equal(sent.at(-1).sourcePartition,sourcePartition);
  assert.equal(sent.at(-1).stateFilter,stateFilter==='all'?undefined:stateFilter);
  reply({...common,source_mode:'odps',source_partition:sourcePartition,locations:[],next_after_location_id:null});await next;
 }
 const before=sent.length;
 await assert.rejects(client.page('10',20,{stateFilter:'unknown'}),/unknown_location_cursor/);
 for(const stateFilter of ['bad',null,12])await assert.rejects(client.page('0',20,{stateFilter}),/invalid_location_state/);
 assert.equal(sent.length,before);
});

test('MPR pins WMS, scene sync and code lookups to warehouse 66 and rejects foreign data',async()=>{
 const {client,sent,advance,reply,primeLocation}=harness('66');
 client.startSceneSync();
 assert.equal(sent[0].operation,'sceneSync');assert.equal(sent[0].warehouseId,'66');
 reply({warehouse_id:'66',row_count:20,mapped_count:0});await advance(0);
 assert.equal(client.sceneSyncStatus().rows,20);
 const search=client.lookupLocations('MPR-R');
 assert.equal(sent.at(-1).warehouseId,'66');reply({warehouse_id:'66',locations:[{location_id:'80',location_code:'MPR-R'}]});
 assert.deepEqual(await search,[{id:'80',code:'MPR-R'}]);client.stopSceneSync();
 const wrong=client.summary();
 assert.equal(sent[0].warehouseId,'66');reply(summary);
 await assert.rejects(wrong,/invalid_inventory_response/);
 await primeLocation({...row,location_code:'MPR-P1',inventory:stats});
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
 const invalid=harness('777');await assert.rejects(invalid.client.summary(),/unsupported_warehouse/);assert.equal(invalid.sent.length,0);
});
test('a successful read is reused across time and ordinary retry options',async()=>{
  const {client,sent,advance,reply}=harness();
  const a=client.summary(), b=client.summary({refresh:true});
  assert.equal(a,b);
  reply(summary);
  const saved=await a;
  await advance(86400000);
  assert.equal(await client.summary({refresh:true}),saved);
  assert.equal(sent.length,1);
  await assert.rejects(client.page('0',-1),/invalid_location_pagination/);
  await assert.rejects(client.detail('9223372036854775808'),/invalid_location_id/);
});

test('rate limits do not schedule inventory network retries',async()=>{
  const {client,sent,advance,reply}=harness();
  const first=client.summary();
  client.receive({requestId:sent[0].requestId,status:429,ok:false,retryAfter:8});
  await assert.rejects(first,e=>e.status===429&&e.retryAfter===8);
  await advance(80000);assert.equal(sent.length,1);
  const another=client.summary();
  reply(summary);await another;assert.equal(sent.length,2);
});

test('native pages stay cached at the exact requested size and source',async()=>{
 const {client,advance,reply,sent}=harness();
 const data={...common,locations:[{...row,inventory:stats}],next_after_location_id:null};
 const read=client.page();reply(data);const loaded=await read;
 assert.equal(client.cachedPage(),loaded);
 assert.equal(client.cachedPage('0',21),undefined);
 assert.equal(client.cachedPage('0',20,{sourceMode:'odps',sourcePartition:'20261202'}),undefined);
 assert.equal(harness('66').client.cachedPage(),undefined);
 await advance(86400000);assert.equal(client.cachedPage(),loaded);
 assert.equal(await client.page('0',20,{refresh:true}),loaded);
 assert.equal(sent.length,1);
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
  assert.equal(codes(draw(4))[0],'BIN-61');
  const pending=inventory.refreshSummary();await advance(5000);
  assert.equal(sent.at(-1).operation,'summary');reply(summary);await tick();
  assert.equal(sent.at(-1).operation,'sceneSync');
  reply({warehouse_id:'108',row_count:101,mapped_count:30});await pending;
  draw(1);await tick();assert.equal(sent.at(-1).cursor,'0');
  reply(batch(1,100,'100','NEW'));await tick();
  for(let n=1;n<=5;n++)assert.equal(codes(draw(n))[0],'NEW-'+(n*20-19));
  assert.match(draw(6),/loc-loading-rows/);await tick();assert.equal(sent.at(-1).cursor,'100');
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
    const {client,advance,reply,primeLocation}=harness();
    if(data.inventory?.items)await primeLocation();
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

test('native cursor reads enforce the requested source partition',async()=>{
 const {client,reply}=harness('66');
 const page=(partition,id,next)=>({...common,warehouse_id:'66',source_mode:'odps',source_partition:partition,
  locations:[{...row,location_id:id,inventory:stats}],next_after_location_id:next});
 const head=client.page();reply(page('20261201','10','10'));await head;
 const wrong=client.page('10');reply(page('20261202','20',null));
 await assert.rejects(wrong,/inventory_source_changed/);
 const next=client.page('10');reply(page('20261201','15',null));await next;
 assert.equal(client.cachedPage('10').rows[0].id,'15');
});

test('only the overview can refresh a successful scene snapshot',async()=>{
 const {client,sent,advance,reply}=harness();
 const snapshot={warehouse_id:'108',row_count:91106,mapped_count:31000};
 client.startSceneSync();client.startSceneSync();
 assert.equal(sent.length,1);assert.equal(sent[0].refresh,false);
 reply(snapshot);await advance(0);
 client.stopSceneSync();client.startSceneSync();await advance(86400000);
 assert.equal(sent.length,1);
 const first=client.refreshOverview();assert.equal(client.refreshOverview(),first);
 reply(summary);await advance(0);assert.deepEqual(sent.map(c=>c.operation),['sceneSync','summary','sceneSync']);
 assert.equal(sent[2].refresh,true);
 reply(snapshot);await first;
 assert.equal(client.sceneSyncStatus().rounds,2);
});

test('failure keeps the last successful overview and scene available',async()=>{
 const {client,sent,advance,reply}=harness('66');
 const overview={...summary,warehouse_id:'66'};
 client.startSceneSync();reply({warehouse_id:'66',row_count:120,mapped_count:44});await advance(0);
 const first=client.summary();reply(overview);await first;
 const update=client.refreshOverview();await advance(5000);
 reply({...overview,inventory:{...overview.inventory,quantity:5}});await advance(0);
 client.receive({requestId:sent.at(-1).requestId,status:504,ok:false});
 await assert.rejects(update,e=>e.status===504);
 await advance(86400000);assert.equal(sent.length,4);
 assert.equal((await client.summary()).summary.quantity,8);
 assert.equal(client.sceneSyncStatus().rows,120);
 assert.equal(client.sceneSyncStatus().lastError.status,504);
});

test('persistent details and overview survive a new client and are invalidated on overview success',async()=>{
 const records=new Map();let revision=0;
 const store={
  read:async key=>({data:records.get(key),revision}),
  write:async(key,data,expected)=>{if(expected===revision)records.set(key,data);},
  replace:async(key,data)=>{revision++;records.clear();records.set(key,data);}
 };
 const a=harness('108',store);
 const first=a.client.summary();await a.advance(0);a.reply(summary);await first;
 await a.primeLocation();
 const detail=a.client.detail(row.location_id);await a.advance(5000);a.reply(response());await detail;
 const b=harness('108',store);
 assert.equal((await b.client.summary()).summary.quantity,8);
 await b.primeLocation();
 assert.equal((await b.client.detail(row.location_id,{refresh:true})).location.items[0].sku,'0007');
 assert.equal(b.sent.length,0);
 const update=b.client.refreshOverview();b.reply(summary);await b.advance(0);
 b.reply({warehouse_id:'108',row_count:100,mapped_count:10});await update;
 const c=harness('108',store);
 assert.equal((await c.client.summary()).summary.quantity,8);
 await c.primeLocation();
 const updated=c.client.detail(row.location_id);
 await c.advance(0);assert.equal(c.sent.length,1);c.reply(response());await updated;
});

test('clicking refresh during scene startup reuses a network read but replaces a disk read',async()=>{
 for(const from_cache of [false,true]){
  const {client,sent,advance,reply}=harness();
  client.startSceneSync();
  const update=client.refreshOverview();
  reply(summary,sent[1]);
  const snapshot={warehouse_id:'108',row_count:20,mapped_count:4,from_cache};
  reply(snapshot,sent[0]);await advance(0);
  assert.equal(sent.length,from_cache?3:2);
  if(from_cache){assert.equal(sent[2].refresh,true);reply({...snapshot,from_cache:false},sent[2]);}
  await update;
 }
});

test('a detail arriving after refresh cannot restore an earlier stock record',async()=>{
 const {client,sent,advance,reply,primeLocation}=harness();
 await primeLocation();
 const old=client.detail(row.location_id);
 const update=client.refreshOverview();await advance(5000);
 reply(summary,sent[1]);await advance(0);
 reply({warehouse_id:'108',row_count:2,mapped_count:1},sent[2]);await update;
 reply(response(),sent[0]);
 await assert.rejects(old,/inventory_source_changed/);
 await primeLocation();
 const current=client.detail(row.location_id);await advance(5000);
 assert.equal(sent.length,1);reply(response());await current;
});

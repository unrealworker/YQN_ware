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

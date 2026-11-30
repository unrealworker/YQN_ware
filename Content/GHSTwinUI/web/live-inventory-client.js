(function(root){
'use strict';

const quantities = {
  quantity: 'quantity', availableQuantity: 'available_quantity',
  allocationQuantity: 'allocation_quantity', freezeQuantity: 'freeze_quantity',
  waitMoveInQuantity: 'wait_move_in_quantity', waitMoveOutQuantity: 'wait_move_out_quantity'
};
const maxId = '9223372036854775807';
const validId = (value, allowZero=false) => typeof value === 'string' &&
  ((allowZero && value === '0') || /^[1-9]\d{0,18}$/.test(value)) &&
  (value.length < maxId.length || value <= maxId);
const larger = (a,b) => a.length === b.length ? a > b : a.length > b.length;
const count = n => Number.isSafeInteger(n) && n >= 0;
const object = o => o !== null && typeof o === 'object' && !Array.isArray(o);
const businessReads = new Set(['healthLive','healthReady','warehouses','warehouse','integrity','order','orderLocations','datasets','businessOrders','orderActions','businessLocations','manifest','quality','chunk','job']);
const businessWrites = new Set(['createJob','cancelJob']);

function businessResponse(command,data) {
  const op=command.operation;
  const invalid=()=>{throw failure('invalid_business_response');};
  if(op==='chunk'){if(!Array.isArray(data))invalid();return data;}
  if(!object(data))invalid();
  if(['warehouse','integrity','order','orderLocations','businessOrders','orderActions','businessLocations','job','manifest'].includes(op)
      && String(data.warehouse_id)!=='108')invalid();
  if(command.datasetId && op!=='quality' && data.dataset_id!==command.datasetId)invalid();
  if(command.orderCode && data.order_code!==command.orderCode)invalid();
  if(command.jobId && data.job_id!==command.jobId)invalid();
  const lists={warehouses:'warehouses',datasets:'datasets',businessOrders:'orders',orderActions:'actions',businessLocations:'locations',orderLocations:'locations',order:'planned_waypoints',manifest:'chunks'};
  if(lists[op] && (!Array.isArray(data[lists[op]])||data[lists[op]].some(row=>!object(row))))invalid();
  for(const field of op==='order'?['observed_events','items','inactive_items']:op==='orderActions'?['segments']:op==='manifest'?['resources']:[]){
    if(!Array.isArray(data[field])||data[field].some(row=>!object(row)))invalid();
  }
  if(op==='warehouse'&&!object(data.warehouse)||op==='integrity'&&!object(data.counts))invalid();
  if((op==='healthLive'||op==='healthReady')&&typeof data.status!=='string')invalid();
  if(op==='datasets'&&data.datasets.some(r=>String(r.warehouse_id)!=='108'||typeof r.dataset_id!=='string'||!r.dataset_id||
    !Number.isSafeInteger(r.start_ts_ms)||!Number.isSafeInteger(r.end_ts_ms)||r.start_ts_ms<0||r.end_ts_ms<=r.start_ts_ms||r.end_ts_ms>8640000000000000))invalid();
  if(op==='createJob' && (typeof data.job_id!=='string'||!data.job_id))invalid();
  return data;
}

function failure(code, status=0, retryAfter=0) {
  return Object.assign(new Error(code), {code, status, retryAfter});
}
function requireData(condition) {
  if (!condition) throw failure('invalid_inventory_response');
}
function amounts(row, empty=false) {
  const result = {};
  for (const [key, raw] of Object.entries(quantities)) {
    const value = row[raw];
    requireData(value === null || Number.isSafeInteger(value));
    // Zero is established only when the join returned no inventory rows.
    if (empty) requireData(value === null || value === 0);
    result[key] = empty ? 0 : value;
  }
  return result;
}
function stockCounts(row) {
  requireData(object(row) && count(row.inventory_record_count) && count(row.sku_count) &&
    row.sku_count <= row.inventory_record_count);
  requireData(row.inventory_updated_at_utc8 === null || typeof row.inventory_updated_at_utc8 === 'string');
  return {recordCount:row.inventory_record_count, skuCount:row.sku_count, updatedAtMax:row.inventory_updated_at_utc8};
}
function location(row, withItems) {
  requireData(object(row) && validId(row.location_id) && (row.location_code === null || typeof row.location_code === 'string'));
  const stock = withItems ? row : row.inventory;
  const counts = stockCounts(stock);
  const totals = amounts(stock, counts.recordCount === 0);
  const state = totals.quantity === 0 ? 'empty' : totals.quantity > 0 ? 'occupied' : 'unknown';
  const {inventory, items, ...fields} = row;
  for (const key of ['location_length','location_width','location_height']) fields[key+'_m'] = row[key];
  const result = {
    id:row.location_id, code:row.location_code, warehouseId:'108', warehouseCode:'GHS_CA_US',
    state, emptyReason:counts.recordCount === 0 ? 'no_inventory_record' : null,
    quantity:totals.quantity, availableQuantity:totals.availableQuantity, ...counts, totals, fields
  };
  if (withItems) {
    requireData(Array.isArray(items) && items.length === counts.recordCount);
    const ids = new Set();
    const skus = new Set();
    result.items = items.map(item => {
      requireData(object(item) && validId(item.inventory_item_id) && !ids.has(item.inventory_item_id));
      requireData(item.sku === null || typeof item.sku === 'string');
      requireData(item.updated_at_utc8 === null || typeof item.updated_at_utc8 === 'string');
      ids.add(item.inventory_item_id);
      if (item.sku !== null && item.sku !== '') skus.add(item.sku);
      return {id:item.inventory_item_id, sku:item.sku, updatedAt:item.updated_at_utc8, ...amounts(item)};
    });
    requireData(skus.size === counts.skuCount);
  }
  return result;
}
function parse(command, data) {
  requireData(object(data) && data.warehouse_id === '108' && data.source_mode === 'adb');
  requireData(typeof data.source_read_at_utc === 'string' && Number.isFinite(Date.parse(data.source_read_at_utc)) &&
    typeof data.freshness_status === 'string' && data.freshness_status.length > 0 &&
    (data.complete_through_utc === null || typeof data.complete_through_utc === 'string' && Number.isFinite(Date.parse(data.complete_through_utc))));
  const source = {
    mode:'api', sourceMode:data.source_mode, exportedAt:data.source_read_at_utc, readAt:data.source_read_at_utc,
    freshnessStatus:data.freshness_status, completeThrough:data.complete_through_utc, inventoryUpdatedAtMax:null
  };
  if (command.operation === 'page') {
    requireData(Array.isArray(data.locations) && data.locations.length <= command.limit);
    const rows = data.locations.map(row => location(row,false));
    let previous = command.cursor;
    for (const row of rows) {
      requireData(larger(row.id,previous));
      previous = row.id;
    }
    const nextCursor = data.next_after_location_id;
    requireData(nextCursor === null || (rows.length > 0 && nextCursor === previous));
    return {rows, nextCursor, source};
  }
  if (command.operation === 'detail') {
    const record = location(data.inventory,true);
    requireData(record.id === command.locationId);
    source.inventoryUpdatedAtMax = record.updatedAtMax;
    // This identifies the WMS record only. CAD bindings are verified by the caller.
    return {location:record, mappingStatus:'mapped', source};
  }
  requireData(command.operation === 'summary');
  const stock = data.inventory, counts = stockCounts(stock);
  const buckets = [stock.location_count,stock.stocked_location_count,stock.empty_location_count,stock.unverified_location_count];
  requireData(buckets.every(count) && buckets[0] === buckets[1]+buckets[2]+buckets[3]);
  source.inventoryUpdatedAtMax = counts.updatedAtMax;
  return {source, summary:{...counts, ...amounts(stock), locationCount:buckets[0], occupiedCount:buckets[1],
    emptyCount:buckets[2], unknownCount:buckets[3]}};
}

function createClient({send, now=Date.now, setTimer=setTimeout, clearTimer=clearTimeout}) {
  const cache = new Map(), pending = new Map(), waiting = new Map();
  const spacing = 5000, ttl = 60000;
  // Native order reads may run for 65s; allow the bridge another 10s to deliver their result.
  const timeoutFor=op=>op==='order'||op==='orderLocations'?75000:20000;
  const prefix = 'inv-'+now().toString(36)+'-'+Math.random().toString(36).slice(2,8)+'-';
  const queue=[];
  let nextStart = 0, serial = 0;
  let wake=null;
  function pump(){
    if(wake!==null||!queue.length)return;
    const wait=nextStart-now();
    if(wait>0){wake=setTimer(()=>{wake=null;pump();},wait);return;}
    const ticket=queue.shift();
    if(now()+ticket.timeout>ticket.deadline)ticket.reject(failure('inventory_rate_limited',429));
    else{nextStart=now()+spacing;ticket.start();}
    pump();
  }
  function scheduled(command,deadline){
    return new Promise((resolve,reject)=>{
      const timeout=timeoutFor(command.operation);
      if(nextStart+queue.length*spacing+timeout>deadline)return reject(failure('inventory_rate_limited',429));
      queue.push({deadline,timeout,reject,start:()=>resolve(dispatch(command))});pump();
    });
  }
  function receive(response) {
    const callback = response && waiting.get(response.requestId);
    if (callback) callback(response);
  }
  function dispatch(command) {
    return new Promise((resolve,reject) => {
      const requestId = prefix+(++serial);
      const timer = setTimer(() => {
        waiting.delete(requestId);
        reject(failure('inventory_timeout'));
      },timeoutFor(command.operation));
      function finish(fn,value) {
        if (!waiting.delete(requestId)) return;
        clearTimer(timer);
        fn(value);
      }
      waiting.set(requestId, response => {
        if (response.ok === true && (response.status === 200 || (businessWrites.has(command.operation)&&response.status===202))) return finish(resolve,response.data);
        const status = Number.isInteger(response.status) ? response.status : 0;
        const code = response.data?.detail?.code || response.error;
        const retryAfter = Number.isFinite(response.retryAfter) ? Math.max(0,response.retryAfter) : 0;
        if (status === 429 || (status===503 && retryAfter>0)) nextStart = Math.max(nextStart,now()+Math.max(spacing,retryAfter*1000));
        finish(reject,failure(typeof code === 'string' && code ? code : 'inventory_request_failed',status,retryAfter));
      });
      try {
        Promise.resolve(send({action:'inventoryApi',requestId,...command})).catch(() => finish(reject,failure('inventory_bridge_unavailable')));
      } catch {
        finish(reject,failure('inventory_bridge_unavailable'));
      }
    });
  }
  async function run(command) {
    const timeout=timeoutFor(command.operation);
    const deadline = now()+timeout*2+20000;
    for (let attempt=0; attempt<2; attempt++) {
      try {
        const data=await scheduled(command,deadline);
        return businessReads.has(command.operation)||businessWrites.has(command.operation)?businessResponse(command,data):parse(command,data);
      } catch (error) {
        if (businessWrites.has(command.operation)||error.status !== 429 || attempt > 0 || nextStart+timeout > deadline) throw error;
      }
    }
  }
  function request(command, options) {
    const key = JSON.stringify(command);
    if (pending.has(key)) return pending.get(key);
    const write=businessWrites.has(command.operation);
    const hit = write?null:cache.get(key);
    if (hit && !options?.refresh && hit.until > now()) return Promise.resolve(hit.data);
    if (pending.size >= 12) return Promise.reject(failure('inventory_queue_full',429));
    const promise = run(command).then(data => {
      if(!write && command.operation!=='chunk'){
        cache.delete(key);
        cache.set(key,{until:now()+ttl,data});
        if (cache.size > 64) cache.delete(cache.keys().next().value);
      }
      return data;
    }).finally(() => pending.delete(key));
    pending.set(key,promise);
    return promise;
  }
  function page(cursor='0', limit=20, options) {
    if (!validId(cursor,true) || !Number.isInteger(limit) || limit<1 || limit>500) return Promise.reject(failure('invalid_location_pagination',400));
    return request({operation:'page',cursor,limit},options);
  }
  function detail(locationId, options) {
    if (!validId(locationId)) return Promise.reject(failure('invalid_location_id',400));
    return request({operation:'detail',locationId},options);
  }
  function business(operation,params={},options={}) {
    if((!businessReads.has(operation)&&!businessWrites.has(operation))||!object(params)||
        ['action','operation','requestId'].some(key=>Object.hasOwn(params,key)))return Promise.reject(failure('invalid_business_request',400));
    return request({...params,operation},options);
  }
  async function lookupLocations(query){
    if(typeof query!=='string'||!query.trim()||query.length>128)throw failure('invalid_location_search');
    const data=await dispatch({operation:'lookupLocations',query:query.trim()});
    if(data?.warehouse_id!=='108'||!Array.isArray(data.locations)||data.locations.length>10)throw failure('invalid_location_search_response');
    return data.locations.map(row=>{
      if(!validId(row?.location_id)||typeof row.location_code!=='string'||!row.location_code)throw failure('invalid_location_search_response');
      return {id:row.location_id,code:row.location_code};
    });
  }
  // The native scene applies the 500 rows before acknowledging the cursor.
  // Only this compact progress record persists across pages and pause/resume.
  const sync={running:false,inFlight:false,cursor:'0',rows:0,pages:0,rounds:0,lastCompleteAt:null,lastError:null};
  let sceneTimer=null,sceneDue=0,failures=0;
  function scheduleScene(){
    if(!sync.running||sync.inFlight||sceneTimer!==null)return;
    const delay=Math.max(0,sceneDue-now(),nextStart-now());
    sceneTimer=setTimer(readScenePage,Math.min(delay,2147483647));
  }
  async function readScenePage(){
    sceneTimer=null;
    if(!sync.running)return;
    if(queue.length||pending.size){
      sceneDue=Math.max(sceneDue,now()+250);
      scheduleScene();return;
    }
    if(now()<Math.max(sceneDue,nextStart)){scheduleScene();return;}
    if(sync.cursor==='0' && sync.lastCompleteAt!==null){sync.rows=0;sync.pages=0;}
    sync.inFlight=true;
    nextStart=now()+spacing;
    try{
      const page=await dispatch({operation:'scenePage',cursor:sync.cursor,limit:500});
      const next=page?.next_after_location_id;
      if(page?.warehouse_id!=='108'||!count(page.row_count)||page.row_count>500||
          !(next===null||(page.row_count>0&&validId(next)&&larger(next,sync.cursor))))throw failure('invalid_scene_page');
      sync.rows+=page.row_count;sync.pages++;
      sync.cursor=next??'0';sync.lastError=null;failures=0;
      if(next===null){sync.rounds++;sync.lastCompleteAt=now();sceneDue=now()+60000;}
    }catch(error){
      sync.lastError={code:error.code||'scene_read_failed',status:error.status||0};
      failures=Math.min(failures+1,7);
      sceneDue=now()+Math.max((error.retryAfter||0)*1000,Math.min(300000,spacing*2**(failures-1)));
    }finally{sync.inFlight=false;scheduleScene();}
  }
  function startSceneSync(){
    if(sync.running)return;
    sync.running=true;sceneDue=Math.max(sceneDue,now()+250);scheduleScene();
  }
  function stopSceneSync(){
    sync.running=false;
    if(sceneTimer!==null)clearTimer(sceneTimer);
    sceneTimer=null;
  }
  const sceneSyncStatus=()=>({...sync,lastError:sync.lastError&&{...sync.lastError}});
  return {summary:options=>request({operation:'summary'},options),page,detail,receive,business,lookupLocations,startSceneSync,stopSceneSync,sceneSyncStatus};
}
if (typeof module !== 'undefined' && module.exports) module.exports = {createClient,parse};
else {
  const client = createClient({send:command => root.ue.twin.command(JSON.stringify(command))});
  root.GHSLiveInventory = client;
  root.twinInventoryResponse = client.receive;
}
})(typeof window !== 'undefined' ? window : globalThis);

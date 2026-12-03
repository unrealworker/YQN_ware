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

const warehouseCodes={'108':'GHS_CA_US','66':'MPR_NJ_US'};
function businessResponse(command,data,warehouseId) {
  const op=command.operation;
  const invalid=()=>{throw failure('invalid_business_response');};
  const foreign=row=>row?.warehouse_id!=null && String(row.warehouse_id)!==warehouseId;
  if(op==='chunk'){if(!Array.isArray(data)||data.some(foreign))invalid();return data;}
  if(!object(data))invalid();
  if(foreign(data))invalid();
  if(['warehouse','integrity','order','orderLocations','businessOrders','orderActions','businessLocations','job','manifest'].includes(op)
      && String(data.warehouse_id)!==warehouseId)invalid();
  if(command.datasetId && op!=='quality' && data.dataset_id!==command.datasetId)invalid();
  if(command.orderCode && data.order_code!==command.orderCode)invalid();
  if(command.jobId && data.job_id!==command.jobId)invalid();
  const lists={warehouses:'warehouses',datasets:'datasets',businessOrders:'orders',orderActions:'actions',businessLocations:'locations',orderLocations:'locations',order:'planned_waypoints',manifest:'chunks'};
  if(lists[op] && (!Array.isArray(data[lists[op]])||data[lists[op]].some(row=>!object(row)||(op!=='warehouses'&&foreign(row)))))invalid();
  for(const field of op==='order'?['observed_events','items','inactive_items']:op==='orderActions'?['segments']:op==='manifest'?['resources']:[]){
    if(!Array.isArray(data[field])||data[field].some(row=>!object(row)||foreign(row)))invalid();
  }
  if(op==='warehouse'&&(!object(data.warehouse)||foreign(data.warehouse)||data.warehouse.warehouse_code!=null&&data.warehouse.warehouse_code!==warehouseCodes[warehouseId])||op==='integrity'&&!object(data.counts))invalid();
  if((op==='healthLive'||op==='healthReady')&&typeof data.status!=='string')invalid();
  if(op==='datasets'&&data.datasets.some(r=>String(r.warehouse_id)!==warehouseId||typeof r.dataset_id!=='string'||!r.dataset_id||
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
function location(row, withItems,warehouseId) {
  requireData(object(row) && validId(row.location_id) && (row.location_code === null || typeof row.location_code === 'string'));
  requireData(row.warehouse_id==null||String(row.warehouse_id)===warehouseId);
  const stock = withItems ? row : row.inventory;
  requireData(stock?.warehouse_id==null||String(stock.warehouse_id)===warehouseId);
  const counts = stockCounts(stock);
  const totals = amounts(stock, counts.recordCount === 0);
  const state = totals.quantity === 0 ? 'empty' : totals.quantity > 0 ? 'occupied' : 'unknown';
  const {inventory, items, ...fields} = row;
  for (const key of ['location_length','location_width','location_height']) fields[key+'_m'] = row[key];
  const result = {
    id:row.location_id, code:row.location_code, warehouseId, warehouseCode:warehouseCodes[warehouseId],
    state, emptyReason:counts.recordCount === 0 ? 'no_inventory_record' : null,
    quantity:totals.quantity, availableQuantity:totals.availableQuantity, ...counts, totals, fields
  };
  if (withItems) {
    requireData(Array.isArray(items) && items.length === counts.recordCount);
    const ids = new Set();
    const skus = new Set();
    result.items = items.map(item => {
      requireData(object(item) && validId(item.inventory_item_id) && !ids.has(item.inventory_item_id));
      requireData(item.warehouse_id==null||String(item.warehouse_id)===warehouseId);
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
function parse(command, data,warehouseId='108') {
  requireData(Object.hasOwn(warehouseCodes,warehouseId) && object(data) && data.warehouse_id === warehouseId &&
    (data.source_mode === 'adb' || data.source_mode === 'odps'));
  requireData(typeof data.source_read_at_utc === 'string' && Number.isFinite(Date.parse(data.source_read_at_utc)) &&
    typeof data.freshness_status === 'string' && data.freshness_status.length > 0 &&
    (data.complete_through_utc === null || typeof data.complete_through_utc === 'string' && Number.isFinite(Date.parse(data.complete_through_utc))));
  const source = {
    mode:'api', warehouseId, sourceMode:data.source_mode, sourcePartition:data.source_partition??null, exportedAt:data.source_read_at_utc, readAt:data.source_read_at_utc,
    freshnessStatus:data.freshness_status, completeThrough:data.complete_through_utc, inventoryUpdatedAtMax:null
  };
  if (command.operation === 'page') {
    requireData(Array.isArray(data.locations) && data.locations.length <= command.limit);
    const rows = data.locations.map(row => location(row,false,warehouseId));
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
    const record = location(data.inventory,true,warehouseId);
    requireData(record.id === command.locationId);
    source.inventoryUpdatedAtMax = record.updatedAtMax;
    // This identifies the WMS record only. CAD bindings are verified by the caller.
    return {location:record, mappingStatus:'mapped', source};
  }
  requireData(command.operation === 'summary');
  const stock = data.inventory, counts = stockCounts(stock);
  requireData(stock.warehouse_id==null||String(stock.warehouse_id)===warehouseId);
  const buckets = [stock.location_count,stock.stocked_location_count,stock.empty_location_count,stock.unverified_location_count];
  requireData(buckets.every(count) && buckets[0] === buckets[1]+buckets[2]+buckets[3]);
  source.inventoryUpdatedAtMax = counts.updatedAtMax;
  return {source, summary:{...counts, ...amounts(stock), locationCount:buckets[0], occupiedCount:buckets[1],
    emptyCount:buckets[2], unknownCount:buckets[3]}};
}

// Only consecutive bound zone IDs share a preload. Missing IDs stay on the regular scan.
function floorZoneRanges(directory){
  if(directory?.schemaVersion!==1||!object(directory.zones))return [];
  const ids=new Set();
  for(const zone of Object.values(directory.zones)){
    if(validId(zone?.locationId)&&count(zone.palletCount)&&zone.palletCount>0)ids.add(zone.locationId);
  }
  const ranges=[];
  for(const id of [...ids].sort((a,b)=>larger(a,b)?1:-1)){
    const previous=String(BigInt(id)-1n);
    const last=ranges[ranges.length-1];
    if(last&&last.endCursor===previous&&last.limit<20){last.endCursor=id;last.limit++;}
    else ranges.push({cursor:previous,endCursor:id,limit:1});
  }
  return ranges;
}

const validPartition=partition=>typeof partition==='string' && /^[0-9]{8}$/.test(partition);
function pagingSource(mode,partition) {
  if (mode==='adb') return {sourceMode:mode};
  if (mode==='odps' && validPartition(partition)) return {sourceMode:mode,sourcePartition:partition};
  throw failure('invalid_pagination_source');
}
function checkPageSource(command,source) {
  if(command.sourceMode && (command.sourceMode!==source.sourceMode||command.sourcePartition!==source.sourcePartition))
    throw failure('inventory_source_changed');
}

function createClient({send, warehouseId='108', floorZones, now=Date.now, setTimer=setTimeout, clearTimer=clearTimeout}) {
  const supported=Object.hasOwn(warehouseCodes,warehouseId);
  const sceneBindings=warehouseId==='108';
  const cache = new Map(), pending = new Map(), waiting = new Map();
  const continuations=new Map();
  let latestSource=null,latestSourceAt=0;
  const spacing = 5000, ttl = 60000;
  // Allow the native 35s inventory and 65s order reads time to deliver their result.
  const timeouts={summary:40000,page:40000,detail:40000,scenePage:40000,sceneSyncPlan:3000,order:75000,orderLocations:75000};
  const timeoutFor=op=>timeouts[op]||20000;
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
        if (status===429 || ([503,504].includes(status) && retryAfter>0)) nextStart = Math.max(nextStart,now()+Math.max(spacing,retryAfter*1000));
        finish(reject,failure(typeof code === 'string' && code ? code : 'inventory_request_failed',status,retryAfter));
      });
      try {
        Promise.resolve(send({action:'inventoryApi',requestId,...command,warehouseId})).catch(() => finish(reject,failure('inventory_bridge_unavailable')));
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
        return businessReads.has(command.operation)||businessWrites.has(command.operation)?businessResponse(command,data,warehouseId):parse(command,data,warehouseId);
      } catch (error) {
        if (businessWrites.has(command.operation)||error.status !== 429 || attempt > 0 || nextStart+timeout > deadline) throw error;
      }
    }
  }
  function freshData(key) {
    const hit=cache.get(key);
    return hit && hit.until>now() ? hit.data : undefined;
  }
  function request(command, options) {
    if(!supported)return Promise.reject(failure('unsupported_warehouse',400));
    const key = JSON.stringify(command);
    if (pending.has(key)) return pending.get(key);
    const write=businessWrites.has(command.operation);
    if (!write && !options?.refresh) {
      const data=freshData(key);
      if (data!==undefined) return Promise.resolve(data);
    }
    if (command.operation==='page' && options?.refresh) cache.delete(key);
    if (pending.size >= 12) return Promise.reject(failure('inventory_queue_full',429));
    const startedAt=now();
    const promise = run(command).then(data => {
      const hasPagingSource=data?.source?.sourceMode==='adb'||validPartition(data?.source?.sourcePartition);
      if(command.operation==='summary'&&!hasPagingSource&&startedAt>=latestSourceAt){
        latestSource=null;latestSourceAt=startedAt;
      }
      if(command.operation==='page'||command.operation==='summary'&&hasPagingSource){
        const source=pagingSource(data.source.sourceMode,data.source.sourcePartition);
        checkPageSource(command,source);
        if ((command.operation==='summary'||command.cursor==='0') && !command.sourceMode && startedAt>=latestSourceAt){
          latestSource=source;latestSourceAt=startedAt;
        }
        if(data.nextCursor){
          const prior=continuations.get(data.nextCursor);
          const ambiguous=prior!==undefined && (!prior||prior.sourceMode!==source.sourceMode||prior.sourcePartition!==source.sourcePartition);
          continuations.delete(data.nextCursor);continuations.set(data.nextCursor,ambiguous?null:source);
          if(continuations.size>64)continuations.delete(continuations.keys().next().value);
        }
      }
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
  function pageCommand(cursor,limit,options) {
    if (!validId(cursor,true) || !Number.isInteger(limit) || limit<1 || limit>500) throw failure('invalid_location_pagination',400);
    let source;
    if(options?.sourceMode){
      source=pagingSource(options.sourceMode,options.sourcePartition);
    }else if(cursor!=='0'){
      source=continuations.get(cursor);
      if(!source)throw failure('unknown_location_cursor',400);
    }
    return {operation:'page',cursor,limit,...source};
  }
  function page(cursor='0',limit=20,options) {
    try { return request(pageCommand(cursor,limit,options),options); }
    catch(error) { return Promise.reject(error); }
  }
  function cachedPage(cursor='0',limit=20,options) {
    try { return freshData(JSON.stringify(pageCommand(cursor,limit,options))); }
    catch { return undefined; }
  }
  function detail(locationId, options) {
    if (!validId(locationId)) return Promise.reject(failure('invalid_location_id',400));
    return request({operation:'detail',locationId},options);
  }
  function business(operation,params={},options={}) {
    if((!businessReads.has(operation)&&!businessWrites.has(operation))||!object(params)||
        ['action','operation','requestId','warehouseId','warehouse_id'].some(key=>Object.hasOwn(params,key)))return Promise.reject(failure('invalid_business_request',400));
    return request({...params,operation},options);
  }
  async function lookupLocations(query){
    if(!sceneBindings)return [];
    if(typeof query!=='string'||!query.trim()||query.length>128)throw failure('invalid_location_search');
    const data=await dispatch({operation:'lookupLocations',query:query.trim()});
    if(data?.warehouse_id!=='108'||!Array.isArray(data.locations)||data.locations.length>10)throw failure('invalid_location_search_response');
    return data.locations.map(row=>{
      if(!validId(row?.location_id)||typeof row.location_code!=='string')throw failure('invalid_location_search_response');
      return {id:row.location_id,code:row.location_code};
    });
  }
  // The native scene applies each page before acknowledging its count and cursor.
  const firstBatch=20;
  const floorRanges=sceneBindings?floorZoneRanges(floorZones):[];
  const sync={running:false,inFlight:false,phase:'planning',cursor:'0',limit:firstBatch,rows:0,pages:0,rounds:0,lastCompleteAt:null,lastError:null,
    floorPreload:floorRanges.length?'pending':'none'};
  let floorDue=false,floorAttempts=0;
  const sceneListeners=new Set();
  const sceneSyncStatus=()=>({...sync,lastError:sync.lastError&&{...sync.lastError}});
  function notifyScene(){for(const callback of sceneListeners)callback(sceneSyncStatus());}
  function subscribeSceneSync(callback){sceneListeners.add(callback);return ()=>sceneListeners.delete(callback);}
  let sceneTimer=null,sceneDue=0,failures=0,startCursor=null,roundSource=null;
  function beginRound(){
    roundSource=null;
    Object.assign(sync,{phase:startCursor==='0'?'full':'priority',cursor:startCursor,limit:firstBatch,rows:0,pages:0});
  }
  async function readScenePlan(){
    sync.inFlight=true;
    try{
      const plan=await dispatch({operation:'sceneSyncPlan'});
      startCursor=plan?.warehouse_id==='108'&&validId(plan.start_after_location_id,true)?plan.start_after_location_id:'0';
    }catch{startCursor='0';}
    sync.inFlight=false;beginRound();scheduleScene();notifyScene();
  }
  function scheduleScene(){
    if(!sync.running||sync.inFlight||startCursor===null||sceneTimer!==null)return;
    const delay=Math.max(0,sceneDue-now(),nextStart-now());
    sceneTimer=setTimer(readScenePage,Math.min(delay,2147483647));
  }
  async function scenePage(params){
    const command={operation:'scenePage',...roundSource,...params};
    const page=await dispatch(command);
    const next=page?.next_after_location_id;
    if(page?.warehouse_id!=='108'||!count(page.row_count)||page.row_count>params.limit||
        !(next===null||(page.row_count>0&&validId(next)&&larger(next,params.cursor)&&
          (!params.endCursor||larger(params.endCursor,next)))))throw failure('invalid_scene_page');
    const source=pagingSource(page.source_mode,page.source_partition);
    checkPageSource(command,source);
    roundSource=source;
    return page;
  }
  async function preloadFloorRange(){
    const range=floorRanges[0];
    floorDue=false;floorAttempts++;sync.floorPreload='reading';notifyScene();
    try{
      const page=await scenePage(range);
      const next=page.next_after_location_id;
      if(next===null)floorRanges.shift();
      else{range.cursor=next;range.limit=Number(BigInt(range.endCursor)-BigInt(next));}
      sync.floorPreload=floorRanges.length?'partial':'complete';
    }catch{sync.floorPreload='failed';}
    // Further attempts require another successful main page and a free foreground slot.
  }
  async function readScenePage(){
    sceneTimer=null;
    if(!sync.running)return;
    if(queue.length||pending.size){
      sceneDue=Math.max(sceneDue,now()+250);
      scheduleScene();return;
    }
    if(now()<Math.max(sceneDue,nextStart)){scheduleScene();return;}
    if(sync.phase==='complete'){beginRound();notifyScene();}
    sync.inFlight=true;
    nextStart=now()+spacing;
    try{
      if(!roundSource && sync.cursor!=='0'){
        if(latestSource && latestSourceAt+ttl>now())roundSource=latestSource;
        else{
          // A bound CAD start is a middle page. Discover the service's current partition first.
          // The normal prefix scan will count this row once, after the priority scan.
          await scenePage({cursor:'0',limit:1});
          return;
        }
      }
      if(floorDue){await preloadFloorRange();return;}
      const command={cursor:sync.cursor,limit:sync.limit};
      if(sync.phase==='prefix')command.endCursor=startCursor;
      const page=await scenePage(command);
      const next=page.next_after_location_id;
      sync.rows+=page.row_count;sync.pages++;
      sync.lastError=null;failures=0;sync.limit=Math.min(500,sync.limit*2);
      if(next!==null)sync.cursor=next;
      else if(sync.phase==='priority'){sync.phase='prefix';sync.cursor='0';}
      else{sync.phase='complete';sync.rounds++;sync.lastCompleteAt=now();sceneDue=now()+60000;}
      floorDue=sync.rounds===0&&floorRanges.length>0&&floorAttempts<4;
    }catch(error){
      sync.lastError={code:error.code||'scene_read_failed',status:error.status||0};
      if(sync.lastError.code==='inventory_source_changed'){
        latestSource=null;floorDue=false;beginRound();
      }
      if(error.status===504||/timeout|timed_out|deadline/.test(sync.lastError.code)){
        sync.limit=Math.max(firstBatch,Math.floor(sync.limit/2));
      }
      failures=Math.min(failures+1,7);
      sceneDue=now()+Math.max((error.retryAfter||0)*1000,Math.min(300000,spacing*2**(failures-1)));
    }finally{sync.inFlight=false;scheduleScene();notifyScene();}
  }
  function startSceneSync(){
    if(sync.running||!sceneBindings)return;
    sync.running=true;sceneDue=Math.max(sceneDue,now()+250);
    if(startCursor===null&&!sync.inFlight)readScenePlan();else scheduleScene();
    notifyScene();
  }
  function stopSceneSync(){
    if(!sync.running)return;
    sync.running=false;
    if(sceneTimer!==null)clearTimer(sceneTimer);
    sceneTimer=null;notifyScene();
  }
  return {warehouseId,warehouseCode:warehouseCodes[warehouseId],sceneBindings,summary:options=>request({operation:'summary'},options),page,cachedPage,detail,receive,business,lookupLocations,startSceneSync,stopSceneSync,sceneSyncStatus,subscribeSceneSync};
}
if (typeof module !== 'undefined' && module.exports) module.exports = {createClient,parse};
else {
  const idParam=/(?:^|[?&])warehouseId=([^&]*)/.exec(root.location?.search||'');
  const warehouseId=idParam?idParam[1]:'108';
  const client = createClient({warehouseId,floorZones:warehouseId==='108'?root.GHSFloorZones:null,send:command => root.ue.twin.command(JSON.stringify(command))});
  root.GHSLiveInventory = client;
  root.twinInventoryResponse = client.receive;
}
})(typeof window !== 'undefined' ? window : globalThis);

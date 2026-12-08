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
const pageStates = new Set(['all','occupied','empty','unknown']);
const continuationKey = (state,cursor) => JSON.stringify([state || 'all',cursor]);
const count = n => Number.isSafeInteger(n) && n >= 0;
const object = o => o !== null && typeof o === 'object' && !Array.isArray(o);
const businessReads = new Set(['healthLive','healthReady','warehouses','warehouse','integrity','order','orderLocations','datasets','businessOrders','orderActions','businessLocations','manifest','quality','chunk','job']);
const warehouseChecks = new Set(['warehouse','warehouses','integrity','healthLive','healthReady']);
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
  if (command.operation === 'locationSnapshot') {
    requireData(data.source_mode !== 'odps' || validPartition(data.source_partition));
    const record = location(data.location,false,warehouseId);
    requireData(record.id === command.locationId);
    source.inventoryUpdatedAtMax = record.updatedAtMax;
    return record.recordCount===0
      ? {location:{...record,items:[]},mappingStatus:'mapped',source,itemsStatus:'ready'}
      : {location:record,mappingStatus:'mapped',source,itemsStatus:'unloaded'};
  }
  if (command.operation === 'page') {
    requireData(command.stateFilter === undefined || pageStates.has(command.stateFilter));
    requireData(Array.isArray(data.locations) && data.locations.length <= command.limit);
    const rows = data.locations.map(row => location(row,false,warehouseId));
    let previous = command.cursor;
    for (const row of rows) {
      requireData(larger(row.id,previous));
      requireData(!command.stateFilter || command.stateFilter === 'all' || row.state === command.stateFilter);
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

// The native snapshot owns location pages and searches. Store the independent
// overview, individual SKU details and warehouse checks in a per-warehouse DB.
function warehouseStore(warehouseId) {
  if (!root.indexedDB) return null;
  let opened;
  function database() {
    if (!opened) opened=new Promise((resolve,reject)=>{
      const request=root.indexedDB.open('warehouse-inventory-v1-'+warehouseId,1);
      request.onupgradeneeded=()=>request.result.createObjectStore('responses');
      request.onsuccess=()=>resolve(request.result);
      request.onerror=()=>reject(request.error);
    });
    return opened;
  }
  async function access(mode,operation) {
    const db=await database();
    return new Promise((resolve,reject)=>{
      const transaction=db.transaction('responses',mode);
      const result=operation(transaction.objectStore('responses'));
      transaction.oncomplete=()=>resolve(result());
      transaction.onabort=()=>reject(transaction.error||failure('inventory_cache_unavailable'));
    });
  }
  return {
    read(key){return access('readonly',store=>{
      const record=store.get(key),revision=store.get('revision');
      return ()=>({data:record.result,revision:revision.result||0});
    });},
    write(key,data,expectedRevision){return access('readwrite',store=>{
      const revision=store.get('revision');
      revision.onsuccess=()=>{if((revision.result||0)===expectedRevision)store.put(data,key);};
      return ()=>undefined;
    });},
    replace(summaryKey,data){return access('readwrite',store=>{
      const revision=store.get('revision');
      revision.onsuccess=()=>{
        store.clear();store.put((revision.result||0)+1,'revision');store.put(data,summaryKey);
      };
      return ()=>undefined;
    });}
  };
}

function createClient({send, warehouseId='108', now=Date.now, setTimer=setTimeout, clearTimer=clearTimeout, store=warehouseStore(warehouseId)}) {
  const supported=Object.hasOwn(warehouseCodes,warehouseId);
  const sceneBindings=supported;
  const cache = new Map(), pending = new Map(), waiting = new Map();
  const continuations=new Map();
  const spacing = 5000, ttl = 60000;
  const inventoryCache=new Map();
  const locationCache=new Map();
  let generation=0, overviewRefresh=null, summaryRead=null;
  // Allow the native 35s inventory and 65s order reads time to deliver their result.
  // Scene completion includes four rendered frames per changed rack after the snapshot arrives.
  const timeouts={summary:40000,page:300000,lookupLocations:300000,locationSnapshot:300000,detail:40000,sceneSync:1800000,order:75000,orderLocations:75000};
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
        const data=['page','locationSnapshot'].includes(command.operation)?await dispatch(command):await scheduled(command,deadline);
        return businessReads.has(command.operation)||businessWrites.has(command.operation)?businessResponse(command,data,warehouseId):parse(command,data,warehouseId);
      } catch (error) {
        if (!businessReads.has(command.operation)||warehouseChecks.has(command.operation)||error.status !== 429 || attempt > 0 || nextStart+timeout > deadline) throw error;
      }
    }
  }
  function freshData(key) {
    const hit=cache.get(key);
    return hit && hit.until>now() ? hit.data : undefined;
  }
  const summaryCommand={operation:'summary'};
  const summaryKey=JSON.stringify(summaryCommand);
  function readSummary() {
    if (!summaryRead) summaryRead=run(summaryCommand).finally(()=>{summaryRead=null;});
    return summaryRead;
  }
  const hasItems=data=>Array.isArray(data?.location?.items);
  const sameSource=(a,b)=>a?.sourceMode===b?.sourceMode && a?.sourcePartition===b?.sourcePartition;
  function detailIsCurrent(data) {
    const current=locationCache.get(data?.location?.id);
    if(!current)return true;
    const age=Date.parse(data.source.readAt)-Date.parse(current.source.readAt);
    return age>0 || age===0 && sameSource(data.source,current.source) && data.location.code===current.location.code;
  }
  function rememberLocation(data) {
    const id=data.location.id,current=locationCache.get(id);
    if(current){
      const age=Date.parse(data.source.readAt)-Date.parse(current.source.readAt);
      if(age<0 || age===0 && sameSource(data.source,current.source) && hasItems(current) && !hasItems(data))return current;
    }
    locationCache.delete(id);locationCache.set(id,data);
    while(locationCache.size>2000)locationCache.delete(locationCache.keys().next().value);
    return data;
  }
  function rememberInventory(key,data,command) {
    if(command?.operation==='page'){
      for(const row of data.rows)rememberLocation({location:row,mappingStatus:'mapped',source:data.source,itemsStatus:'unloaded'});
    }else if(command?.operation==='detail'||command?.operation==='locationSnapshot')rememberLocation(data);
    inventoryCache.set(key,data);
    // The durable store can restore any evicted response without calling WMS.
    if(store && inventoryCache.size>64)inventoryCache.delete(inventoryCache.keys().next().value);
    return data;
  }
  async function inventoryRead(command,key) {
    const current=generation;
    const durable=!['page','locationSnapshot'].includes(command.operation) && store;
    const record=durable?await durable.read(key):undefined;
    if(current!==generation)throw failure('inventory_source_changed');
    if(record?.data!==undefined && (command.operation!=='detail'||detailIsCurrent(record.data)))return rememberInventory(key,record.data,command);
    const data=command.operation==='summary'?await readSummary():await run(command);
    if(warehouseChecks.has(command.operation))data._inventoryReadAt=new Date(now()).toISOString();
    if(current!==generation)throw failure('inventory_source_changed');
    if(command.operation==='detail'&&!detailIsCurrent(data))throw failure('inventory_source_changed');
    if(command.operation==='page'){
      const source=pagingSource(data.source.sourceMode,data.source.sourcePartition);
      checkPageSource(command,source);
      if(data.nextCursor)continuations.set(continuationKey(command.stateFilter,data.nextCursor),source);
    }else if(durable){
      await durable.write(key,data,record.revision);
      if(current!==generation)throw failure('inventory_source_changed');
      // A newer local page can arrive while IndexedDB commits this response.
      if(command.operation==='detail'&&!detailIsCurrent(data))throw failure('inventory_source_changed');
    }
    return rememberInventory(key,data,command);
  }
  function request(command,options) {
    if(!supported)return Promise.reject(failure('unsupported_warehouse',400));
    const key=JSON.stringify(command);
    const inventory=['summary','detail','page','locationSnapshot'].includes(command.operation)||warehouseChecks.has(command.operation);
    if(inventory && inventoryCache.has(key) && (command.operation!=='detail'||detailIsCurrent(inventoryCache.get(key))))return Promise.resolve(inventoryCache.get(key));
    const token=inventory?generation+':'+key:key;
    if(pending.has(token))return pending.get(token);
    if(!inventory && !options?.refresh && !businessWrites.has(command.operation)){
      const data=freshData(key);
      if(data!==undefined)return Promise.resolve(data);
    }
    if(pending.size>=12)return Promise.reject(failure('inventory_queue_full',429));
    const read=inventory?inventoryRead(command,key):run(command).then(data=>{
      if(!businessWrites.has(command.operation) && command.operation!=='chunk'){
        cache.delete(key);cache.set(key,{until:now()+ttl,data});
        if(cache.size>64)cache.delete(cache.keys().next().value);
      }
      return data;
    });
    const result=read.finally(()=>pending.delete(token));
    pending.set(token,result);
    return result;
  }
  function pageCommand(cursor,limit,options) {
    if (!validId(cursor,true) || !Number.isInteger(limit) || limit<1 || limit>500) throw failure('invalid_location_pagination',400);
    const stateFilter=options?.stateFilter === undefined ? 'all' : options.stateFilter;
    if(!pageStates.has(stateFilter))throw failure('invalid_location_state',400);
    let source;
    if(options?.sourceMode){
      source=pagingSource(options.sourceMode,options.sourcePartition);
    }else if(cursor!=='0'){
      source=continuations.get(continuationKey(stateFilter,cursor));
      if(!source)throw failure('unknown_location_cursor',400);
    }
    return {operation:'page',cursor,limit,...source,...(stateFilter === 'all' ? {} : {stateFilter})};
  }
  function page(cursor='0',limit=20,options) {
    try { return request(pageCommand(cursor,limit,options),options); }
    catch(error) { return Promise.reject(error); }
  }
  function cachedPage(cursor='0',limit=20,options) {
    try { return inventoryCache.get(JSON.stringify(pageCommand(cursor,limit,options))); }
    catch { return undefined; }
  }
  function detail(locationId, options) {
    if (!validId(locationId)) return Promise.reject(failure('invalid_location_id',400));
    if(!supported)return Promise.reject(failure('unsupported_warehouse',400));
    const current=generation;
    function readCurrent(){
      if(current!==generation)throw failure('inventory_source_changed');
      // A newer page may have arrived while the native cache was being read.
      const cached=cachedLocation(locationId);
      if(cached && cached.location.recordCount===0){
        const complete=hasItems(cached)?cached:{...cached,location:{...cached.location,items:[]},itemsStatus:'ready'};
        rememberLocation(complete);
        return Promise.resolve(complete);
      }
      return request({operation:'detail',locationId},options);
    }
    if(cachedLocation(locationId))return readCurrent();
    // A scene selection can precede every browser page read. Ask the native
    // snapshot first so its proven empty locations never need a WMS request.
    return locationSnapshot(locationId).catch(error=>{
      if(!['inventory_snapshot_unavailable','inventory_snapshot_location_missing'].includes(error.code))throw error;
    }).then(readCurrent);
  }
  function cachedLocation(locationId) {
    if(!supported||!validId(locationId))return undefined;
    return locationCache.get(locationId)||inventoryCache.get(JSON.stringify({operation:'detail',locationId}));
  }
  function locationSnapshot(locationId) {
    if(!validId(locationId))return Promise.reject(failure('invalid_location_id',400));
    const cached=cachedLocation(locationId);
    return cached?Promise.resolve(cached):request({operation:'locationSnapshot',locationId});
  }
  function business(operation,params={},options={}) {
    if((!businessReads.has(operation)&&!businessWrites.has(operation))||!object(params)||
        ['action','operation','requestId','warehouseId','warehouse_id'].some(key=>Object.hasOwn(params,key)))return Promise.reject(failure('invalid_business_request',400));
    return request({...params,operation},options);
  }
  async function lookupLocations(query){
    if(!supported)return [];
    if(typeof query!=='string'||!query.trim()||query.length>128)throw failure('invalid_location_search');
    const data=await dispatch({operation:'lookupLocations',query:query.trim()});
    if(data?.warehouse_id!==warehouseId||!Array.isArray(data.locations)||data.locations.length>10)throw failure('invalid_location_search_response');
    return data.locations.map(row=>{
      if(!validId(row?.location_id)||typeof row.location_code!=='string')throw failure('invalid_location_search_response');
      return {id:row.location_id,code:row.location_code};
    });
  }
  const sync={running:false,inFlight:false,rows:0,mapped:0,rounds:0,lastCompleteAt:null,lastError:null,retryAt:null};
  const sceneListeners=new Set();
  const sceneSyncStatus=()=>({...sync,lastError:sync.lastError&&{...sync.lastError}});
  function notifyScene(){for(const callback of sceneListeners)callback(sceneSyncStatus());}
  function subscribeSceneSync(callback){sceneListeners.add(callback);return ()=>sceneListeners.delete(callback);}
  let sceneRead=null,sceneNotBefore=0;
  function readScene(refresh=false){
    if(sceneRead)return sceneRead;
    if(now()<sceneNotBefore)return Promise.reject(failure('inventory_rate_limited',429,(sceneNotBefore-now())/1000));
    sync.inFlight=true;
    sync.lastError=null;
    notifyScene();
    sceneRead=dispatch({operation:'sceneSync',refresh}).then(result=>{
      if(result?.warehouse_id!==warehouseId||!count(result.row_count)||!count(result.mapped_count))
        throw failure('invalid_scene_sync_response');
      sync.rows=result.row_count;
      sync.mapped=result.mapped_count;
      sync.rackMapped=count(result.rack_mapped_count)?result.rack_mapped_count:null;
      sync.rackOccupied=count(result.rack_occupied_count)?result.rack_occupied_count:null;
      sync.rounds++;
      sync.lastCompleteAt=now();
      return result;
    }).catch(error=>{
      sync.lastError={code:error.code||'scene_sync_failed',status:error.status||0};
      if(error.retryAfter || error.status===429)sceneNotBefore=now()+(error.retryAfter||60)*1000;
      throw error;
    }).finally(()=>{
      sync.inFlight=false;sceneRead=null;notifyScene();
    });
    return sceneRead;
  }
  function startSceneSync(){
    if(sync.running||!supported)return;
    sync.running=true;
    if(!sync.rounds)readScene().catch(()=>{});
  }
  function stopSceneSync(){
    sync.running=false;
    notifyScene();
  }
  function refreshOverview(){
    if(!supported)return Promise.reject(failure('unsupported_warehouse',400));
    if(overviewRefresh)return overviewRefresh;
    // Preserve both caches if the overview endpoint fails. A cold scene read
    // already downloading from WMS also counts as this click's full refresh.
    const existingScene=sceneRead?.catch(()=>null);
    overviewRefresh=(async()=>{
      const data=await readSummary();
      const existing=await existingScene;
      if(!existing || existing.from_cache!==false)await readScene(true);
      if(store)await store.replace(summaryKey,data);
      generation++;
      inventoryCache.clear();
      locationCache.clear();
      continuations.clear();
      inventoryCache.set(summaryKey,data);
      return data;
    })().finally(()=>{overviewRefresh=null;});
    return overviewRefresh;
  }
  return {warehouseId,warehouseCode:warehouseCodes[warehouseId],sceneBindings,summary:options=>request({operation:'summary'},options),page,cachedPage,cachedLocation,locationSnapshot,detail,receive,business,lookupLocations,refreshOverview,startSceneSync,stopSceneSync,sceneSyncStatus,subscribeSceneSync};
}
if (typeof module !== 'undefined' && module.exports) module.exports = {createClient,parse};
else {
  const idParam=/(?:^|[?&])warehouseId=([^&]*)/.exec(root.location?.search||'');
  const warehouseId=idParam?idParam[1]:'108';
  const client = createClient({warehouseId,send:command => root.ue.twin.command(JSON.stringify(command))});
  root.GHSLiveInventory = client;
  root.twinInventoryResponse = client.receive;
}
})(typeof window !== 'undefined' ? window : globalThis);

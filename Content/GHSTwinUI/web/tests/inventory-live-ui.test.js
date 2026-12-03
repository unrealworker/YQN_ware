const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');

const source = {mode:'api', readAt:'2026-11-30T08:00:00Z', freshnessStatus:'unverified', completeThrough:null};
const summary = {summary:{quantity:502,availableQuantity:500,occupiedCount:2,emptyCount:1,locationCount:3}, source};
const finish = () => new Promise(resolve => setImmediate(resolve));
function view(client,extra={},clock=Date){
 const window = {...extra};
 const context=vm.createContext({window,Date:clock});
 for(const file of ['warehouse-health.js','floor-inventory.js','inventory.js'])vm.runInContext(fs.readFileSync(path.join(__dirname,'..',file),'utf8'),context,{filename:file});
 window.TwinInventory.setLiveClient(client);
 return window.TwinInventory;
}
function detail(id,code,quantity=81,area='413'){
 return {mappingStatus:'mapped',source,location:{id,code,state:'occupied',fields:{warehouse_area_id:area},totals:{quantity},items:[],recordCount:0,skuCount:0}};
}
function pending(){
 let resolve,reject;
 const promise = new Promise((yes,no)=>{resolve=yes;reject=no;});
 return {promise,resolve,reject};
}
test('manual refresh shows loading while reusing a pending background summary read',async()=>{
 const next=pending();
 let calls=0;
 const inventory=view({summary:()=>++calls===1?Promise.resolve(summary):next.promise});
 inventory.refreshSummary();await finish();
 inventory.revalidateVisible('overview');await finish();
 assert.equal(inventory.summaryState().status,'ready');
 inventory.refreshSummary();await finish();
 assert.equal(inventory.summaryState().status,'loading');
 assert.equal(inventory.summaryState().data,null);
 assert.equal(calls,2);
 next.resolve(summary);await finish();
 assert.equal(inventory.summaryState().status,'ready');
});
test('overview derives stock shares from the active warehouse and shows a count inside the ring',()=>{
 const ui=view(null), calls=[];
 const chart={ring:(parts,center,label)=>{calls.push([center,label]);return '';}};
 const draw=(s)=>ui.renderOverview({data:{source,summary:s}},chart);
 const html=draw({quantity:355701,availableQuantity:355433,locationCount:91106,occupiedCount:22771,emptyCount:68335,unknownCount:0});
 assert.deepEqual(calls[0],['91,106','库位总数']);assert.match(html,/占总量 99\.92%/);assert.match(html,/25\.0%/);assert.match(html,/75\.0%/);assert.match(html,/>0%<\/td>/);
 assert.doesNotMatch(draw({quantity:0,availableQuantity:0,locationCount:0,emptyCount:0,occupiedCount:0,unknownCount:0}),/NaN|Infinity|100%/);
 const timed=ui.renderOverview({data:{source:{...source,sourceMode:'adb',warehouseId:'108',completeThrough:'2026-11-30T06:45:00Z'},summary:summary.summary}},chart);
 assert.equal((timed.match(/接口读取/g)||[]).length,1);
 assert.match(timed,/接口读取\s+2026\.11\.30 16:00:00 北京时间/);
 assert.match(timed,/读取来源<\/span><strong>ADB · 仓库 108/);
 assert.match(timed,/完整数据截至<\/span><strong>2026\.11\.30 14:45:00 北京时间/);
 assert.match(html,/完整数据截至<\/span>.*待核验/);
 assert.equal((html.match(/data-action="warehouse-check"/g)||[]).length,5);
});
test('overview replaces stale metrics with placeholders or a retry while keeping warehouse navigation',()=>{
 const ui=view(null),previous={source,summary:{quantity:678901}};
 const render=status=>ui.renderOverview({status,data:previous},{ring:()=>assert.fail('Unconfirmed counts cannot draw an occupancy ring')});
 const loading=render('loading'),error=render('error');
 assert.match(loading,/inv-placeholder-ring/);
 assert.doesNotMatch(loading,/678,901|data-action="inventory-summary-refresh"/);
 assert.match(error,/库存摘要读取失败/);
 assert.match(error,/data-action="inventory-summary-refresh"[^>]*>.*重新获取/);
 assert.doesNotMatch(error,/678,901|inv-placeholder|完整数据截至/);
 for(const html of [loading,error]){
  assert.match(html,/data-page="inventory"/);
  assert.equal((html.match(/data-action="warehouse-check"/g)||[]).length,5);
 }
});
test('MPR only accepts its WMS directory, live details and overview metrics, including before connection',async()=>{
 const extra={location:{search:'?liveInventory=1&warehouseId=66'},GHSFloorZones:{schemaVersion:1,instances:{old:{zoneCode:'GHS-F'}},zones:{'GHS-F':{locationId:'70',palletCount:3}}}};
 const ui=view(null,extra);
 ui.loadIndex();assert.equal(ui.isFloorSelection({kind:'material',cadId:'old'}),false);
 assert.match(ui.renderList({}),/尚未连接/);
 const record=detail('90','MPR-A',91);Object.assign(record.location,{warehouseId:'66',warehouseCode:'MPR_NJ_US'});
 const client={warehouseId:'66',summary:async()=>summary,page:async()=>({rows:[{id:'90',code:'MPR-A',state:'occupied',quantity:91}],nextCursor:null,source}),detail:async()=>record};
 ui.setLiveClient(client);ui.renderList({});await finish();
 assert.equal(ui.hasLocation('GHS-F'),false);assert.equal(ui.hasLocation('MPR-A'),true);
 assert.match(ui.renderList({query:'mpr'}),/MPR-A/);
 assert.match(ui.renderSelection({mappingStatus:'mapped',locationId:'70',locationCode:'GHS-F'}),/尚无场景库位绑定/);
 ui.renderLocation('90','MPR-A');await finish();assert.match(ui.renderLocation('90','MPR-A'),/MPR_NJ_US/);
 const chart={ring:()=>'',legend:()=>''};
 assert.match(ui.renderOverview(ui.summaryState(),chart),/>502</);
 const directory={data:{total:2,warehouses:[{warehouse_id:'108',warehouse_code:'GHS_CA_US'},{warehouse_id:'66',warehouse_code:'MPR_NJ_US'}]}};
 assert.match(ui.renderWarehouseInfo('warehouses',directory),/MPR_NJ_US/);assert.doesNotMatch(ui.renderWarehouseInfo('warehouses',directory),/GHS_CA_US/);
 ui.setLiveClient({...client,warehouseId:'108'});assert.match(ui.renderList({}),/尚未连接/);
});
test('service availability and query readiness remain independent when a health endpoint fails',()=>{
 const ui=view(null),source={completeThrough:null};
 const a=ui.renderWarehouseInfo('healthLive',{parts:{healthLive:{data:{status:'ok'}},healthReady:{error:'HTTP 503'}}},source);
 assert.match(a,/服务与数据源/);assert.match(a,/正常/);assert.match(a,/HTTP 503/);assert.doesNotMatch(a,/已加载|未就绪/);
 const b=ui.renderWarehouseInfo('healthReady',{parts:{healthLive:{error:'HTTP 503'},healthReady:{data:{status:'ok',query_source_ready:false,apollo_config_loaded:true}}}},source);
 assert.match(b,/HTTP 503/);assert.match(b,/未就绪/);assert.match(b,/已加载/);assert.doesNotMatch(b,/正常/);
});
test('cursor pages use live rows and preserve null codes; filters describe only the displayed page',async()=>{
 const cursors=[];
 const inventory=view({summary:async()=>summary,page:async(cursor,limit)=>{
  assert.equal(limit,100);cursors.push(cursor);
  return {rows:cursor==='0'?[{id:'91',code:null,state:'unknown',quantity:null}]:[{id:'98',code:'ADDED-TODAY',state:'occupied',quantity:56,skuCount:1}],nextCursor:cursor==='0'?'91':null,source};
 }});
 assert.match(inventory.renderList({page:99}),/正在读取库位列表/);
 await finish();
 const first=inventory.renderList({page:1});
 assert.match(first,/整仓库位 3/);assert.match(first,/本页 1 个库位/);
 assert.doesNotMatch(first,/完整水位待核验|接口读取/);assert.match(first,/读取于 2026\.11\.30 16:00:00 北京时间/);assert.match(first,/data-id="91"/);
 assert.doesNotMatch(first,/库存快照/);
 inventory.renderList({page:2});await finish();
 const second=inventory.renderList({page:2});
 assert.match(second,/ADDED-TODAY/);assert.doesNotMatch(second,/data-id="91"/);
 assert.deepEqual(cursors,['0','91']);
 assert.match(inventory.renderList({page:2,state:'empty'}),/本页没有符合条件/);
});
test('revisiting a fresh page immediately restores its rows and a late page response cannot replace them',async()=>{
 const second=pending(),reads=[];
 const first={rows:[{id:'91',code:'PAGE-ONE',state:'empty',quantity:0,skuCount:0}],nextCursor:'91',source};
 const live=view({summary:async()=>summary,
  page:cursor=>{reads.push(cursor);return cursor==='0'?Promise.resolve(first):second.promise;},
  cachedPage:cursor=>cursor==='0'&&reads.includes('0')?first:undefined
 });
 live.renderList({page:1});await finish();
 live.renderList({page:1});assert.match(live.renderList({page:2}),/正在读取库位列表/);await finish();
 const back=live.renderList({page:1});
 assert.match(back,/PAGE-ONE/);assert.match(back,/整仓库位 3/);assert.doesNotMatch(back,/loc-loading-rows/);
 second.resolve({rows:[{id:'99',code:'LATE-OTHER-PAGE'}],nextCursor:null,source});await finish();
 assert.doesNotMatch(live.renderList({page:1}),/LATE-OTHER-PAGE/);
 assert.deepEqual(reads,['0','91']);
});
test('revisiting a location page uses the partition from its cursor, even when the warehouse summary has advanced',async()=>{
 let partition='20261201';
 const calls=[];
 const inventory=view({summary:async()=>({...summary,source:{...source,sourceMode:'odps',sourcePartition:'20261202'}}),
  page:async(cursor,limit,options)=>{
   calls.push([cursor,options.sourcePartition]);
   return {rows:[],nextCursor:cursor==='0'?'80':null,source:{...source,sourceMode:'odps',sourcePartition:options.sourcePartition||partition}};
  }});
 inventory.renderList({page:1});await finish();inventory.renderList({page:1});
 inventory.renderList({page:2});await finish();inventory.renderList({page:2});
 partition='20261202';inventory.refreshList('page');await finish();
 inventory.renderList({page:1});await finish();inventory.renderList({page:1});
 inventory.renderList({page:2});await finish();
 assert.deepEqual(calls,[['0',undefined],['80','20261201'],['80','20261201'],['0',undefined],['80','20261202']]);
});
for(const warehouseId of ['108','66']){
 test('live list renders independent loading and failure cards and retries only the selected request in '+warehouseId,async()=>{
  const pageRead=pending(),summaryRead=pending();
  let pages=0,summaries=0;
  const page={rows:[{id:'91',code:'LIVE-'+warehouseId,state:'occupied',quantity:56}],nextCursor:null};
  const inventory=view({
   warehouseId,
   page:()=>++pages===1?pageRead.promise:Promise.resolve(page),
   summary:()=>++summaries===1?summaryRead.promise:Promise.resolve(summary)
  },{location:{search:'?liveInventory=1&warehouseId='+warehouseId}});
  const draw=()=>inventory.renderList({page:1});
  const loading=draw();
  assert.match(loading,/disabled[^>]*>.*?正在读取<\/button>/);
  assert.match(loading,/loc-loading-rows/);assert.match(loading,/loc-loading-summary/);
  assert.doesNotMatch(loading,/loc-read"|LIVE-|>502</);
  await finish();
  pageRead.reject({status:503});summaryRead.reject({status:503});await finish();
  const failed=draw();
  assert.match(failed,/库位列表读取失败/);assert.match(failed,/库存汇总读取失败/);
  assert.equal((failed.match(/>重新读取<\/button>/g)||[]).length,1);
  assert.doesNotMatch(failed,/loc-loading-rows|loc-read"|LIVE-|>502</);
  inventory.refreshList('summary');await finish();
  const partial=draw();
  assert.deepEqual([pages,summaries],[1,2]);
  assert.match(partial,/data-scope="page">重新读取/);assert.match(partial,/>502</);assert.match(partial,/>刷新库存<\/button>/);
  assert.doesNotMatch(partial,/库存汇总读取失败|本页没有符合条件/);
  inventory.refreshList('page');await finish();
  assert.deepEqual([pages,summaries],[2,2]);assert.match(draw(),new RegExp('LIVE-'+warehouseId));
  inventory.refreshList();await finish();assert.deepEqual([pages,summaries],[3,3]);
 });
}
test('a failed warehouse summary keeps the current page usable and can be retried independently',async()=>{
 let count=0;
 const inventory=view({page:async()=>({rows:[{id:'91',code:'LIVE-ROW',state:'occupied'}],nextCursor:null}),
  summary:async()=>{if(++count===1)throw {status:504};return summary;}});
 inventory.renderList({});await finish();
 const partial=inventory.renderList({});
 assert.match(partial,/LIVE-ROW/);assert.match(partial,/data-scope="summary">重新读取/);
 assert.doesNotMatch(partial,/库位列表读取失败|>502</);
 inventory.refreshList('summary');await finish();
 assert.match(inventory.renderList({}),/>502</);assert.equal(count,2);
});
test('live searches use only browsed API identities and bound CAD zones without snapshot script loads',async()=>{
 const floor={schemaVersion:1,zones:{'ZONE-1':{locationId:'70',palletCount:2}}};
 const inventory=view({summary:async()=>summary,page:async(cursor)=>({rows:cursor==='0'?[{code:'FROM-API',id:'60',state:'occupied',quantity:72999}]:[],nextCursor:cursor==='0'?'60':null,source})},{GHSFloorZones:floor});
 // Deliberately no document. Any attempt to load an index script would fail.
 inventory.loadIndex(true);
 inventory.receive({kind:'index',schemaVersion:1,snapshotId:'old',warehouseId:'108',warehouseCode:'GHS_CA_US',summary:{},source:{},locations:[
  {id:'100',code:'OLD-CODE',shard:'001.json',state:'occupied',quantity:399999},
 ]});
 inventory.renderList({});await finish();inventory.renderList({page:1});
 inventory.renderList({page:2});await finish();
 assert.doesNotMatch(inventory.renderList({page:2,query:'old-code'}),/data-id="100"|399,999|399999/);
 assert.equal(inventory.hasLocation('OLD-CODE'),false);
 const result=inventory.renderList({page:2,query:'from-api'});
 assert.match(result,/data-id="60" data-code="FROM-API"/);assert.doesNotMatch(result,/72,999/);
 assert.match(inventory.renderList({page:2,query:'zone-1'}),/data-id="70" data-code="ZONE-1"/);
 assert.match(inventory.renderList({page:2,query:'999'}),/data-id="999"/);
});
test('late CAD detail cannot replace a newer selection; mismatched identity and stale quantities stay hidden',async()=>{
 const a=pending(),b=pending();
 const inventory=view({detail:id=>id==='1'?a.promise:b.promise});
 const selection=(id,code)=>({mappingStatus:'mapped',location:{id,code,totals:{quantity:4444}}});
 inventory.renderSelection(selection('1','A'));
 assert.match(inventory.renderSelection(selection('2','B')),/正在读取/);
 b.resolve(detail('2','B',82));await finish();
 a.resolve(detail('1','A',99117));await finish();
 const second=inventory.renderSelection(selection('2','B'));
 assert.match(second,/>82</);assert.doesNotMatch(second,/99,117|4,444|库存快照/);
 const mismatch=inventory.renderSelection(selection('2','OLD-B'));
 assert.match(mismatch,/不一致/);assert.doesNotMatch(mismatch,/>82</);
});
test('a failed refresh removes previously shown quantities and stays an error until retry',async()=>{
 let attempts=0;
 const inventory=view({detail:async()=>{
  if(++attempts===1)return detail('1','A',731);
  throw Object.assign(new Error('limited'),{status:429,retryAfter:6});
 }});
 inventory.renderLocation('1','A');await finish();
 assert.match(inventory.renderLocation('1','A'),/>731</);
 inventory.loadLocation('1',true);
 assert.doesNotMatch(inventory.renderLocation('1','A'),/>731</);
 await finish();
 const result=inventory.renderLocation('1','A');
 assert.match(result,/6 秒后/);assert.doesNotMatch(result,/>731</);assert.equal(attempts,2);
});
test('floor selections check both area ID and code before rendering area totals',async()=>{
 const floor={schemaVersion:1,snapshotId:'cad',instances:{p:{zoneCode:'ZONE',sequence:'02'}},zones:{ZONE:{locationId:'91',palletCount:4}}};
 let area='413';
 const inventory=view({detail:async()=>detail('91','ZONE',527,area)},{GHSFloorZones:floor});
 const selected={kind:'material',cadId:'p'};
 inventory.renderFloorZone(selected);await finish();
 assert.match(inventory.renderFloorZone(selected),/库区.*不一致/);
 assert.doesNotMatch(inventory.renderFloorZone(selected),/>527<|全区有货/);
 area='513';inventory.loadLocation('91',true);await finish();
 const result=inventory.renderFloorZone(selected);
 assert.match(result,/单托明细<\/span><strong>未提供/);assert.match(result,/全区合计/);
 assert.match(result,/更新时间<\/span><strong>—/);
 assert.match(result,/库存总量（件）/);assert.match(result,/>527</);
});
test('background refresh keeps the current detail visible, coalesces ticks and clears failed quantities',async()=>{
 const update=pending(),calls=[];
 const inventory=view({detail:(id,options)=>{
  calls.push([id,options.refresh]);
  return options.refresh?update.promise:Promise.resolve(detail(id,'A',599));
 }});
 inventory.renderLocation('91','A');await finish();
 inventory.revalidateVisible('detail');inventory.revalidateVisible('detail');
 assert.match(inventory.renderLocation('91','A'),/>599</);
 await finish();assert.deepEqual(calls,[['91',false],['91',true]]);
 update.reject(new Error('unavailable'));await finish();
 assert.match(inventory.renderLocation('91','A'),/读取失败/);
 assert.doesNotMatch(inventory.renderLocation('91','A'),/>599</);
});
test('a CAD floor area without an initial ID can resolve after a live directory sync',async()=>{
 const zoneCode='GHS-G01-29',selected={kind:'material',cadId:'p'};
 const floor={schemaVersion:1,instances:{p:{zoneCode,sequence:'01'}},zones:{[zoneCode]:{locationId:null,palletCount:6}}};
 let matches=[{id:'11',code:zoneCode+'0'}];
 const calls=[];
 const inventory=view({lookupLocations:async code=>{assert.equal(code,zoneCode);return matches;},
  detail:async id=>{calls.push(id);return detail(id,zoneCode,678,'513');}},{GHSFloorZones:floor});
 inventory.renderFloorZone(selected);await finish();
 assert.match(inventory.renderFloorZone(selected),/没有唯一匹配/);
 matches=[{id:'12',code:zoneCode},{id:'13',code:zoneCode}];
 inventory.revalidateVisible('floor');await finish();
 assert.match(inventory.renderFloorZone(selected),/没有唯一匹配/);
 assert.deepEqual(calls,[]);
 matches=[{id:'12',code:zoneCode}];
 inventory.revalidateVisible('floor');await finish();
 inventory.renderFloorZone(selected);await finish();
 assert.match(inventory.renderFloorZone(selected),/库存总量（件）/);
 assert.match(inventory.renderFloorZone(selected),/>678</);
 assert.deepEqual(calls,['12']);
});
test('rapid detail selection coalesces waiting requests to the final location',async()=>{
 const first=pending(),calls=[];
 const inventory=view({detail:id=>{
  calls.push(id);return id==='1'?first.promise:Promise.resolve(detail(id,'LAST',827));
 }});
 inventory.renderLocation('1');await finish();
 for(const id of ['2','3','4','5']){inventory.renderLocation(id);await finish();}
 assert.deepEqual(calls,['1']);
 first.resolve(detail('1','FIRST',365));await finish();
 assert.deepEqual(calls,['1','5']);
 const result=inventory.renderLocation('5','LAST');
 assert.match(result,/>827</);assert.doesNotMatch(result,/>365</);
});

test('an unbound floor area excludes IDs reserved for other areas and rechecks changes before fetching any stock',async()=>{
 const floor={schemaVersion:1,instances:{p:{zoneCode:'B',sequence:'01'}},zones:{A:{locationId:'41',palletCount:5},B:{locationId:null,palletCount:4}}};
 const selected={kind:'material',cadId:'p'},reads=[],lookups=[];
 let matches=['41'],query=null,now=0;
 const inventory=view({
  lookupLocations:async code=>{lookups.push(code);return (query?await query.promise:matches).map(id=>({id,code}));},
  detail:async id=>{reads.push(id);return detail(id,'B',731,'513');}
 },{GHSFloorZones:floor},class extends Date{static now(){return now;}});
 const draw=()=>inventory.renderFloorZone(selected);
 draw();await finish();assert.match(draw(),/没有唯一匹配/);assert.deepEqual(reads,[]);
 matches=['41','42'];inventory.revalidateVisible('floor');await finish();
 draw();await finish();assert.match(draw(),/data-read-state="ready"/);assert.match(draw(),/>731</);assert.deepEqual(reads,['42']);
 query=pending();inventory.revalidateVisible('floor');inventory.revalidateVisible('floor');
 assert.match(draw(),/>731</);await finish();assert.deepEqual(lookups,['B','B','B']);
 query.resolve(['42']);await finish();assert.match(draw(),/>731</);assert.deepEqual(reads,['42']);
 query=null;now+=60000;inventory.revalidateVisible('floor');await finish();
 assert.match(draw(),/>731</);assert.deepEqual(reads,['42','42']);
 now+=60000;matches=['42','43'];inventory.revalidateVisible('floor');await finish();
 assert.match(draw(),/没有唯一匹配/);assert.doesNotMatch(draw(),/>731<|全区有货/);assert.deepEqual(reads,['42','42']);
});
test('background list revalidates the current cursor and summary; overview only requests a summary',async()=>{
 const calls=[],pageUpdate=pending(),summaryUpdate=pending();
 const inventory=view({
  summary:({refresh})=>{calls.push('summary');return refresh?summaryUpdate.promise:Promise.resolve(summary);},
  page:(cursor,limit,{refresh})=>{
   calls.push(cursor);return refresh?pageUpdate.promise:Promise.resolve({rows:[],nextCursor:cursor==='0'?'91':null,source});
  },
 });
 inventory.renderList({page:1});await finish();inventory.renderList({page:1});
 inventory.renderList({page:2});await finish();calls.length=0;
 inventory.revalidateVisible('list');inventory.revalidateVisible('list');await finish();
 assert.deepEqual(calls,['summary','91']);assert.match(inventory.renderList({page:2}),/502/);
 summaryUpdate.resolve(summary);pageUpdate.resolve({rows:[],nextCursor:null,source});await finish();
 calls.length=0;inventory.revalidateVisible('overview');await finish();assert.deepEqual(calls,['summary']);
});

test('native lookup debounces new queries, ignores late matches, and verifies identity again on detail',async()=>{
 const timers=new Map(),queried=[],jobs=new Map();let timer=0;
 const inventory=view({summary:async()=>summary,page:async()=>({rows:[],nextCursor:null,source}),
  lookupLocations:q=>{queried.push(q);const p=pending();jobs.set(q,p);return p.promise;},
  detail:async(id)=>detail(id,'RENAMED',9087)},
 {setTimeout:fn=>{timers.set(++timer,fn);return timer;},clearTimeout:id=>timers.delete(id)});
 const fire=()=>{for(const [id,fn] of timers){timers.delete(id);fn();}};
 inventory.renderList({query:'g'});inventory.renderList({query:'ghs'});fire();await finish();
 inventory.renderList({query:'ghs-r'});fire();await finish();
 assert.deepEqual(queried,['ghs','ghs-r']);
 jobs.get('ghs-r').resolve([{id:'99',code:'GHS-R-FOUND'}]);await finish();
 jobs.get('ghs').resolve([{id:'23',code:'GHS-R-OLD'}]);await finish();
 const result=inventory.renderList({query:'ghs-r'});
 assert.match(result,/data-id="99" data-code="GHS-R-FOUND"/);assert.doesNotMatch(result,/GHS-R-OLD/);
 inventory.renderList({query:'1234'});fire();assert.equal(queried.length,2);
 inventory.renderLocation('99','GHS-R-FOUND');await finish();
 const mismatch=inventory.renderLocation('99','GHS-R-FOUND');assert.match(mismatch,/不一致/);assert.doesNotMatch(mismatch,/9,087/);
});

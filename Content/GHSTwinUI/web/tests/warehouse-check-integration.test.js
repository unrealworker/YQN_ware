const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');

const tick=()=>new Promise(resolve=>setImmediate(resolve));
const source={source_mode:'adb',source_read_at_utc:'2041-10-05T01:23:45Z',freshness_status:'unverified',complete_through_utc:null};
const names={warehouse:'仓库档案',warehouses:'仓库目录',integrity:'库存完整性',healthLive:'服务状态',healthReady:'数据源状态'};
function goodData(op,id){
 if(op==='summary')return {...source,warehouse_id:id,inventory:{
  location_count:3,stocked_location_count:1,empty_location_count:2,unverified_location_count:0,
  inventory_record_count:1,sku_count:1,quantity:9,available_quantity:9,allocation_quantity:0,
  freeze_quantity:0,wait_move_in_quantity:0,wait_move_out_quantity:0,inventory_updated_at_utc8:null}};
 if(op==='sceneSync')return {warehouse_id:id,row_count:3,mapped_count:3,from_cache:false};
 const profile={warehouse_id:id,warehouse_code:id==='108'?'GHS_CA_US':'MPR_NJ_US',warehouse_name:'合成档案-'+id,
  warehouse_status:true,country:'测试国',province:'测试省',city:null,time_zone:'Etc/UTC',warehouse_updated_at:'2041-10-04T02:00:00Z',warehouse_etl_at:null};
 if(op==='warehouse')return {...source,warehouse_id:id,warehouse:profile};
 if(op==='warehouses')return {...source,total:2,warehouses:[profile,{...profile,warehouse_id:'725',warehouse_code:'TEST-FOREIGN',warehouse_name:'未选中的合成档案'}]};
 if(op==='integrity')return {...source,warehouse_id:id,integrity_status:'passed',counts:{location_count:4321,inventory_record_count:121,location_key_issue_count:0,location_missing_code_count:0,inventory_key_issue_count:0,orphan_inventory_count:0,unknown_inventory_quantity_count:0}};
 if(op==='healthLive')return {status:'ok'};
 return {status:'ok',app_id:'TEST-SERVICE',source_mode:'adb',query_source_ready:false,apollo_config_loaded:true};
}
function entry(id){
 const app=boot({productionEntry:true,clockEpoch:Date.UTC(2041,9,5),search:'?liveInventory=1&warehouseId='+id});
 const requests=op=>app.commands.filter(cmd=>cmd.action==='inventoryApi'&&cmd.operation===op);
 async function next(op,count){
  for(let i=0;i<6&&requests(op).length<count;i++){await tick();app.advance(5000);}
  const cmd=requests(op)[count-1];assert.ok(cmd,'expected '+op+' request '+count);
  assert.equal(cmd.warehouseId,id);return cmd;
 }
 async function reply(cmd,data,ok=true){
  app.window.twinInventoryResponse({requestId:cmd.requestId,ok,status:ok?200:503,data:ok?data:{detail:{code:'test_source_unavailable'}}});await tick();
 }
 const open=op=>app.click({action:'warehouse-check',id:op});
 const back=()=>app.click({action:'warehouse-check-back'});
 return {app,requests,next,reply,open,back,html:app.html};
}
for(const id of ['108','66']){
 for(const op of ['warehouse','warehouses','integrity']){
  test(id+' '+op+' retries an initial failure and uses its successful cache on re-entry',async()=>{
   const {app,open,back,reply,next,html,requests}=entry(id);
   const marker=op==='integrity'?'4,321':'合成档案-'+id;
   assert.ok(html().includes('data-id="'+op+'"'));open(op);
   assert.ok(html().includes(names[op]));assert.match(html(),/正在读取/);assert.ok(!html().includes(marker));
   const first=await next(op,1);await reply(first,null,false);
   assert.match(html(),/读取失败/);assert.match(html(),/data-action="warehouse-check-retry"/);assert.ok(!html().includes(marker));
   app.click({action:'warehouse-check-retry'});assert.ok(!html().includes(marker));
   const retry=await next(op,2);assert.notEqual(retry.requestId,first.requestId);await reply(retry,goodData(op,id));
   assert.match(html(),/读取成功/);assert.ok(html().includes(marker),op+' success');assert.ok(!html().includes('未选中的合成档案'));
   back();assert.match(html(),/仓库运营总览/);app.advance(610000);open(op);await tick();
   assert.match(html(),/读取成功/);assert.ok(html().includes(marker));assert.equal(requests(op).length,2);
  });
 }
 for(const op of ['healthLive','healthReady']){
  test(id+' '+op+' opens both health reads and retries only the failed service',async()=>{
   const {app,open,back,reply,next,html,requests}=entry(id);
   const peer=op==='healthLive'?'healthReady':'healthLive';
   open(op);const live=await next('healthLive',1),ready=await next('healthReady',1);
   const commands={healthLive:live,healthReady:ready};
   await reply(commands[peer],goodData(peer,id));
   assert.match(html(),/正常|未就绪/);
   await reply(commands[op],null,false);
   assert.ok(html().includes('data-action="warehouse-check-retry" data-id="'+op+'"'));
   assert.ok(!html().includes('data-action="warehouse-check-retry" data-id="'+peer+'"'));
   app.click({action:'warehouse-check-retry',id:op});
   assert.match(html(),/正常|未就绪/);await reply(await next(op,2),goodData(op,id));
   assert.match(html(),/正常/);assert.match(html(),/未就绪/);assert.match(html(),/已加载/);assert.match(html(),/ADB/);
   assert.equal(requests(peer).length,1);back();assert.match(html(),/仓库运营总览/);
   const liveCount=requests('healthLive').length,readyCount=requests('healthReady').length;
   app.advance(610000);open(op);await tick();assert.match(html(),/已加载/);
   assert.equal(requests('healthLive').length,liveCount);assert.equal(requests('healthReady').length,readyCount);
  });
 }
}
test('the overview refresh permits one new read per warehouse check',async()=>{
 const id='108',{app,open,back,reply,next,html,requests}=entry(id);
 const ops=['warehouse','warehouses','integrity','healthLive','healthReady'];
 app.window.twinReceive({equipment:[],facilities:[]});
 await reply(await next('summary',1),goodData('summary',id));
 await reply(await next('sceneSync',1),goodData('sceneSync',id));
 for(const round of [1,2]){
  for(const op of ['warehouse','warehouses','integrity','healthLive']){
   open(op);
   for(const key of (op==='healthLive'?['healthLive','healthReady']:[op])){
    await reply(await next(key,round),goodData(key,id));
   }
   back();
  }
  if(round===1){
   app.click({action:'inventory-summary-refresh'});
   await reply(await next('summary',2),goodData('summary',id));
   await reply(await next('sceneSync',2),goodData('sceneSync',id));
   assert.match(html(),/刷新库存/);
  }
 }
 for(const key of ops)assert.equal(requests(key).length,2);
});
test('directory history survives nested profile retries and late profile responses after Back',async()=>{
 const id='108',{app,open,back,reply,next,html,requests}=entry(id);
 open('warehouses');await reply(await next('warehouses',1),goodData('warehouses',id));
 open('warehouse');await reply(await next('warehouse',1),null,false);
 app.click({action:'warehouse-check-retry'});const delayed=await next('warehouse',2);
 app.window.twinBack();assert.match(html(),/仓库目录/);assert.match(html(),/查看仓库档案/);
 await reply(delayed,{...goodData('warehouse',id),warehouse:{...goodData('warehouse',id).warehouse,warehouse_name:'迟到档案'}});
 assert.match(html(),/查看仓库档案/);assert.doesNotMatch(html(),/迟到档案/);assert.equal(requests('warehouses').length,1);
 back();assert.match(html(),/仓库运营总览/);
});
test('health checks entered from alerts return there and later responses cannot reopen a page after navigation',async()=>{
 const {app,back,reply,next,html}=entry('66');
 app.window.twinNavigate('alerts');assert.match(html(),/data-action="alert-service"/);app.click({action:'alert-service'});
 const first=await next('healthLive',1),second=await next('healthReady',1);
 await reply(first,{status:'ok'});back();assert.equal(app.window.twinState.page,'alerts');assert.match(html(),/data-action="alert-service"/);
 app.window.twinNavigate('scene');const before=html();await reply(second,goodData('healthReady','66'));assert.equal(html(),before);
});

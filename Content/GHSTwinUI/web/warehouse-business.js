(function(root){
'use strict';
const esc=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const display=v=>v==null||v===''?'—':typeof v==='object'?JSON.stringify(v):String(v);
const btn=(title,cmd,value='',disabled=false)=>'<button type="button" class="btn" data-action="warehouse-business" data-cmd="'+esc(cmd)+'" data-value="'+esc(value)+'"'+(disabled?' disabled':'')+'>'+esc(title)+'</button>';
const block=(title,body)=>'<section class="section"><div class="section-head"><h2>'+esc(title)+'</h2></div>'+body+'</section>';
const note=text=>'<p class="small muted" role="status">'+esc(text)+'</p>';
const pair=(label,value)=>'<div class="inventory-field"><span>'+esc(label)+'</span><strong>'+esc(display(value))+'</strong></div>';
const list=(rows,render)=>rows?.length?rows.map(render).join(''):note('本次查询未返回记录。');
const stamp=ms=>new Date(ms).toISOString().slice(0,23);
function create({client,onChange=()=>{}, now=Date.now}){
 const end=now();
 const fields={orderCode:'',orderStart:'',orderEnd:'',start:stamp(end-86400000),end:stamp(end),
  actionStart:'',actionEnd:'',type:'',orderId:'',bucket:'900',jobId:'',scene:'',jobType:'both',key:'',zone:''};
 const states=Object.create(null),offsets=Object.create(null);
 let rev=0,view='datasets',selected=null,notice='',jobOpen=false;
 const changed=()=>{rev++;onChange();};
 const field=(key,label,type='text')=>'<label>'+esc(label)+'<input data-business-field="'+key+'" type="'+type+'"'+(type==='datetime-local'?' step="0.001"':'')+' value="'+esc(fields[key])+'"></label>';
 const select=(key,label,options)=>'<label>'+esc(label)+'<select data-business-field="'+key+'">'+options.map(([v,t])=>'<option value="'+esc(v)+'"'+(v===fields[key]?' selected':'')+'>'+esc(t)+'</option>').join('')+'</select></label>';
 const types=[['','全部'],['picking','拣货'],['sowing','播种']];
 function input(key,value){if(Object.hasOwn(fields,key))fields[key]=String(value??'').trim();}
 function windowParams(start,end){
  const startTsMs=Date.parse(start+'Z'),endTsMs=Date.parse(end+'Z');
  if(!Number.isSafeInteger(startTsMs)||startTsMs<0||!Number.isSafeInteger(endTsMs)||startTsMs>=endTsMs)throw Error('请填写有效的 UTC 起止时间。');
  return {startTsMs,endTsMs};
 }
 function clearDataset(){
  selected=null;view='datasets';
  for(const op of ['businessOrders','businessLocations','orderActions','manifest','quality','chunk'])delete states[op];
 }
 function load(op,params={},refresh=false){
  const key=JSON.stringify(params),prior=states[op];
  if(prior?.key===key && prior.loading)return prior.promise;
  const state={key,params,loading:true};
  states[op]=state;
  for(const group of Object.keys(offsets))if(group.startsWith(op+'-'))delete offsets[group];
  state.promise=Promise.resolve().then(()=>client.business(op,params,{refresh})).then(data=>{
   if(states[op]!==state)return;
   state.data=data;return data;
  },err=>{if(states[op]===state)state.error=err;}).finally(()=>{
   if(states[op]===state){state.loading=false;changed();}
  });
  changed();return state.promise;
 }
 const reasons={simulation_storage_not_ready:'数据集存储尚未就绪',simulation_identity_not_ready:'业务身份服务尚未就绪',
  identity_required:'服务需要业务身份',source_freshness_unverified:'数据完整水位待核验',order_not_found:'未找到已完成拣货单',
  source_protection_open:'服务尚未开放此操作',source_not_ready:'订单数据源尚未就绪',job_not_found:'未找到可访问的任务'};
 function result(op,render){
  const s=states[op];
  if(!s)return '';
  if(s.loading)return note('正在查询…');
  if(s.error){const e=s.error,code=e.code||e.message;return note((reasons[code]||'业务查询失败')+' · '+(e.status?'HTTP '+e.status+' · ':'')+code);}
  return render(s.data);
 }
 function paged(op,key,label,rows,render){
  if(!Array.isArray(rows))return '';
  const batch=12,group=op+'-'+key,offset=offsets[group]||0;
  const start=offset<rows.length?offset:0;
  const pager=rows.length>batch?'<div class="inventory-pager">'+btn('上一组','slice',group+'|'+Math.max(0,start-batch),start===0)+'<span>'+(start+1)+'–'+Math.min(start+batch,rows.length)+' / '+rows.length+'</span>'+btn('下一组','slice',group+'|'+(start+batch),start+batch>=rows.length)+'</div>':'';
  return block(label+' · '+rows.length,list(rows.slice(start,start+batch),render)+pager);
 }
 function card(title,description,extra=''){
  return '<article class="list-row"><strong>'+esc(display(title))+'</strong><div class="row-sub">'+esc(description)+'</div>'+extra+'</article>';
 }
 const jsonRow=r=>'<pre>'+esc(JSON.stringify(r,null,2))+'</pre>';
 function details(title,value){return value==null?'':'<details><summary>'+esc(title)+'</summary>'+jsonRow(value)+'</details>';}
 const locationCard=r=>card(r.location_code??r.code??r.location_id,'ID '+display(r.location_id)+' · 库区 '+display(r.warehouse_area_id)+' · '+[r.location_row,r.location_col,r.location_layer].map(display).join(' / '),details('库位资料',r));
 const eventCard=r=>card(r.event_type??r.action_type,display(r.event_time_utc??r.occurred_at_utc)+' · '+display(r.location_code??r.order_key),details('事件证据',r));
 function orderParams(){
  if(!/^[A-Za-z0-9._:-]{1,80}$/.test(fields.orderCode))throw Error('请填写有效的完整拣货单号。');
  const params={orderCode:fields.orderCode};
  if(fields.orderStart||fields.orderEnd){
   const w=windowParams(fields.orderStart,fields.orderEnd);
   params.operationStartAt=new Date(w.startTsMs).toISOString();params.operationEndAt=new Date(w.endTsMs).toISOString();
  }
  return params;
 }
 function orders(){
  return '<header class="page-head"><h1>拣货单查询</h1></header>'+field('orderCode','已完成拣货单号')+
   '<details><summary>筛选操作时间（UTC）</summary>'+field('orderStart','起始时间','datetime-local')+field('orderEnd','截止时间','datetime-local')+'</details>'+
   '<div class="wb-actions">'+btn('查询订单','order')+btn('查询本单库位','orderLocations')+'</div>'+result('order',d=>
    block('订单详情',pair('单号',d.order_code)+pair('源订单 ID',d.order_id)+pair('抽取时状态',d.status)+details('时效与来源', {freshness:d.freshness,source_metadata:d.source_metadata}))+
    paged('order','items','订单明细',d.items,r=>card(r.sku,'库位 '+display(r.location_code)+' · 数量 '+display(r.quantity),details('源明细',r)))+
    paged('order','points','计划访问顺序',d.planned_waypoints,r=>card(r.location_code,'序号 '+display(r.sequence)+' · '+display(r.sku),details('计划点',r)))+
    paged('order','inactive','失效明细',d.inactive_items,r=>card(r.sku,display(r.location_code),details('明细',r)))+
    paged('order','events','已观察操作',d.observed_events,eventCard))+
   result('orderLocations',d=>block('本单库位 · '+d.order_code,pair('复合定位冲突',d.location_locator_conflict_count))+
    paged('orderLocations','locations','库位',d.locations,locationCard));
 }
 function datasetParams(op){
  if(!selected)throw Error('请先选择数据集。');
  const p={datasetId:selected.dataset_id};
  if(['businessOrders','businessLocations','orderActions'].includes(op))p.limit=20;
  if(['businessOrders','orderActions'].includes(op)&&fields.type)p.businessType=fields.type;
  if(op==='orderActions'){
   Object.assign(p,windowParams(fields.actionStart,fields.actionEnd),{bucketSeconds:Number(fields.bucket)});
   if(p.startTsMs<selected.start_ts_ms||p.endTsMs>selected.end_ts_ms)throw Error('行动窗口须位于所选数据集起止时间内。');
   if(fields.orderId){if(!p.businessType)throw Error('按订单 ID 筛选时请选择业务类型。');p.orderId=fields.orderId;}
  }
  return p;
 }
 const next=op=>states[op]?.data?.next_cursor!=null?btn('读取下一页','next',op):'';
 const datasetViews={businessOrders:'订单',orderActions:'行动记录',businessLocations:'库位',manifest:'资源清单',quality:'数据质量'};
 function datasetResult(op,d){
  const meta=pair('数据集',selected.dataset_id)+(d.coverage==null?'':pair('覆盖状态',d.coverage))+(d.freshness_status?pair('时效状态',d.freshness_status):'');
  if(op==='businessOrders')return meta+pair('已观察订单数',d.observed_order_count)+paged(op,'orders','本页订单',d.orders,r=>card(r.order_code??r.order_id,display(r.business_type)+' · '+display(r.status_at_extraction),btn('查看该单行动','orderActivity',r.order_key||r.business_type+':'+r.order_id)+details('订单记录',r)))+next(op);
  if(op==='orderActions')return meta+pair('窗口内已观察行动',d.observed_action_count)+pair('有行动的订单',d.observed_order_with_action_count)+details('排除事件计数',d.excluded_event_counts)+paged(op,'actions','本页行动',d.actions,eventCard)+next(op)+paged(op,'segments','时段统计',d.segments,r=>card(r.start_utc,'截至 '+display(r.end_utc)+' · 已观察 '+display(r.observed_action_count)+' 条'));
  if(op==='businessLocations')return meta+pair('已观察库位',d.observed_location_count)+paged(op,'locations','本页库位',d.locations,locationCard)+next(op);
  if(op==='manifest')return meta+pair('场景版本',d.scene_revision)+pair('质量状态',d.quality_status)+paged(op,'resources','资源',d.resources,r=>card(r.resource??r.name,'记录 '+display(r.row_count)+' · 字节 '+display(r.bytes),details('资源资料',r)))+paged(op,'chunks','分块',d.chunks,r=>card(r.chunk_id,'记录 '+display(r.record_count),btn('读取分块','chunk',r.chunk_id)))+
   result('chunk',rows=>paged('chunk','records','分块记录',rows,jsonRow));
  return meta+pair('质量状态',d.status)+Object.entries(d).filter(([k,v])=>k!=='status'&&(typeof v!=='object'||v===null)).map(([k,v])=>pair(k,v)).join('')+details('覆盖与限制',{coverage:d.coverage,limitations:d.limitations,conflict_counts_by_resource:d.conflict_counts_by_resource})+paged(op,'conflicts','冲突记录',d.conflicts,jsonRow);
 }
 function datasets(){
  let html=field('start','数据集起点自（UTC）','datetime-local')+field('end','至（UTC，不含）','datetime-local')+btn('查询已发布数据集','datasets');
  html+=result('datasets',d=>list(d.datasets,r=>card(r.dataset_id,stamp(r.start_ts_ms)+' – '+stamp(r.end_ts_ms)+' UTC',btn('打开数据集','open',r.dataset_id)))+next('datasets'));
  if(!selected)return html;
  html+=block(selected.dataset_id,'<div class="wb-actions">'+Object.entries(datasetViews).map(([id,label])=>btn(label,'view',id)).join('')+'</div>');
  if(view==='businessOrders'||view==='orderActions')html+=select('type','业务类型',types);
  if(view==='orderActions')html+=field('orderId','源订单 ID（可选）')+field('actionStart','行动起点（UTC）','datetime-local')+field('actionEnd','截止时间（UTC）','datetime-local')+select('bucket','统计间隔',[['300','5 分钟'],['900','15 分钟'],['1800','30 分钟'],['3600','60 分钟']]);
  if(view==='businessOrders'||view==='orderActions')html+=btn('应用筛选','view',view);
  return html+result(view,d=>datasetResult(view,d));
 }
 function jobs(){
  let html=field('jobId','任务 ID')+btn('查询任务','job')+result('job',d=>block('准备任务',pair('任务 ID',d.job_id)+pair('状态',d.state)+pair('阶段',d.phase)+pair('数据集',d.dataset_id)+pair('错误码',d.error_code)+details('任务进度',d.progress)+(['queued','running'].includes(d.state)?btn('取消此任务','cancelJob',d.job_id):'')));
  html+=result('cancelJob',d=>note('取消请求结果 · '+d.job_id+' · '+d.state));
  html+=block('创建离线准备任务',field('start','开始时间（UTC）','datetime-local')+field('end','结束时间（UTC）','datetime-local')+field('scene','场景版本')+select('jobType','业务范围',[['both','拣货与播种'],...types.slice(1)])+field('zone','展示时区（可选）')+field('key','幂等键')+btn('创建任务','createJob','',!!states.createJob?.loading)+result('createJob',d=>note((d.created?'已登记任务':'已返回原任务')+' · '+d.job_id+' · '+d.state)));
  return html;
 }
 function render(page){
  let body=page==='orders'?orders():'<header class="page-head"><h1>业务记录追溯</h1></header><div class="wb-actions">'+btn('已发布数据集','tab','datasets')+btn('准备任务','tab','jobs')+'</div>'+(jobOpen?jobs():datasets());
  return '<div class="warehouse-business">'+(notice?note(notice):'')+body+'</div>';
 }
 async function openView(op){
  if(!Object.hasOwn(datasetViews,op))return;
  const p=datasetParams(op);view=op;
  if(op==='quality'&&!states.manifest?.data){
   const dataset=selected;
   const manifest=await load('manifest',{datasetId:p.datasetId});
   if(selected!==dataset||view!==op)return;
   if(!manifest){states.quality={error:states.manifest?.error||Error('无法核对质量报告归属。')};changed();return;}
  }
  return load(op,p,true);
 }
 async function action({cmd,value=''}){
  notice='';
  try{
   if(cmd==='tab'){jobOpen=value==='jobs';changed();return;}
   if(cmd==='slice'){const [key,offset]=value.split('|');if(Number.isSafeInteger(Number(offset))&&Number(offset)>=0)offsets[key]=Number(offset);changed();return;}
   if(cmd==='order'||cmd==='orderLocations'){
    const params=orderParams(),other=cmd==='order'?'orderLocations':'order';
    if(states[other]?.key!==JSON.stringify(params))delete states[other];
    await load(cmd,params,true);return;
   }
   if(cmd==='datasets'){const p=windowParams(fields.start,fields.end);clearDataset();await load(cmd,{...p,limit:20},true);return;}
   if(cmd==='next'){
    const state=states[value];if(!state?.data?.next_cursor)return;
    if(value==='datasets')clearDataset();
    await load(value,{...state.params,cursor:state.data.next_cursor});return;
   }
   if(cmd==='open'){
    const row=states.datasets?.data?.datasets.find(r=>r.dataset_id===value);if(!row)return;
    clearDataset();selected=row;fields.actionStart=stamp(row.start_ts_ms);fields.actionEnd=stamp(row.end_ts_ms);fields.orderId='';fields.type='';
    await openView('businessOrders');return;
   }
   if(cmd==='view'){await openView(value);return;}
   if(cmd==='orderActivity'){
    const row=states.businessOrders?.data?.orders.find(r=>(r.order_key||r.business_type+':'+r.order_id)===value);
    if(row){fields.type=row.business_type;fields.orderId=String(row.order_id);await openView('orderActions');}return;
   }
   if(cmd==='chunk'){
    if(!states.manifest?.data?.chunks.some(r=>r.chunk_id===value))return;
    await load(cmd,{...datasetParams(cmd),chunkId:value});return;
   }
   if(cmd==='job'){if(!fields.jobId)throw Error('请填写任务 ID。');delete states.cancelJob;await load(cmd,{jobId:fields.jobId},true);return;}
   if(cmd==='cancelJob'){
    const job=states.job?.data;if(!job||job.job_id!==value||!['running','queued'].includes(job.state))return;
    if(await load(cmd,{jobId:value},true))await load('job',{jobId:value},true);return;
   }
   if(cmd==='createJob'){
    if(states.createJob?.loading)return;
    const w=windowParams(fields.start,fields.end);
    if(w.endTsMs-w.startTsMs>86400000)throw Error('任务时间范围最长为 24 小时。');
    if(!/^[A-Za-z0-9][A-Za-z0-9._:-]{0,255}$/.test(fields.scene))throw Error('请填写有效的场景版本。');
    if(!/^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$/.test(fields.key))throw Error('请填写有效的幂等键，相同请求重试时使用同一键。');
    const p={...w,sceneRevision:fields.scene,businessTypes:fields.jobType==='both'?['picking','sowing']:[fields.jobType],idempotencyKey:fields.key};
    if(fields.zone)p.timezone=fields.zone;
    const d=await load(cmd,p,true);if(d){fields.jobId=d.job_id;changed();}return;
   }
  }catch(e){notice=e.message;changed();}
 }
 function refresh(page){
  const op=page==='orders'?(states.order?'order':'orderLocations'):(jobOpen?'job':view);
  const s=states[op];if(s?.params&&!s.loading)return load(op,s.params,true);
 }
 return {render,input,action,revision:()=>rev,refresh,searchOrder:value=>{input('orderCode',value);return action({cmd:'order'});}};
}
const api={create};
if(typeof module!=='undefined'&&module.exports)module.exports=api;else root.GHSWarehouseBusiness=api;
})(typeof window!=='undefined'?window:globalThis);

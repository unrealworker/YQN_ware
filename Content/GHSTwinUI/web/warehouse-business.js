(function(root){
'use strict';
const esc=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const display=v=>v==null||v===''?'—':typeof v==='object'?JSON.stringify(v):String(v);
const statuses={completed:'已完成',queued:'排队中',running:'进行中',cancelled:'已取消',failed:'失败',picking:'拣货',sowing:'播种'};
const statusText=value=>Object.hasOwn(statuses,value)?statuses[value]:display(value);
const btn=(title,cmd,value='',disabled=false)=>'<button type="button" class="btn" data-action="warehouse-business" data-cmd="'+esc(cmd)+'" data-value="'+esc(value)+'"'+(disabled?' disabled':'')+'>'+esc(title)+'</button>';
const tabBtn=(title,cmd,value,active)=>'<button type="button" aria-pressed="'+active+'" data-action="warehouse-business" data-cmd="'+esc(cmd)+'" data-value="'+esc(value)+'">'+esc(title)+'</button>';
const block=(title,body)=>'<section class="section">'+(title?'<div class="section-head"><h2>'+esc(title)+'</h2></div>':'')+body+'</section>';
const note=text=>'<p class="small muted" role="status">'+esc(text)+'</p>';
const pair=(label,value)=>'<div class="inventory-field"><span>'+esc(label)+'</span><strong>'+esc(display(value))+'</strong></div>';
const statusPair=(label,value,tone)=>'<div class="inventory-field"><span>'+esc(label)+'</span><strong class="wb-status '+tone+'">'+esc(display(value))+'</strong></div>';
const list=(rows,render)=>rows?.length?rows.map(render).join(''):note('本次查询未返回记录。');
const stamp=ms=>new Date(ms).toISOString().slice(0,23);
function interval(start,end){
 const a=stamp(start),b=stamp(end);
 const precision=start%1000||end%1000?23:start%60000||end%60000?19:16;
 const short=s=>s.slice(0,precision).replace(/-/g,'.').replace('T',' ');
 return short(a)+' – '+(a.slice(0,10)===b.slice(0,10)?b.slice(11,precision):short(b))+' UTC';
}
function create({client,onChange=()=>{},setActionPanelWide,now=Date.now}){
 const warehouseId=client.warehouseId;
 const end=now();
 const fields={orderCode:'',orderStart:'',orderEnd:'',start:stamp(end-86400000),end:stamp(end),
  actionStart:'',actionEnd:'',type:'',orderId:'',bucket:'900',jobId:'',scene:'',jobType:'both',key:'',zone:''};
 const states=Object.create(null),offsets=Object.create(null);
 let rev=0,view='datasets',selected=null,notice='',jobOpen=false,orderView='';
 let actionWide=false,orderLocationIndex=0;
 const changed=()=>{rev++;onChange();};
 function updatePanelWidth(wide){
  if(typeof setActionPanelWide==='function' && actionWide!==wide){
   actionWide=wide;setActionPanelWide(wide);
  }
 }
 const field=(key,label,type='text')=>'<label>'+esc(label)+'<input data-business-field="'+key+'" type="'+type+'"'+(key==='orderCode'?' placeholder="输入完整拣货单号"':'')+(type==='datetime-local'?' step="0.001"':'')+' value="'+esc(fields[key])+'"></label>';
 const select=(key,label,options)=>'<label>'+esc(label)+'<select data-business-field="'+key+'">'+options.map(([v,t])=>'<option value="'+esc(v)+'"'+(v===fields[key]?' selected':'')+'>'+esc(t)+'</option>').join('')+'</select></label>';
 const types=[['','全部'],['picking','拣货'],['sowing','播种']];
 function input(key,value){if(Object.hasOwn(fields,key))fields[key]=String(value??'').trim();}
 function windowParams(start,end){
  const startTsMs=Date.parse(start+'Z'),endTsMs=Date.parse(end+'Z');
  if(!Number.isSafeInteger(startTsMs)||startTsMs<0||!Number.isSafeInteger(endTsMs)||startTsMs>=endTsMs)throw Error('请填写有效的 UTC 起止时间。');
  return {startTsMs,endTsMs};
 }
 function clearDataset(){
  updatePanelWidth(false);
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
   if(warehouseId){
    const scoped=['order','orderLocations','businessOrders','orderActions','businessLocations','manifest','job'].includes(op);
    if((scoped&&String(data?.warehouse_id)!==warehouseId)||(op==='datasets'&&data.datasets.some(row=>String(row.warehouse_id)!==warehouseId)))throw Error('invalid_business_response');
   }
   state.data=data;return data;
  }).catch(err=>{if(states[op]===state)state.error=err;}).finally(()=>{
   if(states[op]===state){state.loading=false;changed();}
  });
  changed();return state.promise;
 }
 const reasons={invalid_business_response:'业务响应与当前查询不一致',simulation_storage_not_ready:'数据集存储尚未就绪',simulation_identity_not_ready:'业务身份服务尚未就绪',
  identity_required:'服务需要业务身份',source_freshness_unverified:'数据完整水位待核验',order_not_found:'未找到已完成拣货单',
  source_protection_open:'服务尚未开放此操作',source_not_ready:'订单数据源尚未就绪',job_not_found:'未找到可访问的任务'};
 function result(op,render){
  const s=states[op];
  if(!s)return '';
  if(s.loading)return note('正在查询…');
  if(s.error)return block(op==='order'||op==='orderLocations'?'查询服务':'读取结果',errorCard(s.error));
  return render(s.data);
 }
 function errorCard(error){
  const code=error.code||error.message;
  return '<div class="wb-response"><strong>'+esc(reasons[code]||'业务查询失败')+'</strong><p>'+esc((error.status?'HTTP '+error.status+' · ':'')+code)+'</p></div>';
 }
 function pageRows(op,key,rows,render){
  const batch=12,group=op+'-'+key,offset=offsets[group]||0;
  const start=offset<rows.length?offset:0;
  const pager=rows.length>batch?'<div class="inventory-pager">'+btn('上一组','slice',group+'|'+Math.max(0,start-batch),start===0)+'<span>'+(start+1)+'–'+Math.min(start+batch,rows.length)+' / '+rows.length+'</span>'+btn('下一组','slice',group+'|'+(start+batch),start+batch>=rows.length)+'</div>':'';
  return {body:rows.slice(start,start+batch).map(render).join(''),pager};
 }
 function paged(op,key,label,rows,render,head=''){
  if(!Array.isArray(rows))return '';
  const page=pageRows(op,key,rows,render);
  return block(label+' · '+rows.length,(rows.length?head+page.body:note('本次查询未返回记录。'))+page.pager);
 }
 function card(title,description,extra=''){
  return '<article class="list-row"><strong>'+esc(display(title))+'</strong><div class="row-sub">'+esc(description)+'</div>'+extra+'</article>';
 }
 const jsonRow=r=>'<pre>'+esc(JSON.stringify(r,null,2))+'</pre>';
 const itemTableHead='<div class="wb-item-grid wb-item-head"><span>SKU</span><span>库位编码</span><span>数量</span></div>';
 const itemTableRow=r=>'<details class="wb-item"><summary class="wb-item-grid"><strong>'+esc(display(r.sku))+'</strong><span>'+esc(display(r.location_code))+'</span><b>'+esc(display(r.quantity))+'</b></summary>'+jsonRow(r)+'</details>';
 function details(title,value){return value==null?'':'<details><summary>'+esc(title)+'</summary>'+jsonRow(value)+'</details>';}
 function orderEvent(r){
  const time=r.event_time_utc??r.occurred_at_utc;
  const timestamp=Date.parse(time);
  const clock=Number.isFinite(timestamp)?new Date(timestamp).toISOString().slice(11,16)+' UTC':display(time);
  return '<details class="wb-event"><summary><strong>'+esc(statusText(r.event_type??r.action_type))+'</strong><span>'+esc(clock+' · '+display(r.location_code??r.order_key))+'</span></summary>'+jsonRow(r)+'</details>';
 }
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
  const query='<header class="page-head"><h1>拣货单查询</h1></header>'+block('',field('orderCode','已完成拣货单号')+
   '<details class="wb-order-filter"><summary><strong>筛选操作时间</strong><span>UTC ﹀</span></summary>'+field('orderStart','起始时间（UTC）','datetime-local')+field('orderEnd','截止时间（UTC）','datetime-local')+'</details>'+
   '<div class="wb-actions">'+btn('查询订单','order')+btn('查询本单库位','orderLocations')+'</div>');
  if(!orderView||!states[orderView]?.data){
   const attempt=states[orderView],ready=states.healthReady?.data;
   const available=typeof ready?.query_source_ready==='boolean'?(ready.query_source_ready?'就绪':'未就绪'):attempt?.error?.code==='source_not_ready'?'未就绪':'待查询';
   const connection=ready?ready.status==='ok'?'可连接':ready.status:attempt?.error?.status?'可连接':'待查询';
   const feedback=attempt?.error?errorCard(attempt.error):attempt?.loading?note('正在查询…'):'';
   const service=block('查询服务',feedback+pair('仓库',client.warehouseCode)+statusPair('接口服务',connection,connection==='可连接'?'good':'pending')+statusPair('按单查询',available,available==='就绪'?'good':'pending'));
   return query+service+block('',btn('服务状态','healthReady')+(states.healthReady?.error||states.healthReady?.loading?result('healthReady',()=> ''):''));
  }
  const back=btn('返回查询','orderHome');
  if(orderView==='order')return '<header class="page-head"><h1>拣货单详情</h1>'+back+'</header>'+result('order',d=>{
   const sectionRows=(key,rows,format)=>{const page=pageRows('order',key,rows||[],format);return (rows?.length?page.body:note('本次查询未返回记录。'))+page.pager;};
   const waypoint=r=>'<details class="wb-point"><summary class="wb-waypoint"><span class="wb-sequence">'+esc(display(r.sequence))+'</span><strong>'+esc(display(r.location_code))+'</strong><span>'+esc(display(r.sku))+'</span></summary>'+jsonRow(r)+'</details>';
   const inactive=d.inactive_items?.length?sectionRows('inactive',d.inactive_items,r=>card(r.sku,display(r.location_code),details('明细',r))):'';
   return block(d.order_code,pair('源订单 ID',d.order_id)+statusPair('抽取时状态',statusText(d.status),'info'))+
    block('订单明细','<div class="wb-order-items">'+itemTableHead+sectionRows('items',d.items,itemTableRow)+'</div>')+
    block('计划访问顺序',sectionRows('points',d.planned_waypoints,waypoint))+
    block('已观察操作',sectionRows('events',d.observed_events,orderEvent)+pair('失效明细',Array.isArray(d.inactive_items)?d.inactive_items.length+' 条':null)+inactive+btn('查询本单库位','orderLocations'));
  });
  return '<header class="page-head"><h1>本单库位</h1>'+back+'</header>'+result('orderLocations',d=>{
   const list=d.locations,row=list[orderLocationIndex],offset=offsets['orderLocations-locations']||0;
   const page=pageRows('orderLocations','locations',list,(r,i)=>'<button class="wb-order-location" data-action="warehouse-business" data-cmd="pickOrderLocation" data-value="'+(offset+i)+'" aria-pressed="'+(row===r)+'"><strong>'+esc(display(r.location_code??r.location_id))+'</strong><span>库位 ID　'+esc(display(r.location_id))+'</span></button>');
   const fields=row?pair('库位编码',row.location_code)+pair('库区 ID',row.warehouse_area_id)+pair('行 / 列 / 层',[row.location_row,row.location_col,row.location_layer].map(display).join(' / ')):'';
   return block(d.order_code,pair('关联库位',list.length+' 个')+pair('复合定位冲突',d.location_locator_conflict_count))+
    block('库位清单',(list.length?page.body:note('本次查询未返回记录。'))+page.pager)+block('库位资料',fields+btn('返回订单详情','returnOrder'));
  });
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
 const datasetViews={businessOrders:'订单',orderActions:'行动',businessLocations:'库位',manifest:'资源',quality:'质量'};
 const datasetTitles={businessOrders:'数据集订单',orderActions:'订单行动记录',businessLocations:'数据集库位',manifest:'资源清单',quality:'数据质量'};
 const viewTabs=()=>'<div class="wb-tabs">'+Object.entries(datasetViews).map(([id,label])=>tabBtn(label,'view',id,view===id)).join('')+'</div>';
 const rootTabs=()=>'<div class="wb-tabs">'+tabBtn('已发布数据集','tab','datasets',!jobOpen)+tabBtn('准备任务','tab','jobs',jobOpen)+'</div>';
 function datasetList(op,key,title,rows=[],row,empty='本次查询未返回记录。'){
  const page=pageRows(op,key,rows,row);
  return block(title,(page.body||note(empty))+page.pager+next(op));
 }
 function qualityItems(value){
  if(!Array.isArray(value))return display(value);
  return value.length?value.map(display).join('、'):'—';
 }
 function actionTable(d){
  const rows=d.actions||[];
  const page=pageRows('orderActions','actions',rows,r=>{
   const time=r.occurred_at_utc??r.event_time_utc;
   const cells=[time,statusText(r.action_type??r.event_type),r.order_id,r.location_code??r.location_id];
   return '<tr>'+cells.map(value=>'<td>'+esc(display(value))+'</td>').join('')+'</tr>';
  });
  const empty='<tr><td colspan="4" class="wb-table-empty">所选窗口无已观察行动</td></tr>';
  const records=rows.length?details('本页行动记录',rows):'';
  return '<table class="wb-action-table"><thead><tr>'+['行动时间（UTC）','行动类型','源订单 ID','库位'].map(t=>'<th scope="col">'+t+'</th>').join('')+'</tr></thead><tbody>'+(page.body||empty)+'</tbody></table>'+page.pager+records+next('orderActions');
 }
 function datasetResult(op,d){
  if(op==='businessOrders')return datasetList(op,'orders','本页订单',d.orders,r=>card(r.order_code??r.order_id,statusText(r.business_type)+' · 源订单 ID '+display(r.order_id),btn('查看该单行动','orderActivity',r.order_key||r.business_type+':'+r.order_id)+details('订单记录',r)));
  if(op==='orderActions'){
   const observedOrders=d.totals?.observed_order_ids_with_action;
   const orderCount=d.observed_order_with_action_count??(Array.isArray(observedOrders)?new Set(observedOrders).size:null);
   const counts='<div class="wb-action-counts">'+pair('已观察行动',d.observed_action_count)+pair('有行动的订单',orderCount)+'</div>';
   const stats=d.segments?.length?paged(op,'segments','时段统计',d.segments,r=>card(r.start_utc,'截至 '+display(r.end_utc)+' · 已观察 '+display(r.observed_action_count)+' 条')):'';
   return block('行动明细',counts+actionTable(d)+details('排除事件计数',d.excluded_event_counts))+stats;
  }
  if(op==='businessLocations')return datasetList(op,'locations','本页库位',d.locations,r=>'<article class="wb-location"><div class="wb-record-line"><strong>'+esc(display(r.location_code??r.code))+'</strong><span>库位 ID　'+esc(display(r.location_id))+'</span></div>'+pair('库区',r.warehouse_area_id)+pair('行 / 列 / 层',[r.location_row,r.location_col,r.location_layer].map(display).join(' / '))+details('库位资料',r)+'</article>');
  if(op==='manifest')return datasetList(op,'resources','数据资源',d.resources,r=>{
   const name=r.resource??r.name;
   return '<details class="wb-resource"><summary class="wb-record-line" aria-label="查看资源资料"><strong>'+esc(display(name==='order_actions'?'订单行动记录':name))+'</strong><span>'+esc(display(r.row_count))+' 条</span></summary>'+jsonRow(r)+'</details>';
  })+datasetList(op,'chunks','资源分块',d.chunks,r=>'<div class="wb-record-line"><strong>'+esc(r.chunk_id)+'</strong><span>'+esc(display(r.record_count))+' 条记录</span></div>'+btn('读取分块','chunk',r.chunk_id))+
   result('chunk',rows=>datasetList('chunk','records','分块记录',rows,jsonRow));
  return block('覆盖与限制',pair('覆盖范围',qualityItems(d.coverage))+pair('限制项',qualityItems(d.limitations))+details('原始质量结果',d))+datasetList(op,'conflicts','冲突记录',d.conflicts,jsonRow,'—');
 }
 function datasets(){
  if(!selected)return block('数据集时间窗口',field('start','起点自（UTC）','datetime-local')+field('end','至（UTC，不含）','datetime-local')+btn('查询已发布数据集','datasets'))+
   result('datasets',d=>block('读取结果',list(d.datasets,r=>card(r.dataset_id,interval(r.start_ts_ms,r.end_ts_ms),btn('打开数据集','open',r.dataset_id)))+next('datasets')));
  const summary='<div class="wb-dataset-summary"><strong>'+esc(selected.dataset_id)+'</strong><span>'+esc(interval(selected.start_ts_ms,selected.end_ts_ms))+'</span></div>';
  const data=states[view]?.data;
  let context='';
  if(view==='businessOrders')context='<div class="wb-filter-label">业务类型</div><div class="wb-tabs">'+types.map(([id,label])=>tabBtn(label,'setType',id,fields.type===id)).join('')+'</div>'+btn('应用筛选','apply',view);
  if(data&&view==='businessLocations')context=pair('已观察库位',data.observed_location_count==null?'—':data.observed_location_count+' 个');
  if(data&&view==='manifest')context=pair('场景版本',data.scene_revision)+statusPair('质量状态',data.quality_status,'info');
  if(data&&view==='quality')context='<div class="wb-quality-status">'+statusPair('质量状态',data.status,'info')+'</div>';
  const head='<section class="section wb-dataset">'+summary+viewTabs()+context+'</section>';
  let filters='';
  if(view==='orderActions'){
   const range='<fieldset class="wb-action-window"><legend>行动窗口（UTC）</legend><div>'+['actionStart','actionEnd'].map((key,i)=>'<input type="datetime-local" step="0.001" aria-label="'+(i?'截止时间（UTC）':'行动起点（UTC）')+'" data-business-field="'+key+'" value="'+esc(fields[key])+'">').join('<span aria-hidden="true">–</span>')+'</div></fieldset>';
   filters=block('筛选条件','<div class="wb-filter-grid">'+select('type','业务类型',types)+field('orderId','源订单 ID')+range+select('bucket','统计间隔',[['300','5 分钟'],['900','15 分钟'],['1800','30 分钟'],['3600','60 分钟']])+'</div>'+btn('应用筛选','apply',view));
  }
  return head+filters+result(view,d=>datasetResult(view,d));
 }
 function jobs(){
  let html=block('',rootTabs()+field('jobId','任务 ID')+btn('查询任务','job'))+result('job',d=>block('任务进度',pair('任务 ID',d.job_id)+statusPair('任务状态',statusText(d.state),d.state==='queued'?'pending':'info')+pair('阶段',d.phase)+pair('已发布数据集',d.dataset_id)+(d.error_code?pair('错误码',d.error_code):'')+details('任务进度',d.progress)+(['queued','running'].includes(d.state)?btn('取消此任务','cancelJob',d.job_id):'')));
  html+=result('cancelJob',d=>note('取消请求结果 · '+d.job_id+' · '+d.state));
  const jobFields=field('start','开始时间（UTC）','datetime-local')+field('end','截止时间（UTC）','datetime-local')+select('jobType','业务范围',[['both','拣货与播种'],...types.slice(1)])+field('scene','场景版本')+field('key','幂等键')+field('zone','展示时区（可选）');
  html+=block('创建离线准备任务','<div class="wb-job-fields">'+jobFields+'</div>'+btn('创建任务','createJob','',!!states.createJob?.loading)+result('createJob',d=>note((d.created?'已登记任务':'已返回原任务')+' · '+d.job_id+' · '+d.state)));
  return html;
 }
 function render(page,selectors=''){
  const insideDataset=selected&&!jobOpen;
  const tabs=insideDataset||jobOpen?'':block('',(warehouseId==='66'?'':selectors)+rootTabs());
  const widthControl=insideDataset&&view==='orderActions'&&typeof setActionPanelWide==='function'?btn(actionWide?'收窄面板':'展开面板','actionWidth'):'';
  const actions=insideDataset?'<div class="wb-head-actions">'+btn('返回数据集','tab','datasets')+widthControl+'</div>':'';
  const body=page==='orders'?orders():'<header class="page-head"><h1>'+esc(jobOpen?'准备任务':selected?datasetTitles[view]:'业务记录追溯')+'</h1>'+actions+'</header>'+tabs+(jobOpen?jobs():datasets());
  return '<div class="warehouse-business"'+(page==='trace'?' data-trace-view="'+(jobOpen?'jobs':view)+'"':' data-order-view="'+(states[orderView]?.data?orderView:'query')+'"')+'>'+(notice?note(notice):'')+body+'</div>';
 }
 async function openView(op){
  if(!Object.hasOwn(datasetViews,op))return;
  const p=datasetParams(op);
  if(view!==op)updatePanelWidth(op==='orderActions');
  view=op;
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
   if(cmd==='tab'){jobOpen=value==='jobs';clearDataset();changed();return;}
   if(cmd==='orderHome'){orderView='';changed();return;}
   if(cmd==='pickOrderLocation'){const index=Number(value);if(Number.isSafeInteger(index)&&states.orderLocations?.data?.locations[index]){orderLocationIndex=index;changed();}return;}
   if(cmd==='returnOrder'){const params=orderParams();orderView='order';if(states.order?.key===JSON.stringify(params)&&states.order.data)changed();else await load('order',params,true);return;}
   if(cmd==='healthReady'){await load(cmd,{},true);return;}
   if(cmd==='slice'){const [key,offset]=value.split('|');if(Number.isSafeInteger(Number(offset))&&Number(offset)>=0)offsets[key]=Number(offset);changed();return;}
   if(cmd==='order'||cmd==='orderLocations'){
    const params=orderParams(),other=cmd==='order'?'orderLocations':'order';
    if(cmd==='orderLocations')orderLocationIndex=0;
    orderView=cmd;if(states[other]?.key!==JSON.stringify(params))delete states[other];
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
   if(cmd==='setType'){if(types.some(([id])=>id===value)&&fields.type!==value){fields.type=value;changed();}return;}
   if(cmd==='actionWidth'&&view==='orderActions'&&!jobOpen){updatePanelWidth(!actionWide);changed();return;}
   if(cmd==='view'||cmd==='apply'){await openView(value);return;}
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
  const op=page==='orders'?orderView:(jobOpen?'job':view);
  const s=states[op];if(s?.params&&!s.loading)return load(op,s.params,true);
 }
 return {render,input,action,actionPanelWide:()=>actionWide,revision:()=>rev,refresh,searchOrder:value=>{input('orderCode',value);return action({cmd:'order'});}};
}
const api={create};
if(typeof module!=='undefined'&&module.exports)module.exports=api;else root.GHSWarehouseBusiness=api;
})(typeof window!=='undefined'?window:globalThis);

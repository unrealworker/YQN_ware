(function(root){
'use strict';
const esc=v=>String(v==null?'':v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const num=v=>v==null||!Number.isFinite(Number(v))?'—':Number(v).toLocaleString('en-US');
const labels={occupied:'有货',empty:'空货位',unknown:'待核验'};
const stateText=s=>labels[s]||labels.unknown;
const urlWarehouse=/(?:^|[?&])warehouseId=([^&]*)/.exec(root.location?.search||'')?.[1];
const warehouseId=()=>urlWarehouse??liveClient?.warehouseId??'108';
const ghsScene=()=>warehouseId()==='108';
const noBinding='<p role="status">当前仓库尚无场景库位绑定。</p>';
const offline='<p role="status">当前仓库的库存接口尚未连接。</p>';
const kv=(k,v)=>'<div class="inventory-field"><span>'+esc(k)+'</span><strong>'+esc(v==null||v===''?'—':v)+'</strong></div>';
const pendingTag=(label,title=label)=>'<span class="inv-pending" title="'+esc(title)+'">'+esc(label)+'</span>';
const watermarkRow=value=>value?kv('完整数据截至',beijing(value)):'<div class="inventory-field"><span>完整数据截至</span>'+pendingTag('待核验','数据完整水位待核验')+'</div>';
const section=(title,body)=>'<section class="section"><div class="section-head"><h2>'+esc(title)+'</h2></div>'+body+'</section>';
const badge=s=>'<span class="inventory-state '+(labels[s]?s:'unknown')+'">'+stateText(s)+'</span>';
const invAction=(title,action,attributes='')=>'<button type="button" class="inv-action" data-action="'+action+'" '+attributes+'>'+esc(title)+'</button>';
const invHead=(title,action='',caption='')=>'<header class="inv-heading"><div><h1>'+esc(title)+'</h1>'+(caption?'<p>'+esc(caption)+'</p>':'')+'</div>'+action+'</header>';
const invCard=(title,body,action='',className='')=>'<section class="inv-card'+(className?' '+className:'')+'">'+(title?'<div class="section-head"><h2>'+esc(title)+'</h2>'+action+'</div>':'')+body+'</section>';
const invMetric=(label,value,extra='')=>'<div class="inv-metric"><span>'+esc(label)+'</span><strong class="num">'+num(value)+'</strong>'+(extra?'<small>'+esc(extra)+'</small>':'')+'</div>';
function beijing(value){
 if(!value||!Number.isFinite(Date.parse(value)))return '—';
 return new Date(Date.parse(value)+28800000).toISOString().slice(0,19).replace(/-/g,'.').replace('T',' ')+' 北京时间';
}
const warehouseNames={warehouse:'仓库档案',warehouses:'仓库目录',integrity:'库存完整性',healthLive:'服务状态',healthReady:'数据源状态'};
const checkLink=key=>invAction(warehouseNames[key],'warehouse-check','data-id="'+key+'"');
const percentage=(value,total,places=1)=>Number.isFinite(value)&&total>0?(value===0?'0':(100*value/total).toFixed(places))+'%':'—';
const locationParts=s=>[['有货',s?.occupiedCount,'#2569F0'],['无库存',s?.emptyCount,'#D8E3FC'],['待核验',s?.unknownCount,'#A2A6AF']].map(([label,value,color])=>({label,value,color}));
const overviewIconPaths={
 refresh:'M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8 M21 3v5h-5 M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16 M3 21v-5h5',
 open:'M6 18 18 6 M6 6h12v12',next:'m9 18 6-6-6-6',
 loading:'M21 12a9 9 0 1 1-6.22-8.56',
 verified:'M22 12a10 10 0 1 1-20 0 10 10 0 0 1 20 0 M7.5 12l3 3 6-6',
 alert:'M22 12a10 10 0 1 1-20 0 10 10 0 0 1 20 0 M12 8v4 M12 16h.01',
 cloudOff:'m2 2 20 20 M5.78 5.78A7 7 0 0 0 9 19h9.4 M11 5.1A7 7 0 0 1 16 10h2a5 5 0 0 1 4.76 6.52',
 retry:'M21 12a9 9 0 1 1-9-9 9.75 9.75 0 0 1 6.74 2.74L21 8 M21 3v5h-5'
};
const overviewGlyph=icon=>'<svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><path d="'+overviewIconPaths[icon]+'"/></svg>';
function overviewAction(title,action,attributes,icon){
 const glyph=overviewGlyph(icon);
 return '<button type="button" class="inv-action" data-action="'+action+'" '+attributes+'>'+
  (icon==='next'?esc(title)+glyph:glyph+esc(title))+'</button>';
}
function overviewLoading(viewLocations){
 const skeleton='<i class="inv-placeholder" aria-hidden="true"></i>';
 const metric=(label,cls)=>'<div class="'+cls+'"><span>'+label+'</span>'+skeleton+'</div>';
 const totals='<section class="inv-hero inv-overview-totals inv-loading-totals" aria-busy="true">'+
  metric('库存总量（件）','inv-headline')+metric('可用库存（件）','inv-metric')+
  metric('有货库位','inv-metric')+metric('SKU 编码数','inv-metric')+'</section>';
 const classes=['有货','无库存','待核验'].map(label=>'<div><span>'+label+'</span>'+skeleton+'</div>').join('');
 const occupancy=invCard('库位占用','<div class="inv-occupancy inv-loading-occupancy"><i class="inv-placeholder-ring" aria-hidden="true"></i><div>'+classes+'</div></div>',viewLocations);
 const times=['读取来源','完整数据截至'].map(label=>'<div class="inventory-field"><span>'+label+'</span>'+skeleton+'</div>').join('');
 return totals+occupancy+invCard('库存数据时间','<div class="inv-overview-time">'+times+'</div>','','inv-time-card');
}
function renderOverview(state,{ring}){
 if(state?.data?.source?.warehouseId!=null&&state.data.source.warehouseId!==warehouseId())return invHead('仓库运营总览')+offline;
 const s=state?.data?.summary,source=state?.data?.source;
 const viewLocations=overviewAction('查看库位','nav','data-page="inventory"','open');
 const links=Object.entries(warehouseNames).map(([key,label])=>overviewAction(label,'warehouse-check','data-id="'+key+'"','next')).join('');
 const warehouseCard=invCard('仓库信息','<div class="inv-links">'+links+'</div>');
 const failed=state?.status==='error';
 if(failed||state?.status==='loading'||!s){
  const badge='<span role="status" class="inv-request-badge">'+overviewGlyph(failed?'alert':'loading')+(failed?'读取失败':'正在读取')+'</span>';
  const header=invHead('仓库运营总览',badge,'整仓库存摘要');
  const errorCard='<section class="inv-card inv-overview-error"><span class="inv-error-symbol">'+overviewGlyph('cloudOff')+'</span><h2>库存摘要读取失败</h2><p>本次未取得库存数量、库位占用及数据时间。</p>'+
   overviewAction('重新获取','inventory-summary-refresh','','retry')+'</section>';
  const body=failed?errorCard+warehouseCard+invCard('库位库存','',viewLocations,'inv-location-link'):overviewLoading(viewLocations)+warehouseCard;
  return '<div class="inv-board inv-overview inv-overview-'+(failed?'failed':'loading')+'">'+header+body+'</div>';
 }
 const caption=(state?.error?'刷新失败，上次读取　':'接口读取　')+beijing(source?.readAt);
 const origin=source?.sourceMode&&source.warehouseId?String(source.sourceMode).toUpperCase()+' · 仓库 '+source.warehouseId:null;
 const total=s?.locationCount;
 const parts=locationParts(s);
 const wideValues=num(s?.quantity).length>8||num(s?.availableQuantity).length>8;
 const counts='<section class="inv-hero inv-overview-totals'+(wideValues?' inv-wide-values':'')+'"><div class="inv-headline"><span>库存总量（件）</span><strong class="num">'+num(s?.quantity)+'</strong></div>'+invMetric('可用库存（件）',s?.availableQuantity,'占总量 '+percentage(s?.availableQuantity,s?.quantity,2))+invMetric('有货库位',s?.occupiedCount)+invMetric('SKU 编码数',s?.skuCount)+'</section>';
 const breakdown='<table class="inv-breakdown"><thead><tr><th>库位状态</th><th>数量</th><th>占比</th></tr></thead><tbody>'+parts.map(p=>'<tr><th><i style="background:'+p.color+'"></i>'+p.label+'</th><td>'+num(p.value)+'</td><td>'+percentage(p.value,total)+'</td></tr>').join('')+'</tbody></table>';
 const occupancy=invCard('库位占用','<div class="inv-occupancy">'+ring(parts,num(total),'库位总数')+breakdown+'</div>',viewLocations);
 const dataTime=invCard('库存数据时间','<div class="inv-overview-time">'+kv('读取来源',origin)+watermarkRow(source?.completeThrough)+'</div>','','inv-time-card');
 const refresh=state?.pending?overviewAction('正在刷新','inventory-summary-refresh','disabled','loading'):
  overviewAction('刷新库存','inventory-summary-refresh','','refresh');
 return '<div class="inv-board inv-overview">'+invHead('仓库运营总览',refresh,caption)+counts+occupancy+
  dataTime+warehouseCard+'</div>';
}
const whPlaceholder=(width,height=12)=>'<i class="wh-skeleton" aria-hidden="true" style="width:'+width+'px;height:'+height+'px"></i>';
function warehouseReadBadge(state){
 const [icon,label]=state==='ready'?['verified','读取成功']:state==='error'?['alert','读取失败']:['loading','正在读取'];
 return '<span class="wh-read-badge" role="status">'+overviewGlyph(icon)+label+'</span>';
}
function warehouseReadError(key,message){
 const reasons={warehouse:'暂时无法显示仓库资料和档案时间。',warehouses:'暂时无法显示收录数量和当前仓库记录。',integrity:'暂时无法取得核验结果和异常记录数。'};
 return '<section class="inv-card wh-error-card" title="'+esc(message)+'"><span class="wh-error-icon">'+overviewGlyph('cloudOff')+'</span>'+
  '<h2>'+warehouseNames[key]+'读取失败</h2><p>'+reasons[key]+'</p>'+
  '<button type="button" class="inv-action wh-retry" data-action="warehouse-check-retry">'+overviewGlyph('retry')+'重新读取</button></section>';
}
function renderWarehouseInfo(key,result,summarySource){
 const health=key==='healthReady'||key==='healthLive';
 const d=result?.data;
 const mismatch=[d?.warehouse_id,d?.warehouse?.warehouse_id].some(id=>id!=null&&String(id)!==warehouseId());
 const state=result?.error||mismatch?'error':d?'ready':'loading';
 const back=invAction('返回','warehouse-check-back');
 const wrap=body=>'<div class="inv-board wh-check wh-'+(health?'health':key)+'"'+(health?'':' data-state="'+state+'"')+'>'+
  invHead(health?'服务与数据源':warehouseNames[key],(health?'':warehouseReadBadge(state))+back)+body+'</div>';
 if(health)return root.TwinWarehouseHealth.render(result,{esc,kv,beijing,invCard,pendingTag,watermarkRow,overviewGlyph,summarySource,wrap,placeholder:whPlaceholder});
 if(state==='error')return wrap(warehouseReadError(key,result?.error||'接口返回的仓库与当前仓库不一致。'));
 const dateOnly=v=>beijing(v).replace(' 北京时间','');
 const field=(label,value,width)=>d?kv(label,value):'<div class="inventory-field"><span>'+label+'</span>'+whPlaceholder(width)+'</div>';
 const time=d?.source_read_at_utc||result?.readAt;
 if(key==='warehouse'){
  const w=d?.warehouse||{};
  const identity=d?'<strong>'+esc(w.warehouse_code)+'</strong><p>'+esc(w.warehouse_name)+'</p>':whPlaceholder(160,24)+whPlaceholder(249,17);
  return wrap(invCard('','<div class="wh-highlight">'+identity+'</div>','','wh-id')+
   invCard('基础资料',field('仓库 ID',d?.warehouse_id,55)+field('州 / 省',w.province,39)+field('运营状态',typeof w.warehouse_status==='boolean'?(w.warehouse_status?'启用':'停用'):w.warehouse_status,61)+field('时区',w.time_zone,152),'','wh-base')+
   invCard('档案时间',field('上次更新',dateOnly(w.warehouse_updated_at),139)+field('接口读取',dateOnly(time),139)+kv('时间显示','北京时间'),'','wh-file-time'));
 }
 if(key==='warehouses'){
  const w=d?.warehouses.find(row=>String(row.warehouse_id)===warehouseId());
  let record='<div class="wh-highlight">'+whPlaceholder(142,23)+whPlaceholder(220,14)+whPlaceholder(85)+'</div>';
  if(d)record=w?'<div class="wh-highlight"><strong>'+esc(w.warehouse_code)+'</strong><p>'+esc(w.warehouse_name)+'</p><small>仓库 ID　'+esc(w.warehouse_id)+'</small></div>'+invAction('查看仓库档案','warehouse-check','data-id="warehouse"'):'<p>本次目录未收录当前仓库。</p>';
  return wrap(invCard('','<div class="wh-highlight"><span>接口收录仓库</span>'+(d?'<strong class="num">'+num(d.total)+'</strong>':whPlaceholder(77,28))+'</div>','','wh-count')+
   invCard('当前仓库',record+field('接口读取',dateOnly(time),138),'','wh-directory'));
 }
 const passed=d?.integrity_status==='passed',label=passed?'通过':d?.integrity_status||'—';
 const verdict='<span>核验结果</span>'+(d?'<strong>'+esc(label)+'</strong>':whPlaceholder(79,20))+(passed?'<svg class="wh-check-mark" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="9"/><path d="m8 12 3 3 5-6"/></svg>':'');
 const counts=items=>items.map(([name,label,width])=>field(label,num(d?.counts?.[name]),width)).join('');
 return wrap(invCard('','<div class="wh-source-time">'+(d?esc(beijing(time)):whPlaceholder(185,13))+'</div><div class="wh-highlight wh-verdict">'+verdict+'</div>','','wh-verification')+
  invCard('库位档案',counts([['location_count','库位数',80],['location_key_issue_count','库位键异常',51],['location_missing_code_count','缺少库位编码',61]]),'','wh-profiles')+
  invCard('库存明细',counts([['inventory_record_count','明细记录',86],['inventory_key_issue_count','库存键异常',55],['orphan_inventory_count','孤立库存记录',64],['unknown_inventory_quantity_count','库存数量未知',59]])+(d?watermarkRow(d.complete_through_utc):field('完整数据截至',null,125)),'','wh-records'));
}
function filterPage(rows,f={},size=20){
 const q=String(f.query||'').trim().toLowerCase(),state=f.state||'all';
 const matches=rows.filter(r=>(state==='all'||state===r.state)&&(!q||r.code.toLowerCase().includes(q)||r.id===q));
 const pages=Math.max(1,Math.ceil(matches.length/size)),page=Math.max(1,Math.min(pages,Number(f.page)||1));
 return {rows:matches.slice((page-1)*size,page*size),total:matches.length,page,pages};
}
function renderDetail(envelope){
 if(!ghsScene()&&(envelope?.source?.mode!=='api'||envelope?.location?.warehouseId!==warehouseId()))return offline;
 if(envelope&&envelope.mappingStatus==='unknown')return '<div class="notice-row">库存明细暂不可用。</div>';
 if(!envelope||envelope.mappingStatus!=='mapped'||!envelope.location)
  return '<div class="notice-row">库位编码未匹配，库存未知。</div>';
 const l=envelope.location,f=l.fields||{},t=l.totals||{},items=l.items||[],source=envelope.source||{};
 if(source.mode==='api'&&envelope.area)return floorPanel({state:'ready',code:l.code,sequence:envelope.floor?.sequence,palletCount:envelope.floor?.palletCount,location:l});
 if(source.mode==='api')return renderInventoryRecord(envelope);
 const emptyDetail=l.state==='unknown'?'库存明细待核验。':l.emptyReason==='no_inventory_record'?'本次快照未关联库存记录。':'本次快照无库存明细。';
 let html='<header class="page-head"><div class="title-row"><h1>'+esc(envelope.area?'全区库存详情':'库位详情')+'</h1><span class="source scene">库存快照</span></div><p>'+esc(source.exportedAt||'快照时间未知')+'</p></header>';
 html+='<div class="selection-card inventory-location"><div class="flex-between"><h2>'+esc(l.code)+'</h2>'+badge(l.state)+'</div></div>';
 html+='<div class="kpis verified-kpis"><div class="kpi"><span>库存总量 / 件</span><strong class="num">'+num(t.quantity)+'</strong></div><div class="kpi"><span>可用数量 / 件</span><strong class="num">'+num(t.availableQuantity)+'</strong></div></div>';
 html+=section('库存构成',kv('已分配 / 件',num(t.allocationQuantity))+kv('冻结 / 件',num(t.freezeQuantity))+kv('待移入 / 件',num(t.waitMoveInQuantity))+kv('待移出 / 件',num(t.waitMoveOutQuantity)));
 html+=section('库位信息',kv('库位 ID',l.id)+(envelope.sceneBinding?kv('场景匹配',envelope.mappingConfidence==='confirmed'?'已确认绑定':'编码匹配 · 待复核'):'')+kv('仓库',l.warehouseCode||'GHS_CA_US')+kv('库区 ID',f.warehouse_area_id)+kv('排 / 列 / 层（WMS 原值）',[f.location_row,f.location_col,f.location_layer].map(v=>v==null?'—':v).join(' / '))+kv('横向序号',f.horizontal_num)+kv('库位状态（源编码）',f.location_status)+kv('库位类型（源编码）',f.location_type)+kv('长 × 宽 × 高 / 米',[f.location_length_m,f.location_width_m,f.location_height_m].map(v=>v==null?'—':v).join(' × ')));
 html+=section('库存明细 · '+num(l.recordCount)+' 条 / '+num(l.skuCount)+' 个 SKU',items.length?'<div class="inventory-items">'+items.map(item=>'<article class="list-row"><div class="row-title"><strong>'+esc(item.sku)+'</strong><span class="num">'+num(item.quantity)+' 件</span></div><div class="row-sub">记录 '+esc(item.id)+'</div><div class="row-foot"><span>可用 '+num(item.availableQuantity)+'</span><span>已分配 '+num(item.allocationQuantity)+' · 冻结 '+num(item.freezeQuantity)+'</span></div><p class="small muted">'+esc(item.updatedAt||'更新时间未知')+' (UTC+8)</p></article>').join('')+'</div>':'<p class="small">'+emptyDetail+'</p>');
 html+=section('数据时间',kv('库存最近更新（UTC+8）',l.updatedAtMax)+kv('库位档案更新（源值）',f.location_updated_at));
 return html;
}
const locationGlyphs={
 database:'M3 6c0-2 4-3.5 9-3.5s9 1.5 9 3.5-4 3.5-9 3.5S3 8 3 6z M3 6v12c0 2 4 3.5 9 3.5s9-1.5 9-3.5V6 M3 12c0 2 4 3.5 9 3.5s9-1.5 9-3.5',
 box:'m12 2 9 5-9 5-9-5 9-5z M3 7v10l9 5 9-5V7 M12 12v10 M7.5 4.5l9 5',
 layers:'m12 3 9 5-9 5-9-5 9-5z M3 12l9 5 9-5 M3 16l9 5 9-5',
 open:'m2 8 5-5 5 3 5-3 5 5-5 3-5-3-5 3-5-3z M4 11v6l8 5 8-5v-6 M12 14v8',
 search:'M21 21l-4.34-4.34 M19 11a8 8 0 1 1-16 0 8 8 0 0 1 16 0', clear:'M18 6 6 18 M6 6l12 12'
};
const locationGlyph=name=>'<svg class="loc-glyph" aria-hidden="true" viewBox="0 0 24 24"><path d="'+locationGlyphs[name]+'"/></svg>';
const locationMetric=(label,value,glyph)=>'<div class="inv-metric"><span>'+esc(label)+'</span><strong class="num">'+num(value)+'</strong><i class="loc-metric-icon">'+locationGlyph(glyph)+'</i></div>';
function renderInventoryRecord({location:l,source,sceneBinding,mappingConfidence,cadId,itemsStatus,itemsError}){
 const t=l.totals||{},f=l.fields||{},items=l.items||[],empty=l.state==='empty',rack=!empty;
 const partial=itemsStatus==='loading'||itemsStatus==='error',failed=itemsStatus==='error';
 const title=empty?'空货位详情':sceneBinding?'货架区 / 库位详情':'库位详情';
 const part=(k,v)=>kv(k,num(v));
 const coords=[['排',f.location_row],['列',f.location_col],['层',f.location_layer]];
 const position='<div class="inv-coordinates">'+coords.map(([key,value])=>'<div><strong>'+esc(value==null?'—':String(value).padStart(2,'0'))+'</strong><span>'+esc(value==null?key:'第 '+value+' '+key)+'</span></div>').join('')+'</div>';
 const code='<strong class="loc-code">'+esc(l.code||l.id)+'</strong>';
 const lookup=partial?'':invAction('重新查询','inventory-live-retry-detail','data-id="'+esc(l.id)+'"');
 const amounts='<div class="inv-metrics">'+invMetric('库存量（件）',t.quantity)+invMetric('可用量（件）',t.availableQuantity)+'</div>';
 const identity=rack?'<section class="inv-hero loc-identity">'+code+'<p class="inv-sub">库位 ID '+esc(l.id)+'</p><h3>空间坐标</h3>'+position+'</section>':
  invCard('',code+'<p class="inv-sub">'+esc(beijing(source?.readAt))+'</p>'+amounts,'','loc-identity');
 const metrics=invCard('库位库存','<div class="inv-metrics">'+locationMetric('件',t.quantity,'box')+locationMetric('SKU',l.skuCount,'layers')+'</div>','','loc-rack-totals');
 const info=kv('库位 ID',l.id)+kv('库区 ID',f.warehouse_area_id)+kv('仓库',l.warehouseCode||liveClient?.warehouseCode);
 const mapping=sceneBinding?kv('场景匹配',mappingConfidence==='confirmed'?'已确认绑定':'编码匹配 · 待复核'):'';
 const itemReadBadge='<span class="'+(failed?'loc-read-error-badge':'loc-reading-badge')+'" role="status">'+overviewGlyph(failed?'alert':'loading')+(failed?'物料明细读取失败':'正在读取物料明细')+'</span>';
 const contents=partial?'<div class="loc-item-read" data-items-state="'+itemsStatus+'">'+itemReadBadge+
  (failed?'<p>'+esc(itemsError)+' 已保留缓存中的库位信息和库存数量。</p>'+overviewAction('重新读取物料明细','inventory-live-retry-detail','data-id="'+esc(l.id)+'"','retry'):'<p>库位信息和库存数量已从缓存显示。</p>')+'</div>':
  items.length?'<div class="inventory-items">'+items.map((i,n)=>'<details class="inv-item"><summary class="inv-stock-row"><i aria-hidden="true" style="--group:'+['#2569f0','#98b6ed','#6985ad','#526d90'][n%4]+'"></i><div><strong>'+esc(i.sku||'—')+'</strong><small>记录 '+esc(i.id)+'</small></div><b>'+num(i.quantity)+' 件</b></summary>'+part('可用 / 件',i.availableQuantity)+part('已分配 / 件',i.allocationQuantity)+part('冻结 / 件',i.freezeQuantity)+kv('更新时间',i.updatedAt)+'</details>').join('')+'</div>':
  '<div class="loc-empty"><span aria-hidden="true">'+locationGlyph('open')+'</span><div><strong>'+(empty?'无库存记录':l.state==='unknown'?'库存明细待核验。':'本次查询无库存明细。')+'</strong><p>'+num(l.recordCount)+' 条明细 · '+num(l.skuCount)+' 个 SKU</p></div></div>';
 let body;
 if(empty){
  body=invCard('库存明细',contents,'','loc-items')+invCard('库位信息',info+lookup,'','loc-empty-info');
 }else{
  body=metrics+invCard('',kv('可用库存',num(t.availableQuantity)+' 件')+kv('冻结 / 分配 / 待出',[t.freezeQuantity,t.allocationQuantity,t.waitMoveOutQuantity].map(num).join(' / ')+' 件')+kv('区域 ID',f.warehouse_area_id)+(cadId?kv('场景构件',cadId):''),'','loc-rack-info')+
   '<div class="loc-updated">'+kv('库存更新时间',l.updatedAtMax&&Number.isFinite(Date.parse(l.updatedAtMax))?beijing(l.updatedAtMax).replace(' 北京时间',''):l.updatedAtMax)+'</div>';
 }
 if(partial&&rack)body+=invCard('物料明细',contents,'','loc-items');
 const extra='<details class="inv-card inv-extended"><summary>库存构成与档案</summary>'+kv('库存状态',stateText(l.state))+mapping+(rack?info+(partial?'':contents):'')+part('可用库存 / 件',t.availableQuantity)+part('已分配 / 件',t.allocationQuantity)+part('冻结 / 件',t.freezeQuantity)+part('待移入 / 件',t.waitMoveInQuantity)+part('待移出 / 件',t.waitMoveOutQuantity)+kv('库存最近更新（UTC+8）',l.updatedAtMax)+kv('库位档案更新',f.location_updated_at)+kv('库位状态（源编码）',f.location_status)+kv('库位类型（源编码）',f.location_type)+kv('长 × 宽 × 高 / 米',[f.location_length_m,f.location_width_m,f.location_height_m].map(v=>v??'—').join(' × '))+(empty?'':lookup)+'</details>';
 const actions=partial?'<div class="loc-read-actions">'+itemReadBadge+invAction('返回','back')+'</div>':invAction('返回','back');
 return '<div class="inv-board loc-record '+(empty?'loc-vacant':'loc-rack')+'" data-read-state="'+(partial?'partial':'ready')+'">'+invHead(title,actions,partial?'缓存数据 · '+beijing(source?.readAt):'')+identity+body+extra+'</div>';
}
let index=null,revision=0;
const byId=new Map(),shards=new Map(),pending=new Map(),errors=new Map(),listeners=new Set();
const changed=()=>{revision++;listeners.forEach(fn=>fn());};
const shardName=name=>typeof name==='string'&&/^\d{3}\.json$/.test(name)&&Number(name.slice(0,3))<128;
function script(key,url){
 if(pending.has(key)||errors.has(key))return;
 const el=root.document.createElement('script');pending.set(key,el);el.src=url;el.async=true;
 const fail=message=>{pending.delete(key);el.remove();errors.set(key,message);changed();};
 el.onerror=()=>fail('库存文件读取失败。');
 el.onload=()=>{pending.delete(key);el.remove();if(key==='index'?!index:!shards.has(key))fail(errors.get(key)||'库存文件缺少有效数据。');};
 root.document.head.appendChild(el);
}
function loadIndex(retry=false){if(liveClient||index||!ghsScene())return;if(retry)errors.delete('index');script('index','../data/inventory/index.js');}
function loadLocation(id,retry=false){
 if(liveClient){ensureLiveDetail(String(id),retry);if(retry)changed();return;}
 if(!ghsScene())return;
 if(!index){loadIndex(retry);return;}
 const row=byId.get(String(id));if(!row||shards.has(row.shard))return;
 if(retry)errors.delete(row.shard);
 if(!shardName(row.shard))return;
 script(row.shard,'../data/inventory/'+row.shard.replace('.json','.js'));
}
function receive(data){
 if(liveClient||!ghsScene())return;
 const key=data&&data.kind==='shard'?data.shard:'index';
 try{
  if(!data||data.schemaVersion!==1||typeof data.snapshotId!=='string')throw Error('schema');
  if(data.kind==='index'){
   if(data.warehouseId!=='108'||data.warehouseCode!=='GHS_CA_US'||!Array.isArray(data.locations)||!data.source||!data.summary)throw Error('warehouse');
   if(root.GHSInventorySummary&&root.GHSInventorySummary.snapshotId!==data.snapshotId)throw Error('summary snapshot');
   const ids=new Set(),codes=new Set();for(const r of data.locations){if(typeof r.id!=='string'||!r.id||typeof r.code!=='string'||!r.code||ids.has(r.id)||codes.has(r.code)||!labels[r.state]||!shardName(r.shard))throw Error('location');ids.add(r.id);codes.add(r.code);}
   index=data;byId.clear();shards.clear();data.locations.forEach(r=>byId.set(r.id,r));
  }else if(data.kind==='shard'){
   if(!index||data.snapshotId!==index.snapshotId||!shardName(data.shard)||!data.locations)throw Error('snapshot');
   for(const [id,l] of Object.entries(data.locations)){
    const row=byId.get(id);
    if(!row||row.shard!==data.shard||l.id!==id||l.code!==row.code||l.warehouseId!=='108'||l.state!==row.state||!l.totals||l.totals.quantity!==row.quantity||!Array.isArray(l.items))throw Error('identity');
   }
   shards.set(data.shard,data.locations);
   // Bound browser memory while letting cached native scene details stay independent.
   if(shards.size>8)shards.delete(shards.keys().next().value);
  }else throw Error('kind');
  errors.delete(key);changed();
 }catch(e){errors.set(key,'库存文件校验失败。');changed();}
}
function renderList(f){
 if(liveClient)return renderLiveList(f);
 if(!ghsScene())return invHead('库存与货位')+offline;
 if(!index){loadIndex();const error=errors.get('index');return '<header class="page-head"><h1>库存与货位</h1><p>库存快照</p></header><p role="status">'+esc(error||'正在读取库位索引…')+'</p>'+(error?'<button class="btn" data-action="inventory-retry">重新读取</button>':'');}
 const s=index.summary,p=filterPage(index.locations,f);f.page=p.page;
 let html='<header class="page-head"><div class="title-row"><h1>库存与货位</h1><span class="source scene">库存快照</span></div><p>'+esc(index.source.exportedAt)+'</p></header>';
 html+='<div class="kpis verified-kpis">'+[['库存总量 / 件',s.quantity],['可用数量 / 件',s.availableQuantity],['有货库位',s.occupiedCount],['无库存库位',s.emptyCount]].map(([k,v])=>'<div class="kpi"><span>'+k+'</span><strong class="num">'+num(v)+'</strong></div>').join('')+'</div>';
 html+='<p class="small muted">库位档案 '+num(s.locationCount)+' 个</p>';
 html+='<label class="search inventory-search"><svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="m20 20-5-5 M17 10a7 7 0 1 1-14 0 7 7 0 0 1 14 0"/></svg><input type="search" aria-label="搜索库位编码或 ID" data-search="inventory" value="'+esc(f.query||'')+'" placeholder="搜索库位编码 / ID" autocomplete="off"></label><div class="inventory-filters">'+[['all','全部'],['occupied','有货'],['empty','空货位'],['unknown','待核验']].map(([v,t])=>'<button class="btn '+((f.state||'all')===v?'primary':'')+'" data-action="inventory-state" data-value="'+v+'">'+t+'</button>').join('')+'</div>';
 html+='<div class="row-list">'+p.rows.map(l=>'<button class="list-row inventory-result" data-action="inventory-location" data-id="'+esc(l.id)+'"><span class="row-title"><strong>'+esc(l.code)+'</strong>'+badge(l.state)+'</span><span class="row-foot"><span>'+num(l.quantity)+' 件 · '+num(l.skuCount)+' 个 SKU</span><span class="link">查看详情 →</span></span></button>').join('')+(p.rows.length?'':'<p class="small">没有符合条件的库位。</p>')+'</div>';
 html+='<div class="inventory-pager"><button class="btn" data-action="page" data-scope="inventory" data-value="'+(p.page-1)+'"'+(p.page===1?' disabled':'')+'>上一页</button><span>'+p.page+' / '+p.pages+' · '+num(p.total)+' 个</span><button class="btn" data-action="page" data-scope="inventory" data-value="'+(p.page+1)+'"'+(p.page===p.pages?' disabled':'')+'>下一页</button></div>';
 return html;
}
function renderLocation(id,expectedCode){
 id=String(id??'');
 if(liveClient)return liveLocation(id,expectedCode||liveState.codes.get(id));
 if(!root.GHSInventorySummary||!ghsScene())return locationDetailLoading(id,expectedCode);
 const row=byId.get(id),code=expectedCode||row?.code;
 if(index&&(!row||(expectedCode&&row.code!==expectedCode)))return locationDetailFailure(id,code,'未找到该库位。');
 const shard=row&&shards.get(row.shard);
 if(!shard){
  loadLocation(id);
  const error=errors.get(row?.shard||'index');
  return error?locationDetailFailure(id,code,error,{retry:row?'inventory-retry-location':'inventory-retry'}):
   locationDetailLoading(id,code,{loadingLabel:'正在读取库存明细'});
 }
 const location=shard[id];
 if(!location)return locationDetailFailure(id,code,'未找到该库位。');
 return '<div data-read-state="ready">'+invAction('返回库存列表','back')+renderDetail({mappingStatus:'mapped',source:index.source,location})+'</div>';
}
function hasLocation(query){
 const key=String(query).toLowerCase();
 if(liveClient)return [...liveIdentities()].some(r=>r.id===query||r.code.toLowerCase()===key);
 return ghsScene()&&!!index&&(byId.has(query)||index.locations.some(l=>l.code.toLowerCase()===key));
}
function floorBinding(detail){
 if(detail?.kind!=='material'||!acceptsSceneInventory(detail.inventory))return null;
 if(ghsScene()){
  const data=root.GHSFloorZones;
  if(!data?.instances||!Object.hasOwn(data.instances,detail.cadId))return null;
  const pallet=data.instances[detail.cadId];
  const zone=data.zones?.[pallet.zoneCode];
  return {code:pallet.zoneCode,sequence:pallet.sequence,...zone,areaId:'513',valid:data.schemaVersion===1};
 }
 const inventory=detail.inventory;
 if(inventory?.area!==true||!inventory.floor)return null;
 const {sequence,palletCount}=inventory.floor;
 return {code:inventory.locationCode,locationId:inventory.locationId,sequence:String(sequence).padStart(2,'0'),palletCount,areaId:'221',valid:inventory.mappingStatus==='mapped'};
}
function isFloorSelection(detail){
 return !!floorBinding(detail);
}
function floorLoading(key,message,id){
 const error=errors.get(key);
 if(!error)return '<p role="status">'+esc(message)+'</p>';
 const action=key==='index'?'inventory-retry':'inventory-retry-location';
 return '<p role="status">'+esc(error)+'</p><button class="btn" data-action="'+action+'"'+(id?' data-id="'+esc(id)+'"':'')+'>重新读取</button>';
}
function floorPanel(options){
 return root.TwinFloorInventory.render(options,{esc,num,beijing,overviewGlyph,locationGlyph,invAction,kv});
}
function renderFloorZone(detail){
 const binding=floorBinding(detail);
 if(!binding)return noBinding;
 if(liveClient||!ghsScene()||!root.GHSInventorySummary){
  const result=liveClient?floorStock(binding):{state:'loading'};
  return floorPanel({...result,code:binding.code,sequence:binding.sequence,palletCount:binding.palletCount});
 }
 const data=root.GHSFloorZones,pallet=data.instances[detail.cadId],zone=data.zones[pallet.zoneCode];
 let html='<button class="back" data-action="back">返回</button><header class="page-head"><h1>地堆区库存</h1><p>'+esc(pallet.zoneCode)+'</p></header>';
 if(data.schemaVersion!==1||!root.GHSInventorySummary||data.snapshotId!==root.GHSInventorySummary.snapshotId||!zone)
  return html+'<p role="status">地堆区索引与库存快照未通过校验。</p>';
 html+=section('选中托位',kv('本托序号',pallet.sequence)+kv('区内托位数',zone.palletCount)+kv('单托库存明细','未提供'));
 if(zone.locationId===null)return html+'<p class="notice-row">本次快照缺少该区档案，区内库存未知。</p>';
 if(!index){loadIndex();return html+floorLoading('index','正在读取库位索引…');}
 const row=byId.get(zone.locationId);
 if(data.snapshotId!==index.snapshotId||!row||row.code!==pallet.zoneCode)return html+'<p role="status">地堆区档案与库存快照不一致。</p>';
 const shard=shards.get(row.shard);
 if(!shard){loadLocation(row.id);return html+floorLoading(row.shard,'正在读取区级库存明细…',row.id);}
 const location=shard[row.id];
 if(!location||String(location.fields?.warehouse_area_id)!=='513')return html+'<p role="status">地堆区库存明细未通过库区校验。</p>';
 const totals=location.totals;
 const status={occupied:'区内有库存',empty:'本次快照全区无库存',unknown:'区内库存待核验'};
 html+=section('全区库存',kv('快照时间',index.source.exportedAt)+kv('库存状态',status[location.state])+kv('库存总量 / 件',num(totals.quantity))+kv('可用数量 / 件',num(totals.availableQuantity))+kv('已分配 / 件',num(totals.allocationQuantity))+kv('冻结 / 件',num(totals.freezeQuantity)));
 const skuTotals=new Map();
 for(const item of location.items){
  const current=skuTotals.get(item.sku)||{quantity:0,available:0};
  current.quantity+=item.quantity;
  current.available+=item.availableQuantity;
  skuTotals.set(item.sku,current);
 }
 const rows=[...skuTotals].sort(([a],[b])=>a.localeCompare(b)).map(([sku,t])=>'<article class="list-row"><div class="row-title"><strong>'+esc(sku)+'</strong><span>'+num(t.quantity)+' 件</span></div><div class="row-foot">可用 '+num(t.available)+' 件</div></article>');
 return html+section('全区 SKU · '+num(skuTotals.size),rows.length?rows.join(''):'<p class="small">本次快照无 SKU 明细。</p>');
}
const idle=()=>({status:'idle',data:null,error:null});
const maxBrowsedCodes=2000;
const visibleRows=20,listBatchSize=100;
const newLiveState=()=>({summary:idle(),page:idle(),detail:idle(),basicDetail:idle(),floorZone:idle(),detailTransport:null,
 listState:'all',pages:[{first:1,cursor:'0',stateFilter:'all'}],codes:new Map(),lookup:null});
let liveClient=null,liveState=newLiveState();
function setLiveClient(client){
 if(client?.warehouseId&&urlWarehouse!=null&&client.warehouseId!==urlWarehouse)client=null;
 if(liveClient===client)return;
 if(liveState.lookup?.timer!=null)root.clearTimeout(liveState.lookup.timer);
 liveClient=client;liveState=newLiveState();changed();
}
function rememberPageCodes(state,rows){
 for(const row of rows){
  state.codes.delete(row.id);
  if(row.code)state.codes.set(row.id,row.code);
 }
 while(state.codes.size>maxBrowsedCodes)state.codes.delete(state.codes.keys().next().value);
}
// Only the latest selection/page may update its view, even when the previous request finishes last.
function requestState(slot,key,fetch,retry=false){
 const state=liveState,previous=state[slot];
 if(previous.key===key && (previous.pending||!retry))return previous;
 const request={status:'loading',key,data:null,error:null,pending:true};
 state[slot]=request;
 async function start(){
  // Keep at most one detail in the transport queue; intermediate selections never consume a rate-limit slot.
  if(slot==='detail' && state.detailTransport)await state.detailTransport.catch(()=>{});
  if(state!==liveState || state[slot]!==request)return;
  const fetchPromise=fetch();
  if(slot==='detail')state.detailTransport=fetchPromise;
  try{return await fetchPromise;}
  finally{if(slot==='detail'&&state.detailTransport===fetchPromise)state.detailTransport=null;}
 }
 Promise.resolve().then(start).then(data=>{
  if(liveState[slot]!==request)return;
  if(slot==='page')rememberPageCodes(state,data.rows);
  Object.assign(request,{status:'ready',data,pending:false});changed();
 },error=>{
  if(liveState[slot]!==request)return;
  Object.assign(request,{status:'error',data:null,error,pending:false});changed();
 });
 return request;
}
function loadSummary(retry=false){
 const client=liveClient;
 if(client)return requestState('summary','warehouse',()=>client.summary(),retry);
}
async function refreshSummary(){
 const client=liveClient,state=liveState,previous=state.summary;
 if(!client||previous.pending)return;
 const request={key:'warehouse',data:previous.data,status:previous.data?'ready':'loading',pending:true,error:null};
 state.summary=request;
 changed();
 try{
  const data=await client.refreshOverview();
  if(liveState!==state)return;
  if(state.lookup?.timer!=null)root.clearTimeout(state.lookup.timer);
  liveState=newLiveState();
  liveState.summary={key:'warehouse',data,status:'ready',pending:false,error:null};
 }catch(error){
  if(liveState!==state)return;
  Object.assign(request,{status:request.data?'ready':'error',pending:false,error});
 }
 changed();
}
function livePage(entry,retry=false){
 const client=liveClient;
 const cursor=entry.cursor;
 const options={sourceMode:entry.sourceMode,sourcePartition:entry.sourcePartition};
 if(entry.stateFilter!=='all')options.stateFilter=entry.stateFilter;
 if(entry!==liveState.page.key){
  const data=client.cachedPage?.(cursor,listBatchSize,options);
  if(data){
   if(liveState.page.key!==entry||liveState.page.data!==data){
    rememberPageCodes(liveState,data.rows);
    liveState.page={key:entry,status:'ready',data,pending:false,error:null};
   }
   return liveState.page;
  }
 }
 return requestState('page',entry,()=>client.page(cursor,listBatchSize,options),retry);
}
function retryList(scope){
 if(!liveClient)return;
 if(scope!=='page'&&liveState.summary.status==='error')loadSummary(true);
 if(scope!=='summary'&&liveState.page.status==='error')livePage(liveState.page.key||liveState.pages[0],true);
 changed();
}
function ensureLiveDetail(id,retry=false){
 const client=liveClient;
 const cached=client.cachedLocation?.(id);
 if(!retry&&matchesLocation(cached,id)&&cached.itemsStatus!=='unloaded'&&Array.isArray(cached.location.items)){
  return liveState.detail={key:id,status:'ready',data:cached,error:null,pending:false};
 }
 return requestState('detail',id,()=>client.detail(id),retry);
}
function matchesLocation(envelope,id,code){
 const l=envelope?.location;
 return envelope?.mappingStatus==='mapped'&&l?.id===id&&(!code||l.code===code)&&
  (l.warehouseId==null||String(l.warehouseId)===warehouseId())&&
  (envelope.source?.warehouseId==null||String(envelope.source.warehouseId)===warehouseId());
}
function ensureLocationBasics(id){
 const cached=liveClient.cachedLocation?.(id);
 if(matchesLocation(cached,id))return cached;
 if(!liveClient.locationSnapshot)return null;
 const request=requestState('basicDetail',id,()=>liveClient.locationSnapshot(id));
 return request.status==='ready'&&matchesLocation(request.data,id)?request.data:null;
}
function findLiveFloorZone(code,retry=false){
 const client=liveClient;
 const generation=client.sceneSyncStatus?.()?.rounds??0;
 return requestState('floorZone',generation+':'+code,async()=>{
  const rows=await client.lookupLocations(code);
  const reserved=new Set(Object.values(root.GHSFloorZones.zones).map(zone=>zone.locationId));
  const exact=rows.filter(row=>row.code===code&&!reserved.has(row.id));
  return exact.length===1?exact[0].id:null;
 },retry);
}
function floorStock(zone,refresh=false){
 const code=zone.code;
 if(!zone.valid||!code||!Number.isInteger(zone.palletCount)||zone.palletCount<1){
  liveState.floorZone=idle();liveState.detail=idle();
  return {state:'error',error:'地堆区绑定未通过校验。'};
 }
 let id=zone.locationId;
 if(!id){
  if(!ghsScene()||!liveClient.lookupLocations)return {state:'error',error:'该地堆区未绑定库存库位。'};
  const match=findLiveFloorZone(code,refresh);
  if(refresh)match.refreshDetail=true;
  if(match.status!=='ready'||!match.data){
   liveState.detail=idle();
   if(match.pending)return {state:'loading'};
   return {state:'error',error:match.error?errorText('地堆区编码',match.error):'当前已同步的档案中没有唯一匹配的地堆区。'};
  }
  id=match.data;
  // Fetch again only while this area is still selected after its ID has been verified.
  refresh=!!match.refreshDetail;
  match.refreshDetail=false;
 }else liveState.floorZone=idle();
 if(!/^[1-9]\d*$/.test(id))return {state:'error',error:'缺少有效的库位 ID。'};
 const request=ensureLiveDetail(id,refresh);
 if(request.status==='error')return {state:'error',error:errorText('全区库存',request.error)};
 if(request.status!=='ready')return {state:'loading'};
 const {location,source}=request.data;
 if(location?.id!==id||location.code!==code||(location.warehouseId!=null&&String(location.warehouseId)!==warehouseId()))return {state:'error',error:'接口返回的库位 ID 或编码与所选档案不一致。'};
 if(String(location.fields?.warehouse_area_id)!==zone.areaId)return {state:'error',error:'接口返回的库区与地堆区绑定不一致。'};
 return {state:'ready',locationId:id,location,source};
}
function retryFloorZone(detail){
 const binding=floorBinding(detail);
 if(!liveClient||!binding)return;
 floorStock(binding,true);changed();
}
function errorText(description,error={}){
 if(error.status===404)return '接口未找到该库位。';
 if(error.status===429)return '库存接口请求频繁，请'+(error.retryAfter?'在 '+error.retryAfter+' 秒后':'稍后')+'重试。';
 if(error.code==='source_query_deadline_exceeded'||error.status===504)return description+'查询超时（HTTP 504）。';
 if(error.status===503)return '库存服务暂不可用（HTTP 503）。';
 if(error.code==='inventory_timeout'||error.code==='timeout')return description+'请求超时。';
 return description+'读取失败。';
}
function locationDetailHeading(options,badge){
 const title=options.sceneBinding?'货架区 / 库位详情':'库位详情';
 return invHead(title,'<div class="loc-read-actions">'+badge+invAction('返回','back')+'</div>');
}
function locationDetailLoading(id,code,options={}){
 const placeholder='<i class="loc-placeholder" aria-hidden="true"></i>';
 const badge='<span class="loc-reading-badge" role="status">'+overviewGlyph('loading')+(options.loadingLabel||'正在读取库位明细')+'</span>';
 const coords=['排','列','层'].map(label=>'<div>'+placeholder+'<span>'+label+'</span></div>').join('');
 const codeLabel=code?'<strong class="loc-code">'+esc(code)+'</strong>':'<span class="loc-code-pending" aria-label="库位编码待返回">'+placeholder+'</span>';
 const identity='<section class="inv-card loc-reading-identity">'+codeLabel+
  '<p class="inv-sub">库位 ID&nbsp; '+esc(id)+'</p><h3>空间坐标</h3><div class="inv-coordinates">'+coords+'</div></section>';
 const totals=['件数','SKU 计数'].map(label=>'<div><span>'+label+'</span>'+placeholder+'</div>').join('');
 const rows=['可用库存','冻结 / 分配 / 待出','区域 ID'].map(label=>'<div class="inventory-field"><span>'+label+'</span>'+placeholder+'</div>').join('');
 return '<div class="inv-board loc-record loc-rack loc-rack-loading" data-read-state="loading">'+locationDetailHeading(options,badge)+identity+
  invCard('库位库存','<div class="inv-metrics">'+totals+'</div>','','loc-reading-totals')+
  invCard('',rows+(options.cadId?kv('场景构件',options.cadId):''),'','loc-reading-fields')+
  '<div class="loc-reading-time inventory-field"><span>库存更新时间</span>'+placeholder+'</div></div>';
}
function locationDetailFailure(id,code,reason,options={}){
 const badge='<span class="loc-read-error-badge" role="status">'+overviewGlyph('alert')+'读取失败</span>';
 const retry=options.retry?overviewAction('重新读取',options.retry,'data-id="'+esc(id)+'"','retry'):'';
 const identity=(code?'<strong class="loc-code">'+esc(code)+'</strong>':'')+(id?kv('库位 ID',id):'')+(options.cadId?kv('场景构件',options.cadId):'');
 const message='<h2>'+overviewGlyph('cloudOff')+'库位明细读取失败</h2><p>'+esc(reason)+'</p>'+retry;
 return '<div class="inv-board loc-record loc-rack" data-read-state="error">'+locationDetailHeading(options,badge)+
  (identity?invCard('',identity):'')+invCard('',message,'','loc-detail-failure')+'</div>';
}
function liveLocation(id,expectedCode,options={}){
 if(typeof id!=='string'||!/^[1-9]\d*$/.test(id)){liveState.detail=idle();return locationDetailFailure(id,expectedCode,'缺少有效的库位 ID。',options);}
 const request=ensureLiveDetail(id);
 const basic=request.status==='ready'?null:ensureLocationBasics(id);
 // Keep the established loading design until the selected record is complete.
 // Cached basics can warm the read without turning an unfinished view into a detail page.
 if(request.status==='loading')return locationDetailLoading(id,expectedCode,options);
 if(matchesLocation(basic,id,expectedCode))return renderDetail({...basic,...options,
  itemsStatus:request.status==='error'?'error':'loading',itemsError:request.status==='error'?errorText('物料明细',request.error):null});
 const failed=reason=>locationDetailFailure(id,expectedCode,reason,{...options,retry:'inventory-live-retry-detail'});
 if(request.status==='error')return failed(errorText('库位明细',request.error));
 const envelope=request.data,l=envelope?.location;
 if(!l||l.id!==id||(expectedCode&&l.code!==expectedCode))return failed('接口返回的库位 ID 或编码与所选档案不一致。');
 return renderDetail({...envelope,...options});
}
function mappedLocationId(envelope){
 if(envelope?.mappingStatus!=='mapped'||!(envelope.locationCode||envelope.location?.code))return null;
 return envelope.locationId||envelope.location?.id;
}
function acceptsSceneInventory(envelope){
 return ghsScene()?envelope?.warehouseId==null||String(envelope.warehouseId)==='108':
  warehouseId()==='66'&&String(envelope?.warehouseId)==='66';
}
function renderSelection(envelope,selection){
 if(!acceptsSceneInventory(envelope))return noBinding;
 const id=mappedLocationId(envelope),code=envelope?.locationCode||envelope?.location?.code;
 if(!liveClient&&root.GHSInventorySummary)return renderDetail({...envelope,sceneBinding:true});
 if(!id){
  liveState.detail=idle();
  const kind=selection?.kind==='rack'?'货架实例':selection?.kind==='material'?'托盘 / 物料实例':null;
  const reason=envelope?.mappingStatus==='unknown'?'库位绑定待核验':'库位编码未匹配';
  const state='<div class="loc-unmatched-status"><svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M19 10c0 5-7 11-7 11S5 15 5 10a7 7 0 1 1 14 0z"/><circle cx="12" cy="10" r="2"/></svg><div><strong>'+reason+'</strong><p role="status">库存未知</p></div></div>';
  return '<div class="inv-board loc-record loc-unmatched">'+invHead('场景库位未匹配',invAction('返回','back'))+invCard('',state,'','loc-unknown')+invCard('场景选择',(kind?kv('选择类型',kind):'')+kv('WMS 库位编码',code)+kv('关联库存','未知')+invAction('返回库位列表','nav','data-page="inventory"'),'','loc-scene-selection')+'</div>';
 }
 const options={sceneBinding:true,mappingConfidence:envelope.mappingConfidence,cadId:selection?.cadId||envelope.cadId};
 return liveClient?liveLocation(id,code,options):locationDetailLoading(id,code,options);
}
function listFailure(scope,request,showRetry){
 const isPage=scope==='page';
 const title=isPage?'库位列表读取失败':'库存汇总读取失败';
 const description=isPage?'暂时无法显示当前页的库位。':'库存数量与库位占用暂不可用。';
 const retry=showRetry?'<button class="loc-retry" data-action="inventory-list-retry" data-scope="'+scope+'">重新读取</button>':'';
 return '<div class="loc-failure" role="status" title="'+esc(errorText(isPage?'库位列表':'库存汇总',request.error))+'"><span class="loc-failure-icon">'+
  (isPage?overviewGlyph('alert'):locationGlyph('database'))+'</span><div><strong>'+title+'</strong><p>'+description+'</p></div>'+retry+'</div>';
}
const listPlaceholder='<i class="loc-skeleton" aria-hidden="true"></i>';
function liveSummaryMarkup(request,showRetry){
 if(request.status==='error')return listFailure('summary',request,showRetry);
 if(request.status!=='ready'){
  const metric=label=>'<div class="loc-loading-metric"><span>'+label+'</span>'+listPlaceholder+'</div>';
  return '<div class="loc-loading-summary" role="status" aria-busy="true" aria-label="正在读取整仓库存"><div class="loc-loading-metrics">'+
   metric('库存总量（件）')+metric('可用数量（件）')+'</div><div class="loc-loading-distribution"><strong>库位占用</strong>'+
   listPlaceholder+'<div>'+listPlaceholder+listPlaceholder+'</div></div></div>';
 }
 const {summary:s}=request.data;
 const parts=locationParts(s),occupied=percentage(s.occupiedCount,s.locationCount);
 const segments=parts.filter(p=>p.value>0).map(p=>'<i style="flex:'+p.value+';background:'+p.color+'"></i>').join('');
 const legend=parts.filter((p,i)=>i<2||p.value>0).map((p,i)=>'<span><i style="background:'+p.color+'"></i>'+['有货库位','空货位','待核验'][i]+' '+num(p.value)+'</span>').join('');
 return '<div class="inv-metrics">'+locationMetric('库存总量（件）',s.quantity,'box')+locationMetric('可用数量（件）',s.availableQuantity,'layers')+'</div><div class="inv-stock-distribution"><strong>库位占用</strong><b>'+occupied+'</b><div class="inv-distribution-bar" aria-hidden="true">'+segments+'</div><div class="inv-distribution-key">'+legend+'</div></div><p class="loc-count">整仓库位 '+num(s.locationCount)+' 个</p><p class="inv-sub loc-read">读取于 '+esc(beijing(request.data.source?.readAt))+'</p>';
}
function locationButton(row,subtitle){
 return '<button class="list-row inventory-result" data-action="inventory-location" data-id="'+esc(row.id)+'" data-code="'+esc(row.code)+'"><span class="row-title"><strong>'+esc(row.code||row.id)+'</strong>'+(subtitle?'':badge(row.state))+'</span><span class="row-foot"><span>'+esc(subtitle||num(row.quantity)+' 件 · '+num(row.skuCount)+' 个 SKU')+'</span><span class="link">查看详情 →</span></span></button>';
}
function* liveIdentities(){
 for(const [id,code] of liveState.codes)yield {id,code};
 if(!ghsScene())return;
 const floor=root.GHSFloorZones;
 if(floor?.schemaVersion===1){
  for(const [code,zone] of Object.entries(floor.zones||{})){
   if(typeof zone.locationId==='string'&&/^[1-9]\d*$/.test(zone.locationId)&&!liveState.codes.has(zone.locationId))
    yield {id:zone.locationId,code};
  }
 }
}
function scheduleLookup(query){
 const prior=liveState.lookup;
 // A committed snapshot replaces the native directory used for code lookups.
 const progress=liveClient.sceneSyncStatus?.();
 const generation=progress?.rounds??0;
 if(prior?.query===query && prior.generation===generation)return;
 if(prior?.timer!=null)root.clearTimeout(prior.timer);
 liveState.lookup=null;
 if(!query||/^\d+$/.test(query)||query.length>128||!liveClient.lookupLocations)return;
 const current={query,generation,rows:prior?.query===query?prior.rows:[],error:false,timer:null};
 liveState.lookup=current;
 current.timer=root.setTimeout(async()=>{
  current.timer=null;
  try{
   const rows=await liveClient.lookupLocations(query);
   if(liveState.lookup!==current)return;
   if(JSON.stringify(rows)===JSON.stringify(current.rows))return;
   current.rows=rows;changed();
  }catch{
   if(liveState.lookup===current){current.rows=[];current.error=true;changed();}
  }
 },180);
}
function liveCandidates(query,rows){
 if(!query)return '';
 const numeric=/^[1-9]\d{0,18}$/.test(query);
 if(numeric)return rows.some(row=>row.id===query)?'':locationButton({id:query},'按 ID 查询库存');
 const ids=new Set(rows.map(r=>r.id)),candidates=[];
 const native=liveState.lookup?.rows||[];
 for(const row of [...native,...liveIdentities()]){
  if(candidates.length===10)break;
  if(!ids.has(row.id)&&row.code.toLowerCase().includes(query)){candidates.push(row);ids.add(row.id);}
 }
 const exact=candidates.filter(r=>r.code.toLowerCase()===query);
 const partial=candidates.filter(r=>r.code.toLowerCase()!==query);
 const nativeIds=new Set(native.map(row=>row.id));
 const matches=(title,items)=>items.length?'<div class="loc-matches"><h3>'+esc(title)+'</h3>'+items.map(row=>'<button class="loc-candidate" data-action="inventory-location" data-id="'+esc(row.id)+'" data-code="'+esc(row.code)+'"><strong>'+esc(row.code)+'</strong><span class="loc-query">查询库存</span><small>'+(nativeIds.has(row.id)?'场景库位目录':'库位目录')+'　/　ID '+esc(row.id)+'</small></button>').join('')+'</div>':'';
 return (liveState.lookup?.error?'<p role="status">场景库位目录暂不可用。</p>':'')+matches('精确匹配',exact)+matches('其他匹配库位 · 最多 10 项',partial);
}
function indexListBatch(entry,data){
 const pages=liveState.pages,count=Math.max(1,Math.ceil(data.rows.length/visibleRows));
 const last=entry.first+count-1,prior=pages[last],next=data.nextCursor,source=data.source;
 for(let page=entry.first;page<=last;page++)pages[page-1]=entry;
 if(!next)pages.length=last;
 else if(prior?.first!==last+1||prior.cursor!==next||
   prior.sourceMode!==source?.sourceMode||prior.sourcePartition!==source?.sourcePartition){
  pages.length=last;
  pages.push({first:last+1,cursor:next,stateFilter:entry.stateFilter,sourceMode:source?.sourceMode,sourcePartition:source?.sourcePartition});
 }
 return last;
}
function loadListView(filters){
 const state=Object.hasOwn(labels,filters.state)?filters.state:'all';
 if(liveState.listState!==state){
  liveState.listState=state;
  liveState.page=idle();
  liveState.pages=[{first:1,cursor:'0',stateFilter:state}];
  filters.page=1;
 }
 const pages=liveState.pages;
 let page=Math.min(pages.length,Math.max(1,Math.floor(Number(filters.page))||1));
 const entry=pages[page-1],request=livePage(entry),summary=loadSummary();
 if(request.status==='ready')page=Math.min(page,indexListBatch(entry,request.data));
 filters.page=page;
 const query=String(filters.query||'').trim().toLowerCase();
 scheduleLookup(query);
 return {pages,page,entry,request,summary,query,state};
}
function preloadView(page,detail,filters){
 if(!liveClient)return;
 if(!detail){
  if(page==='overview')loadSummary();
  else if(page==='inventory')loadListView(filters);
  return;
 }
 const floor=floorBinding(detail);
 if(floor){
  floorStock(floor);
  return;
 }
 if(detail.kind!=='inventory-location'&&!(acceptsSceneInventory(detail.inventory)&&['rack','material'].includes(detail.kind)))return;
 const id=detail.kind==='inventory-location'?detail.id:mappedLocationId(detail.inventory);
 if(typeof id==='string'&&/^[1-9]\d*$/.test(id)){
  const request=ensureLiveDetail(id);
  if(request.status!=='ready')ensureLocationBasics(id);
 }else{liveState.detail=idle();liveState.basicDetail=idle();}
}
function renderLiveList(filters={}){
 const {pages,page,entry,request,summary,query,state}=loadListView(filters);
 const waiting=request.status==='loading'||summary.status==='loading';
 const failed=request.status==='error'&&summary.status==='error';
 const action=waiting?'<span class="inv-request-badge" role="status">'+overviewGlyph('loading')+'正在读取</span>':
  failed?overviewAction('重新读取','inventory-list-retry','','retry'):'';
 let html='<div class="inv-board loc-list" data-read-state="'+(waiting?'loading':failed?'error':'ready')+'">'+invHead('库存与货位',action);
 const offset=(page-entry.first)*visibleRows;
 const rows=request.data?.rows.slice(offset,offset+visibleRows)||[];
 const clearQuery=filters.query?'<button type="button" class="loc-clear-query" data-action="inventory-clear-query" aria-label="清空库位搜索">'+locationGlyph('clear')+'</button>':'';
 html+=invCard('查询库位','<div class="search inventory-search">'+locationGlyph('search')+'<input type="search" aria-label="搜索库位编码或 ID" data-search="inventory" value="'+esc(filters.query)+'" placeholder="搜索库位编码或 ID" autocomplete="off">'+clearQuery+'</div>'+(query?liveCandidates(query,rows):''),'','loc-search-card');
 html+='<section class="inv-card loc-page" data-read-state="'+request.status+'"><h2>库位列表</h2>';
 html+='<div class="inventory-filters" aria-label="整仓库存状态">'+[['all','全部'],['occupied','有货'],['empty','空货位'],['unknown','待核验']].map(([v,t])=>'<button class="btn '+(state===v?'primary':'')+'" data-action="inventory-state" data-value="'+v+'">'+t+'</button>').join('')+'</div>';
 if(request.status==='ready'){
  const matches=rows.filter(row=>!query||row.id===query||String(row.code||'').toLowerCase().includes(query));
  html+='<p class="loc-count">本页 '+num(rows.length)+' 个库位</p>';
  const emptyText=query?'本页没有符合搜索条件的库位。':'整仓没有符合所选状态的库位。';
  html+='<div class="row-list">'+(matches.length?matches.map(r=>locationButton(r)).join(''):'<p>'+emptyText+'</p>')+'</div>';
 }else if(request.status==='error'){
  html+=listFailure('page',request,!failed);
 }else{
  const row='<div>'+listPlaceholder+listPlaceholder+'</div>';
  html+='<div class="loc-loading-rows" role="status" aria-busy="true" aria-label="正在读取库位列表">'+row+row+row+'</div>';
 }
 html+='<div class="inventory-pager"><button class="btn" data-action="page" data-scope="inventory" data-value="'+(page-1)+'"'+(page===1?' disabled':'')+'>上一页</button><span>第 '+page+' 页</span><button class="btn" data-action="page" data-scope="inventory" data-value="'+(page+1)+'"'+(request.status!=='ready'||page>=pages.length?' disabled':'')+'>下一页</button></div>';
 return html+'</section><section class="inv-hero loc-summary" data-read-state="'+summary.status+'"><h2>整仓库存</h2>'+liveSummaryMarkup(summary,!failed)+'</section></div>';
}
const api={renderOverview,renderWarehouseInfo,filterPage,renderDetail,renderList,renderLocation,renderFloorZone,isFloorSelection,loadIndex,loadLocation,receive,hasLocation,subscribe:fn=>listeners.add(fn),revision:()=>revision,
 setLiveClient,preloadView,loadSummary,refreshSummary,summaryState:()=>liveState.summary,retryList,renderSelection,retryFloorZone,errorText};
if(typeof module!=='undefined'&&module.exports)module.exports=api;
else{root.TwinInventory=api;root.GHSInventoryPayload=receive;}
})(typeof window!=='undefined'?window:globalThis);

(function(){
'use strict';
const M=window.TwinModel,B=window.TwinBusinessData?.snapshot,S=M.createState(),Dropdown=window.TwinDropdown;
S.filters.devices.view='ledger';
S.filters.inventoryDemo={query:'',bin:12,state:'all'};
const Inventory=window.TwinInventory,InventorySummary=window.GHSInventorySummary;
Object.assign(S.filters.inventory,{state:'all',page:1});
const liveWarehouse=!B||/(?:^|[?&])liveInventory=1(?:&|$)/.test(window.location?.search||'');
const D=liveWarehouse?null:M.demo;
if(liveWarehouse)S.filters.devices.view='scene';
const ghsScene=(window.GHSLiveInventory?.warehouseId ?? '108')==='108';
let traceSource=ghsScene?'local':'api';
let actionPanelWide=false;
function setActionPanelWide(wide){
 const visible=!!wide && S.page==='trace' && !S.detail && traceSource==='api';
 if(actionPanelWide===visible)return;
 actionPanelWide=visible;
 command({action:'traceActionPanel',wide:visible},true);
}
const business=window.GHSWarehouseBusiness?.create({client:window.GHSLiveInventory,setActionPanelWide,onChange:()=>{
 if(S.page==='orders'||(S.page==='trace'&&traceSource==='api'))render();
}});
let liveConnected=false;
function usesInventoryData(){
 return Inventory&&(S.page==='inventory'||S.detail?.kind==='inventory-location'||Inventory.isFloorSelection(S.detail)||
  (liveWarehouse&&(S.page==='overview'||S.detail?.inventory)));
}
if(Inventory)Inventory.subscribe(()=>{if(usesInventoryData())render();});
let snapshot=null,selectionKey='',toastTimer,renderToken=0,previousFocus=null;
let prepared=M.prepareSnapshot(liveWarehouse?{equipment:[],facilities:[]}:null),panelVisible=true,snapshotDirty=false,hiddenRestore=false,pendingFocusRefresh=false;
let diagnosticsEnabled=!/(?:^|[?&])diagnostics=(?:0|false)(?:&|$)/i.test(window.location&&window.location.search||'');
const performanceCounts={receivedSnapshots:0,normalizedSnapshots:0,htmlBuilds:0,domWrites:0,skippedRenders:0,hiddenSnapshots:0};
const main=document.getElementById('main'),page=document.getElementById('page'),nav=document.getElementById('navigation');
let pendingNativeNavigation=null;
const replay=window.TwinReplay.install({send:p=>command(p,true),onChange:()=>{if(S.page==='trace')render();},onEnter:()=>{traceSource='local';navigate('trace');},onCancelled:()=>{pendingNativeNavigation=null;}});
const colors={running:'#6e91ee',idle:'#bcc6d4',warning:'#d1843c',fault:'#c85852',offline:'#94a3b8',unknown:'#d0d7e2',charging:'#356bfa',completed:'#356bfa',executing:'#8daafc',waiting:'#d1843c',exception:'#c85852'};
const names={overview:'总览',inventory:'库存',orders:'订单',devices:'设备',alerts:'告警',trace:'追溯',scene:'场景'};
const paths={overview:'M3 3h6v6H3z M15 3h6v6h-6z M3 15h6v6H3z M15 15h6v6h-6z',inventory:'m12 3 8 4.5v9L12 21l-8-4.5v-9L12 3z M4 7.5l8 4.5 8-4.5 M12 12v9 M8 5.2l8 4.5',orders:'M8 5H5v16h14V5h-3 M8 3h8v4H8z M8 11h8 M8 15h8 M8 18h5',devices:'m12 2 5 3v6l-5 3-5-3V5l5-3z M3 13l5-3 5 3v6l-5 3-5-3v-6z M13 13l5-3 5 3v6l-5 3-5-3 M12 2v6 M7 5l5 3 5-3 M8 16v6 M3 13l5 3 5-3 M18 16v6 M13 13l5 3 5-3',alerts:'m12 3 10 18H2L12 3z M12 9v5 M12 17v.1',trace:'M3 11a9 9 0 1 1 2 7 M3 4v7h7 M12 7v6l4 2',scene:'M4 5h7 M15 5h5 M4 12h3 M11 12h9 M4 19h11 M19 19h1 M11 3v4 M7 10v4 M15 17v4',search:'m20 20-5-5 M17 10a7 7 0 1 1-14 0 7 7 0 0 1 14 0',close:'M5 5l14 14 M19 5 5 19',back:'m14 5-7 7 7 7',focus:'M9 3H3v6 M15 3h6v6 M3 15v6h6 M21 15v6h-6 M12 8a4 4 0 1 1 0 8 4 4 0 0 1 0-8',collapse:'M4 4h16v16H4z M9 4v16 M13 8l4 4-4 4',check:'m5 12 4 4L19 6'};
const icon=n=>'<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="'+(paths[n]||paths.devices)+'"/></svg>';
const esc=v=>String(v==null?'':v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const fmt=v=>Number(v).toLocaleString('en-US');
const pct=(a,b)=>b?(100*a/b).toFixed(1):'0.0';
const attr=(k,v)=>' data-'+k+'="'+esc(v)+'"';
const link=(label,action,attrs='')=>'<button class="link" data-action="'+action+'" '+attrs+'>'+label+'</button>';
function button(label,action,attrs='',primary=false,ic=''){return '<button class="btn '+(primary?'primary':'')+'" data-action="'+action+'" '+attrs+'>'+(ic?icon(ic):'')+label+'</button>';}
function source(scene=false){
 if(!scene||scene==='verified')return '';
 return '<span class="source'+(scene===true?' scene':'')+'">'+(scene==='unconnected'?'遥测未接入':'场景数据')+'</span>';
}
function header(title,subtitle,scene=false,detail=false){return (detail?'<button class="back" data-action="back">'+icon('back')+'返回'+esc(names[S.page]||'列表')+'</button>':'')+'<header class="page-head"><div class="title-row"><h1>'+title+'</h1><span class="header-meta">'+source(scene)+'</span></div>'+(subtitle?'<p>'+subtitle+'</p>':'')+'</header>';}
function sectionTitle(title){return '<div class="section-title"><h2>'+title+'</h2></div>';}
function section(title,body,action=''){return '<section class="section"><div class="section-head">'+sectionTitle(title)+action+'</div>'+body+'</section>';}
function kv(label,value){return '<div class="kv"><dt>'+label+'</dt><dd>'+esc(value==null?'—':value)+'</dd></div>';}
function status(s){return '<span class="status '+esc(s)+'">'+esc(M.stateNames[s]||s)+'</span>';}
function chartData(spec){return ' data-motion-chart="'+esc(JSON.stringify(spec))+'"';}
function ring(parts,center,label){let offset=0;const sum=parts.reduce((s,p)=>s+p.value,0)||1;const arcs=parts.map(p=>{const n=p.value/sum*100;const a='<circle cx="75" cy="75" r="64" fill="none" stroke="'+p.color+'" stroke-width="9" pathLength="100" stroke-dasharray="'+n+' '+(100-n)+'" stroke-dashoffset="'+(-offset)+'"/>';offset+=n;return a}).join('');return '<div class="ring"'+chartData({type:'ring',parts:parts.map((p,index)=>Object.assign({},p,{label:p.label||(label==='占用率'?['已占用','可用','空位锁定'][index]:center==='—'?'暂无数据':index===0?label:'剩余'),value:center==='—'?null:p.value})),unit:center==='—'?'':label==='占用率'?'托位':label.includes(' / 个')||(label==='库位总数'||label==='有货库位占比')?'个':'%'})+' role="img" aria-label="'+esc(label+' '+center)+'"><svg viewBox="0 0 150 150">'+arcs+'</svg><div class="ring-center"><strong class="num">'+center+'</strong><small>'+label+'</small></div></div>';}
function stack(parts,total){return '<div class="stacked"'+chartData({type:'stack',parts,total})+' role="img" aria-label="'+esc(parts.map(p=>p.label+' '+p.value).join('，'))+'">'+parts.map(p=>'<span title="'+esc(p.label+' '+p.value)+'" style="width:'+(total?p.value/total*100:0)+'%;background:'+p.color+'"></span>').join('')+'</div>';}
function legend(parts,inline=false){return '<div class="'+(inline?'legend-inline':'legend')+'">'+parts.map(p=>inline?'<span><i class="swatch" style="background:'+p.color+'"></i>'+p.label+'</span>':'<div class="legend-item"><i class="dot" style="background:'+p.color+'"></i><span>'+p.label+'</span><strong class="num">'+p.value+'</strong></div>').join('')+'</div>';}
function stateBars(rows,facility=false){const counts=M.countStates(rows),keys=facility?['charging','idle','offline']:['running','idle','warning','fault','offline'];if(counts.unknown)keys.push('unknown');const max=Math.max(1,...keys.map(k=>counts[k]||0));return '<div class="state-chart"'+chartData({type:'bars',parts:keys.map(k=>({label:M.stateNames[k],value:counts[k]||0,color:colors[k]}))})+'>'+keys.map(k=>'<div class="bar-row"><span>'+M.stateNames[k]+'</span><div class="bar-track"><div class="bar-fill" style="width:'+((counts[k]||0)/max*100)+'%;background:'+colors[k]+'"></div></div><span class="num">'+(counts[k]||0)+'</span></div>').join('')+'</div>';}
function facilityChart(rows){const counts=M.countStates(rows),parts=['charging','idle','offline','unknown'].filter(k=>counts[k]).map(k=>({label:M.stateNames[k],value:counts[k],color:colors[k]}));return '<div class="chart-split">'+ring(parts.length?parts:[{label:'暂无充电设施',value:0,color:'#e5eaf2'}],String(rows.length),'充电设施 / 个')+legend(parts)+'</div>';}
function search(key,value,placeholder){return '<label class="search" style="display:block">'+icon('search')+'<input type="search" data-search="'+key+'" value="'+esc(value)+'" placeholder="'+placeholder+'" aria-label="'+placeholder+'" autocomplete="off"></label>';}
function select(key,value,items){return Dropdown.render(key,value,items);}
function tabs(key,value,items){return '<div class="tabs" role="tablist">'+items.map(([v,t])=>'<button role="tab" aria-selected="'+(v===value)+'" class="'+(v===value?'active':'')+'" data-action="tab" data-key="'+key+'" data-value="'+v+'">'+t+'</button>').join('')+'</div>';}
function empty(title,copy,reset=''){return '<div class="empty"><strong>'+title+'</strong>'+copy+(reset?'<br>'+link('清除筛选','reset',attr('scope',reset)):'')+'</div>';}
function pager(p,scope,unit){return '<div class="pager"><span class="num">'+p.start+'–'+p.end+' / '+p.total+' '+unit+'</span><div class="pager-controls"><button aria-label="上一页" data-action="page" data-scope="'+scope+'" data-value="'+(p.page-1)+'" '+(p.page===1?'disabled':'')+'>‹</button><span>'+p.page+' / '+p.pages+'</span><button aria-label="下一页" data-action="page" data-scope="'+scope+'" data-value="'+(p.page+1)+'" '+(p.page===p.pages?'disabled':'')+'>›</button></div></div>';}
function equipment(){return S.filters.devices.facility?prepared.facilities:prepared.equipment;}
function findDevice(id){return prepared.byId.get(id);}
function photo(type){return 'assets/'+(M.typeNames[type]?type:'truck')+'.png';}
function equipRow(e){return '<button class="list-row media-row" data-action="device" data-id="'+esc(e.id)+'"><img class="thumb" src="'+photo(e.type)+'" alt="'+M.typeNames[e.type]+'模型"><span><span class="row-title"><span>'+esc(e.id)+'</span><span class="link">详情 →</span></span><span class="row-sub" style="display:block">'+M.typeNames[e.type]+' · '+esc(e.location)+'</span>'+(e.demo?'':'<span class="row-sub small muted">'+(e.available===false?'遥测未接入':'台账未关联')+'</span>')+'<span class="row-sub '+(e.status==='fault'?'red':e.status==='warning'?'amber':e.status==='running'||e.status==='charging'?'blue':'')+'" style="display:block">'+M.stateNames[e.status]+' · '+esc(e.value||e.taskId||'—')+'</span></span></button>';}
function orderParts(direction){return ['completed','executing','waiting','exception'].map(k=>({label:M.stateNames[k],value:D.orders[direction][k],color:colors[k]}));}
function unverifiedSection(title,body,action='',key='design'){return '<section class="section unverified-section" data-unverified="'+esc(key)+'"><div class="section-head">'+sectionTitle(title)+'</div>'+body+(action?'<div class="unverified-action">'+action+'</div>':'')+'</section>';}
function unverifiedCapacity(){const c=D.capacity;return unverifiedSection('库容占用','<div class="chart-split">'+ring([{value:c.occupied,color:'#356bfa'},{value:c.available,color:'#dce6ff'},{value:c.lockedEmpty,color:'#aebccc'}],pct(c.occupied,c.total)+'%','占用率')+legend([{label:'已占用',value:fmt(c.occupied),color:'#356bfa'},{label:'可用',value:fmt(c.available),color:'#dce6ff'},{label:'空位锁定',value:fmt(c.lockedEmpty),color:'#aebccc'}])+'</div>',link('查看库存 →','nav',attr('page','inventory')),'capacity');}
function metricCard(label,value,note='',action=''){return '<'+(action?'button':'div')+' class="kpi verified-kpi"'+(action?' data-action="nav" data-page="'+action+'"':'')+'><span>'+label+'</span><strong class="num">'+(value==null?'—':fmt(value))+'</strong>'+(note?'<small>'+note+'</small>':'')+'</'+(action?'button':'div')+'>';}
function ledgerSummary(){const f=B.forklifts;return '<div class="stats-four ledger-summary"><div><strong class="num">'+fmt(f.total)+'</strong><span>台账总数</span></div><div><strong class="num blue">'+fmt(f.normal)+'</strong><span>正常</span></div><div><strong class="num disabled-value">'+fmt(f.disabled)+'</strong><span>禁用</span></div><div><strong class="num '+(f.repair?'amber':'')+'">'+fmt(f.repair)+'</strong><span>维修中</span></div></div>';}
const checkNames={warehouse:'仓库档案',warehouses:'仓库目录',integrity:'库存完整性',healthLive:'服务状态',healthReady:'数据源状态'};
let currentCheck='',checkResult=null,checkSerial=0,checkRevision=0,previousCheck=null;
function leaveWarehouseCheck(){
 ++checkSerial;
 currentCheck=previousCheck?.key||'';
 checkResult=previousCheck?.result||null;
 previousCheck=null;
 ++checkRevision;render(true);
}
async function queryWarehouse(key){
 if(!Object.hasOwn(checkNames,key))return;
 if(currentCheck!==key)previousCheck=currentCheck==='warehouses'&&key==='warehouse'?{key:currentCheck,result:checkResult}:null;
 ++checkSerial;
 const health=key==='healthLive'||key==='healthReady';
 currentCheck=key;checkResult=health?{parts:{}}:null;render();
 if(health)await Promise.all([readWarehouseCheck('healthLive'),readWarehouseCheck('healthReady')]);
 else await readWarehouseCheck(key);
}
async function readWarehouseCheck(op){
 const seq=checkSerial;
 let result;
 try{const data=await window.GHSLiveInventory.business(op,{}, {refresh:true});result={data,readAt:new Date().toISOString()};}
 catch(error){result={error:(error.status?'HTTP '+error.status+' · ':'')+(error.code||error.message||'读取失败')};}
 if(seq!==checkSerial)return;
 if(checkResult?.parts)checkResult.parts[op]=result;else checkResult=result;
 ++checkRevision;render();
}
function retryWarehouseCheck(op){
 if(!currentCheck)return;
 if(checkResult?.parts){
  if(!['healthLive','healthReady'].includes(op)||!checkResult.parts[op]?.error)return;
  delete checkResult.parts[op];
 }else{
  if(!checkResult?.error)return;
  op=currentCheck;checkResult=null;
 }
 ++checkRevision;render();readWarehouseCheck(op);
}
function liveOverview(){
 const state=Inventory?.summaryState();
 if(liveConnected&&state?.status==='idle')Promise.resolve().then(()=>{
  if(panelVisible&&!S.detail&&S.page==='overview'&&Inventory.summaryState().status==='idle')Inventory.refreshSummary();
 });
 if(currentCheck)return Inventory.renderWarehouseInfo(currentCheck,checkResult,state?.data?.source);
 return Inventory.renderOverview(state,{ring,legend});
}
function overview(){if(liveWarehouse)return liveOverview();const latest=InventorySummary&&InventorySummary.summary,i=latest?{onHand:latest.quantity,available:latest.availableQuantity,occupied:latest.occupiedCount,skus:latest.skuCount}:B.inventory;return header('仓库运营总览','','verified')+'<div class="notice-row overview-alerts" data-unverified="overview-alerts"><span class="alert-count">'+icon('alerts')+'告警 '+M.alerts.filter(a=>!a.recovered).length+' 项</span>'+link('查看 →','nav',attr('page','alerts'))+'</div><div class="kpis verified-kpis">'+metricCard(latest?'库存总量 / 件':'现存数量',i.onHand,'','inventory')+metricCard(latest?'可用数量 / 件':'可用数量',i.available,'','inventory')+metricCard(latest?'有货库位':'货主数',latest?i.occupied:i.owners,'','inventory')+metricCard('SKU 编码数',i.skus,'','inventory')+'</div>'+section('叉车台账',ledgerSummary(),link('查看台账 →','nav',attr('page','devices')))+unverifiedCapacity()+unverifiedSection('订单进度',['inbound','outbound'].map(d=>'<div class="progress-label"><span>'+(d==='inbound'?'入库':'出库')+'</span><span>'+D.orders[d].completed+' / '+D.orders[d].total+' 已完成</span></div>'+stack(orderParts(d),D.orders[d].total)).join('')+legend(orderParts('inbound'),true),link('查看订单 →','nav',attr('page','orders')),'orders-progress');}
function inventory(){if(liveWarehouse&&!liveConnected)return '<p role="status">正在连接库存接口…</p>';if(Inventory)return Inventory.renderList(S.filters.inventory);const f=S.filters.inventory,i=B.inventory,q=f.query.trim().toLowerCase(),samples=i.samples.filter(r=>!q||String(r.id).toLowerCase().includes(q));return '<div data-verified="inventory">'+header('库存与货位','','verified')+'<div class="kpis verified-kpis">'+metricCard('现存数量',i.onHand)+metricCard('可用数量',i.available)+'</div>'+section('数量构成','<dl class="metric-lines">'+[['冻结',i.frozen],['已分配',i.allocated],['待移出',i.pendingMove]].map(([label,value])=>kv(label,fmt(value))).join('')+'</dl>'+'<div class="inventory-facts">'+[['货主',i.owners],['SKU 编码',i.skus],['库存明细记录',i.records]].map(([label,value])=>'<div><strong class="num">'+fmt(value)+'</strong><span>'+label+'</span></div>').join('')+'</div>')+'</div>'+inventoryDemo()+'<div data-verified="inventory">'+section('区域目录 · '+i.regions.length+' 个','<div class="region-directory">'+i.regions.map(r=>'<div><span class="num">'+esc(r.code)+'</span><span>'+esc(r.name||'类型待确认')+'</span></div>').join('')+'</div>')+section('库存样例 · '+i.samples.length+' 条',search('inventory',f.query,'搜索明细 ID')+(samples.length?'<table class="evidence-table"><thead><tr><th scope="col">明细 ID</th><th scope="col">现存</th><th scope="col">可用</th></tr></thead><tbody>'+samples.map(r=>'<tr data-inventory-sample="'+esc(r.id)+'"><th scope="row" class="num">'+esc(r.id)+'</th><td class="num '+(r.onHand<0?'amber':'')+'">'+fmt(r.onHand)+'</td><td class="num '+(r.available<0?'amber':'')+'">'+fmt(r.available)+'</td></tr>').join('')+'</tbody></table>':empty('没有匹配的样例','换一个明细 ID 继续查找。','inventory')))+'</div>';}
function inventoryDemo(){const f=S.filters.inventoryDemo,c=D.capacity,bins=M.rackBins(),binCounts=M.countStates(bins),chosen=bins.find(b=>b.id===f.bin),match=!f.query||['SKU2038','B20261018','电机安装支架','A-03','A-03-12'].some(x=>x.toLowerCase().includes(f.query.toLowerCase()));let detail='';if(chosen){if(chosen.status==='available')detail='<h3>'+chosen.label+' · 空货位</h3><p class="small">可用托位 1 · 当前没有库存物料</p>';else if(chosen.status==='locked')detail='<h3>'+chosen.label+' · 空位锁定</h3><p class="small">维护锁定 · 不计入可用库容</p>';else if(chosen.sku)detail='<h3>A-03-12 · 电机安装支架</h3><p class="small">SKU2038 · 批次 B20261018</p><div class="flex-between"><strong class="num">480 件</strong>'+link('查看物料 →','material')+'</div>';else detail='<h3>'+chosen.label+' · 已占用</h3><p class="small">该货位未配置物料明细</p>';}
return '<div class="unverified-design" data-unverified="inventory-design">'+unverifiedSection('库容与区域','<div class="big-stat"><strong class="num">'+fmt(c.occupied)+'</strong><span>/ '+fmt(c.total)+' 托位已用</span></div>'+stack([{label:'占用',value:c.occupied,color:'#356bfa'},{label:'可用',value:c.available,color:'#dce6ff'},{label:'锁定',value:c.lockedEmpty,color:'#aebccc'}],c.total)+'<div class="progress-label"><span class="blue">占用 '+pct(c.occupied,c.total)+'%</span><span>可用 '+fmt(c.available)+'</span><span>锁定 '+fmt(c.lockedEmpty)+'</span></div>'+c.regions.map(r=>'<div class="region"><div class="progress-label"><span>'+r.name+'</span><span>'+r.occupied+' / '+r.total+'</span></div>'+stack([{label:'占用',value:r.occupied,color:'#7b9af1'},{label:'可用',value:r.available,color:'#dce6ff'},{label:'锁定',value:r.lockedEmpty,color:'#aebccc'}],r.total)+'</div>').join(''))+unverifiedSection('货架 A-03 · 48 个托位',search('inventoryDemo',f.query,'搜索物料 / 批次 / 货位')+'<div class="filters">'+select('inventoryDemo.state',f.state,[['all','全部货位'],['occupied','占用'],['available','可用'],['locked','锁定']])+'<span class="badge">原设计分布</span></div>'+(match?'<div class="bin-grid">'+bins.map(b=>'<button title="'+b.label+'" aria-label="'+b.label+' '+({occupied:'占用',available:'可用',locked:'锁定'}[b.status])+'" class="bin '+b.status+(f.bin===b.id?' selected':'')+(f.state!=='all'&&f.state!==b.status?' filtered':'')+'" '+(f.state!=='all'&&f.state!==b.status?'disabled ':'')+'data-action="demo-bin" data-id="'+b.id+'">'+String(b.id).padStart(2,'0')+'</button>').join('')+'</div>'+legend([{label:'占用 '+binCounts.occupied,color:'#dce6ff'},{label:'可用 '+binCounts.available,color:'#fff'},{label:'锁定 '+binCounts.locked,color:'#f6e9d4'}],true)+'<div class="selection-card">'+detail+'</div>':empty('未找到匹配物料','检查 SKU、批次或货位编号。','inventoryDemo'))+'<p class="caption">示例物料可用 360 件 · 已分配 120 件</p>')+'</div>';}
function trend(){const pts=M.trendPoints(),x=p=>30+p.x*282,y=v=>122-v/150*110;let out='<svg class="trend" viewBox="0 0 330 154" role="img" aria-label="累计完成订单趋势：入库96单，出库118单">';[0,75,150].forEach(v=>{out+='<line x1="30" y1="'+y(v)+'" x2="312" y2="'+y(v)+'" stroke="#e5eaf2"/><text x="23" y="'+(y(v)+4)+'" text-anchor="end">'+v+'</text>';});['inbound','outbound'].forEach((key,i)=>out+='<polyline points="'+pts.map(p=>x(p)+','+y(p[key])).join(' ')+'" fill="none" stroke="'+(i?'#356bfa':'#879bb8')+'" stroke-width="2"/>');pts.slice(0,5).forEach((p,i)=>out+='<text x="'+x(p)+'" y="145" text-anchor="'+(i===0?'start':i===4?'end':'middle')+'">'+p.time.slice(0,5)+'</text>');return '<div class="motion-trend"'+chartData({type:'trend',points:pts,unit:'单'})+'>'+out+'</svg></div>';}
function orders(){if(liveWarehouse)return business?.render('orders')||header('订单查询','业务接口未连接');const f=S.filters.orders,rows=M.filterOrders(M.makeOrders(f.direction),f.query,f.status),p=M.paginate(rows,f.page,5),summary=D.orders[f.direction];f.page=p.page;return header('今日出入库订单','2026-10-20 · 00:00–14:20 / 共 284 单')+tabs('orders.direction',f.direction,[['inbound','入库 128'],['outbound','出库 156']])+'<div class="stats-four">'+['completed','executing','waiting','exception'].map(k=>'<div><strong class="num '+(k==='executing'?'blue':k==='exception'?'red':k==='waiting'?'amber':'')+'">'+summary[k]+'</strong><span>'+M.stateNames[k]+'</span></div>').join('')+'</div>'+stack(orderParts(f.direction),summary.total)+legend(orderParts(f.direction),true)+'<div class="section" style="padding-top:24px"><div class="section-head"><h2>累计完成 / 单</h2></div>'+legend([{label:'入库',color:'#879bb8'},{label:'出库',color:'#356bfa'}],true)+trend()+'</div>'+search('orders',f.query,'搜索订单号 / 物料')+'<div class="filters">'+select('orders.status',f.status,[['all','全部状态'],...['completed','executing','waiting','exception'].map(k=>[k,M.stateNames[k]])])+'<span class="filter-tag">今日</span>'+link('只看异常','filter-exception')+'</div><div class="row-list">'+(p.rows.length?p.rows.map(o=>'<button class="list-row '+(o.id===D.material.outbound?'selected':'')+'" data-action="order" data-id="'+o.id+'"><span class="row-title"><span>'+o.id+'</span><span class="link">详情 →</span></span><span class="row-sub" style="display:block">'+o.sku+' · '+o.name+'</span><span class="row-foot"><span>'+o.completed+' / '+o.quantity+' 件</span><span class="'+(o.status==='exception'?'red':o.status==='executing'?'blue':o.status==='waiting'?'amber':'')+'">'+o.step+'</span></span></button>').join(''):empty('没有符合条件的订单','换一个订单号或状态继续查找。','orders'))+'</div>'+pager(p,'orders','单');}
function devices(){if(liveWarehouse)return liveDeviceDirectory();const f=S.filters.devices,scene=f.view==='scene',title=header('设备监控','',scene?'unconnected':'verified')+tabs('devices.view',scene?'scene':'ledger',[['ledger','叉车台账'],['scene','场景模型']]);return title+(scene?sceneDevices():forkliftLedger());}
function forkliftLedger(){const f=S.filters.devices,l=B.forklifts,q=f.query.trim().toLowerCase(),samples=l.samples.filter(r=>!q||[r.id,r.code,r.type].join(' ').toLowerCase().includes(q));return section('叉车台账 · '+fmt(l.total)+' 条',ledgerSummary())+section('台账类型分布','<div class="ledger-types"'+chartData({type:'bars',parts:l.types.map((t,index)=>({label:t.name,value:t.count,color:['#356bfa','#7b9af1','#a4bce9','#c3d0e3'][index%4]}))})+'>'+l.types.map(t=>'<div><span>'+esc(t.name)+'</span><strong class="num">'+fmt(t.count)+'</strong></div>').join('')+'</div>')+section('台账样例 · '+l.samples.length+' 条',search('devices',f.query,'搜索叉车 ID / 编码')+(samples.length?samples.map(r=>'<article class="ledger-sample" data-ledger-sample="'+esc(r.id)+'"><div class="flex-between"><span class="small muted">叉车 ID '+esc(r.id)+'</span><span class="status">'+esc(r.statusName||'状态待确认')+'</span></div><h3>'+esc(r.code)+'</h3><p class="small muted">'+esc(r.type||'类型待确认')+' · 台账管理状态</p></article>').join(''):empty('没有匹配的样例','换一个编号或编码继续查找。','devices')))+section('遥测与场景关联','<dl class="metric-lines">'+['实时电量','速度 / 载荷','当前货叉高度','当前位置 / 心跳','充电设施遥测'].map(label=>kv(label,'暂无')).join('')+'</dl>');}
const unplugIcon='<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 6l6 6m-3-9-3 3m6 3 3-3M5 12l7 7m-5-5-3 3a2.8 2.8 0 0 0 4 4l3-3m3-4 2-2M10 10l2-2M2 2l20 20"/></svg>';
function deviceBadge(text,unconnected=false){
 return '<span class="device-state '+(unconnected?'unconnected':'observed')+'">'+(unconnected?deviceIcon('unplug'):'')+esc(text)+'</span>';
}
function deviceInfo(label,value,unconnected=false){
 return '<div class="kv"><dt>'+esc(label)+'</dt><dd>'+deviceBadge(value,unconnected)+'</dd></div>';
}
function scenePhoto(type){return Object.hasOwn(M.typeNames,type)?'assets/scene-'+type+'.webp':photo(type);}
const deviceSymbols={
 bot:'M12 8V4H8 M6 8h12a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2v-8a2 2 0 0 1 2-2z M2 14h2 M20 14h2 M9 13v2 M15 13v2',
 plug:'m19 2-3 4h5l-3 4 M2 22l3-3m3-8 3-3m2 8 3-3M6 10l8 8-2.5 2.5a2.1 2.1 0 0 1-3 0l-5-5a2.1 2.1 0 0 1 0-3z',
 unplug:'m19 5 3-3M2 22l3-3m7-13 2.5-2.5a2.1 2.1 0 0 1 3 0l3 3a2.1 2.1 0 0 1 0 3L18 12zM7.5 12.5l2-2m2 6 2-2M6 12l6 6-2.5 2.5a2.1 2.1 0 0 1-3 0l-3-3a2.1 2.1 0 0 1 0-3z',
 activity:'M2 12h5l3-9 4 18 3-9h5', next:'m9 6 6 6-6 6'
};
const deviceIcon=name=>'<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="'+deviceSymbols[name]+'"/></svg>';
const liveDevicePageSize=4;
function liveDeviceDirectory(){
 const f=S.filters.devices,rows=equipment(),filtered=M.filterEquipment(rows,f.query,f.status,f.type);
 const result=M.paginate(filtered,f.page,liveDevicePageSize);f.page=result.page;
 const name=f.facility?'充电设施':'作业设备';
 const category=tabs('devices.facility',String(f.facility),[['false','作业设备'],['true','充电设施']]);
 const deviceTypes=Object.entries(M.typeNames).filter(([id])=>id!=='charger').map(([id,label])=>[id,id==='agv'?'AGV':label]);
 const types=select('devices.type',f.type,[['all','全部设备类型'],...deviceTypes]);
 const kindIcon=deviceIcon(f.facility?'plug':'bot');
 const choices=f.facility?['charging','idle','offline','unknown']:['running','idle','warning','fault','offline','unknown'];
 const filters='<div class="filters">'+(f.facility?'':types)+select('devices.status',f.status,[['all','全部场景状态'],...choices.map(k=>[k,M.stateNames[k]])])+'</div>';
 const tools='<section class="device-filter-card">'+category+search('devices',f.query,'搜索场景编号 / 任务')+filters+'</section>';
 const devices=result.rows.map(e=>{
  const observed=e.available!==false&&e.status!=='unknown';
  return '<button type="button" class="device-record" data-action="device"'+attr('id',e.id)+'><span class="device-kind">'+kindIcon+'</span><strong>'+esc(e.id)+'</strong>'+deviceBadge(observed?M.stateNames[e.status]:(e.status==='offline'?'设备离线':'遥测未接入'),!observed)+deviceIcon('next')+'</button>';
 }).join('');
 const columns='<div class="device-columns"><span>'+kindIcon+'场景编号</span><span>'+deviceIcon('activity')+'遥测状态</span></div>';
 const pageBtn=(n,label,disabled)=>'<button type="button" data-action="page" data-scope="devices" data-value="'+n+'"'+(disabled?' disabled':'')+'>'+label+'</button>';
 const paging=result.rows.length&&(!f.facility||result.pages>1)?'<div class="device-paging">'+pageBtn(result.page-1,'上一页',result.page===1)+'<span aria-label="第 '+result.page+' 页，共 '+result.pages+' 页">第 '+result.page+' 页</span>'+pageBtn(result.page+1,'下一页',result.page===result.pages)+'</div>':'';
 const fallback=!snapshot?'等待读取场景设备目录。':!rows.length?'当前场景未登记'+name+'。':'没有匹配的设备';
 const body='<section class="device-results"'+(!paging&&devices?' data-unpaged':'')+'><h2>'+(f.facility?'充电设施':'场景设备')+'</h2>'+(devices?columns+devices+paging:'<p class="device-empty" role="status">'+fallback+'</p>')+'</section>';
 return '<div class="device-directory'+(f.facility?' facility-directory':'')+'"><h1>设备监控</h1>'+tools+body+'</div>';
}
function sceneDevices(){const f=S.filters.devices,all=equipment(),rows=M.filterEquipment(all,f.query,f.status,f.type),p=M.paginate(rows,f.page,5);f.page=p.page;return tabs('devices.facility',String(f.facility),[['false','作业设备 '+prepared.equipment.length],['true','充电设施 '+prepared.facilities.length]])+section('',f.facility?facilityChart(all):stateBars(all))+search('devices',f.query,'搜索场景编号 / 任务')+'<div class="filters">'+(f.facility?'':select('devices.type',f.type,[['all','全部类型'],...Object.keys(M.typeNames).filter(k=>k!=='charger').map(k=>[k,M.typeNames[k]])]))+select('devices.status',f.status,[['all','全部场景状态'],...(f.facility?['charging','idle','offline','unknown']:['running','idle','warning','fault','offline','unknown']).map(k=>[k,M.stateNames[k]])])+'</div><div class="row-list">'+(p.rows.length?p.rows.map(equipRow).join(''):empty('没有匹配的设备','调整场景编号、类型或场景状态。','devices'))+'</div>'+pager(p,'devices',f.facility?'个':'台');}
function liveAlerts(){
 if(currentCheck)return Inventory.renderWarehouseInfo(currentCheck,checkResult,Inventory.summaryState()?.data?.source);
 const warehouse=window.GHSLiveInventory?.warehouseCode;
 const go=button(deviceIcon('activity')+'查看服务状态','alert-service');
 return '<div class="device-alerts"><h1>设备告警中心</h1><section class="device-alert-record"><h2>告警记录</h2><div class="alert-service"><span>'+unplugIcon+'</span><strong>设备告警接口未接入</strong></div>'+go+'</section><dl class="device-alert-source">'+kv('仓库编码',warehouse)+kv('来源类型','设备告警接口')+'</dl></div>';
}
function alerts(){if(liveWarehouse)return liveAlerts();const f=S.filters.alerts,all=M.alerts.filter(a=>a.recovered===f.history),rows=all.filter(a=>f.severity==='all'||a.severity===f.severity),pending=all.filter(a=>!a.acknowledged).length;return header('设备告警中心','')+'<div class="alert-summary"><div><strong class="num">'+all.length+'</strong> <small>'+(f.history?'条恢复记录':'项未恢复告警')+'</small></div><small>待确认 '+pending+' · 已确认 '+(all.length-pending)+'</small></div>'+stack([{label:'故障',value:all.filter(a=>a.severity==='fault').length,color:colors.fault},{label:'预警',value:all.filter(a=>a.severity==='warning').length,color:colors.warning}],all.length)+legend([{label:'故障 '+all.filter(a=>a.severity==='fault').length,color:colors.fault},{label:'预警 '+all.filter(a=>a.severity==='warning').length,color:colors.warning}],true)+tabs('alerts.history',String(f.history),[['false','当前 7'],['true','已恢复记录']])+'<div class="filters">'+select('alerts.severity',f.severity,[['all','全部级别'],['fault','故障'],['warning','预警']])+'</div>'+rows.map(a=>{const e=findDevice(a.device);return '<button class="list-row media-row" data-action="alert" data-id="'+a.id+'"><img class="thumb" src="'+photo(e?e.type:'truck')+'" alt="设备模型"><span><span class="row-title"><span>'+a.device+'</span><span class="link">查看 →</span></span><span class="row-sub '+(a.severity==='fault'?'red':'amber')+'" style="display:block">'+a.title+'</span><span class="row-sub" style="display:block">'+a.time+' · '+(a.acknowledged?'已确认':'待确认')+'</span></span></button>'}).join('')+(rows.length?'':empty(f.history?'暂无恢复记录':'没有匹配的告警','','alerts'));}
function trace(){
 if(!ghsScene)return business?.render('trace')||header('接口记录','业务接口未连接');
 if(!liveWarehouse||replay.isActive())return replay.render();
 const selectors='<div class="tabs" role="tablist">'+[['local','本地回放'],['api','接口记录']].map(([key,label])=>
  '<button role="tab" aria-selected="'+(traceSource===key)+'" data-action="trace-source" data-value="'+key+'">'+label+'</button>').join('')+'</div>';
 return traceSource==='local'?replay.render(selectors):business?.render('trace',selectors)||header('接口记录','业务接口未连接');
}
function sceneInventoryText(){
 const sync=window.GHSLiveInventory?.sceneSyncStatus();
 if(!sync||!liveConnected)return '等待连接仓库';
 let progress='已读取 '+sync.rows.toLocaleString('zh-CN')+' 个库位';
 if(sync.rounds && window.GHSLiveInventory.warehouseId==='66'){
  progress+='，已匹配 '+sync.mapped.toLocaleString('zh-CN')+' 个地堆区';
 }
 if(!sync.running)return '同步已暂停 · '+progress;
 if(sync.lastError){
  let reason='同步失败';
  if(sync.lastError.status===429)reason='刷新受限';
  if(sync.lastError.status===504)reason='库位接口超时';
  if(sync.retryAt!=null && !sync.rounds)return reason+' · 将自动重试';
  if(sync.rounds)return reason+' · 上次'+progress;
  return reason+' · 尚未取得场景库存';
 }
 if(sync.inFlight)return sync.rounds?'正在同步 · 上次'+progress:'正在同步场景库存';
 return progress;
}
function updateSceneInventoryText(){
 if(!panelVisible||S.page!=='scene'||S.detail)return;
 const label=document.getElementById('scene-inventory-progress');
 if(!label)return;
 const message=sceneInventoryText();
 if(label.textContent!==message)label.textContent=message;
}
const sceneSymbols={
 building:'M3 21V8l9-5 9 5v13H3z M7 21V10h10v11 M9 13h6 M9 16h6',
 equipment:'M3 17V9h6l2 4h2v4 M15 3v14h6 M5 17a2 2 0 1 0 4 0 2 2 0 1 0-4 0 M11 17a2 2 0 1 0 4 0 2 2 0 1 0-4 0',
 pois:'M20 10c0 6-8 12-8 12S4 16 4 10a8 8 0 1 1 16 0z M15 10a3 3 0 1 1-6 0 3 3 0 1 1 6 0z',
 openRoof:'m2 8 10-5 10 5-10 5-10-5z M2 12l10 5 10-5 M2 16l10 5 10-5',
 reset:'M3 4v6h6 M3.5 9a9 9 0 1 1 .5 8'
};
function sceneIcon(name){
 if(!sceneSymbols[name])return icon(name);
 return '<svg class="icon" viewBox="0 0 24 24" aria-hidden="true"><path d="'+sceneSymbols[name]+'"/></svg>';
}
function settings(){
 const t=S.settings;
 const presets=ghsScene?[
  ['overview','园区全景','assets/presets/warehouse-overview.webp'],['top','仓库俯视','assets/presets/warehouse-top.webp'],
  ['floor','地堆区','assets/presets/warehouse-storage.webp'],['racks','货架区','assets/presets/warehouse-racks.webp']
 ]:[['overview','园区全景','assets/mpr-warehouse-overview.png'],['top','仓库俯视','assets/presets/mpr-top.webp']];
 const layers=[['building','建筑外壳'],...(ghsScene?[['racks','货架与货物'],['equipment','作业设备']]:[]),['pois','POI 标签']];
 const slider=(key,label)=>'<div class="capacity-slider"><div class="flex-between"><label for="'+key+'">'+label+'</label><output id="'+key+'-value">'+Math.round(t[key]*100)+'<small>%</small></output></div><input id="'+key+'" aria-label="'+label+'" class="capacity-range" type="range" min="0" max="100" step="1" value="'+Math.round(t[key]*100)+'" data-capacity="'+key+'" style="--fill:'+Math.round(t[key]*100)+'%"'+(!t.racks?' disabled':'')+'><div class="capacity-ends"><span>0%</span><span>100%</span></div></div>';
 const views=presets.map(([id,label,img])=>{
  const selected=t.preset===id;
  return '<button class="scene-view" data-action="preset" data-value="'+id+'" aria-pressed="'+selected+'">'+
   '<img src="'+img+'" decoding="async" alt=""><span class="scene-view-label">'+label+
   (selected?'<span class="scene-selected">'+icon('check')+'</span>':'')+'</span></button>';
 }).join('');
 const rows=layers.map(([key,label])=>
  '<button class="scene-layer" role="switch" aria-label="'+label+'" aria-checked="'+t[key]+'" data-action="toggle" data-key="'+key+'">'+
  '<span class="scene-layer-icon">'+sceneIcon(key==='racks'?'devices':key)+'</span><span>'+label+'</span><span class="scene-switch" aria-hidden="true"></span></button>'
 ).join('');
 const movingRoof=t.roofOpening||t.roofClosing;
 const showProgress=liveWarehouse&&(window.GHSLiveInventory?.warehouseId==='66'||(ghsScene&&!t.roofClosed&&!movingRoof));
 const roofStatus=t.roofOpening?'屋顶正在打开…':t.roofClosing?'屋顶正在恢复…':t.roofClosed?'屋顶已关闭':'屋顶已打开';
 const card=(name,title,body)=>'<section class="scene-card scene-'+name+'"><h2>'+title+'</h2>'+body+'</section>';
 return '<div class="scene-settings"><h1>场景设置</h1>'+
  card('views','常用视角','<div class="scene-view-grid">'+views+'</div>')+
  card('layers','图层显示',rows+(showProgress?'<p id="scene-inventory-progress" role="status">'+esc(sceneInventoryText())+'</p>':''))+
  (liveWarehouse?'':card('capacity',t.inventoryMode?'未匹配货位展示比例':'场景货物展示比例','<div class="capacity-body '+(!t.racks?'disabled':'')+'">'+slider('rackCapacity','货架货物')+slider('floorCapacity','地堆货物')+'</div>'))+
  card('roof','屋顶','<span class="scene-roof-status">'+sceneIcon('building')+roofStatus+'</span>'+
   (!movingRoof&&t.roofClosed?'<button class="scene-open-roof" data-action="open-warehouse">'+sceneIcon('openRoof')+'打开屋顶</button>':''))+
  (ghsScene?card('density','标签密度',tabs('settings.density',t.density,[['minimal','精简'],['auto','标准'],['all','全部']])):'')+
  '<button class="scene-reset" data-action="settings-reset">'+sceneIcon('reset')+'恢复默认</button></div>';
}
function liveDeviceDetail(e){
 const model=e.type==='agv'?'AGV':M.typeNames[e.type]||'设备';
 const measured=e.available!==false&&e.live,progress=e.progress==null?null:(e.progress>0&&e.progress<=1?e.progress*100:e.progress);
 const metric=e.type==='charger'?'充电进度':['agv','stacker'].includes(e.type)?'剩余电量':'任务进度';
 const back='<button class="back" data-action="back">'+icon('back')+'设备监控</button>';
 const preview='<button class="device-preview" data-action="photo"'+attr('id',e.id)+attr('type',e.type)+'><img src="'+scenePhoto(e.type)+'" alt="'+esc(model)+'模型预览"><span>放大查看 ↗</span></button>';
 const nav=tabs('deviceTab',S.deviceTab,[['status','运行状态'],['task','任务信息'],['events','事件']]);
 let body;
 if(S.deviceTab==='status'){
  const value=measured&&progress!=null?Math.round(progress)+'%':'—';
  const details=kv(metric,value)+deviceInfo('遥测',measured?'已接入':e.status==='offline'?'设备离线':'未接入',!measured)+(measured&&e.metric&&e.value?kv(e.metric,e.value):'');
  body=section('运行状态','<dl>'+details+'</dl>')+section('当前任务','<dl>'+(e.taskId||measured?kv('任务编号',e.taskId||'暂无任务'):deviceInfo('任务编号','未接入',true))+'</dl>');
 }else if(S.deviceTab==='task'){
  body=section('作业信息','<dl>'+kv('任务编号',e.taskId)+kv('设备类型',model)+(e.status==='unknown'?deviceInfo('当前状态','未知',true):kv('当前状态',M.stateNames[e.status]||e.status))+(e.location&&e.location!=='位置未提供'?kv('所在位置',e.location):'')+'</dl>');
 }else{
  body=section('关联事件','<dl>'+deviceInfo('设备事件接口','未接入',true)+'</dl>');
 }
 const actions=button('定位设备','focus',attr('id',e.id),true,'focus')+button('历史追溯','device-trace',attr('id',e.id),false,'trace');
 return '<div class="device-detail-live" data-tab="'+esc(S.deviceTab)+'">'+back+'<section class="device-identity"><h1>'+esc(e.id)+'</h1>'+preview+nav+'</section>'+body+'<div class="actions device-actions">'+actions+'</div></div>';
}
function deviceDetail(detail){const e=findDevice(detail.id);if(!e)return header('设备详情','',!!snapshot,true)+empty('当前设备已不可用','返回设备列表刷新选择。');if(liveWarehouse)return liveDeviceDetail(e);const live=!!snapshot&&e.live&&!e.demo;const progress=e.progress==null?null:(e.progress<=1&&e.progress>0?e.progress*100:e.progress);const progressLabel=e.type==='agv'||e.type==='stacker'?'剩余电量':e.type==='charger'?'充电进度':'任务进度';let body='';if(S.deviceTab==='status'){body='<div class="device-metrics">'+(progress==null?ring([{value:1,color:'#e5eaf2'}],'—',progressLabel):ring([{value:progress,color:e.status==='fault'?colors.fault:e.status==='warning'?colors.warning:colors.charging},{value:Math.max(0,100-progress),color:'#e5ebf6'}],Math.round(progress)+'%',progressLabel))+'<div><p class="small muted">'+esc(e.available===false?'数据状态':e.metric||'当前状态')+'</p><div class="metric-value num" style="'+(e.available===false?'font-size:16px':'')+'">'+esc(e.available===false?(e.status==='offline'?'设备离线':'遥测未接入'):e.value||'—')+'</div><p class="small muted">'+esc(e.available===false?'场景位置仍可定位':e.title||M.typeNames[e.type])+'</p></div></div>'+section('当前任务','<div class="flex-between"><span class="small muted">任务编号</span><span class="small">'+esc(e.taskId||(e.available===false?'未接入':'暂无任务'))+'</span></div>'+(e.taskId?'<div class="steps"><div class="step">任务下发<small>已接收</small></div><div class="step">前往目标点<small>已就绪</small></div><div class="step current">'+(e.status==='running'?'运输中':M.stateNames[e.status])+'<small>当前状态</small></div></div>':'')+kv('当前位置',e.location));}else if(S.deviceTab==='task')body=section('作业信息',kv('任务编号',e.taskId||'—')+kv('设备类型',M.typeNames[e.type])+kv('当前状态',M.stateNames[e.status])+kv('所在位置',e.location));else if(liveWarehouse)body=section('关联事件','<p>设备事件接口未接入。</p>');else body=unverifiedSection('关联事件',M.alerts.filter(a=>a.device===e.id).map(a=>'<div class="list-row"><div class="flex-between"><span>'+a.title+'</span>'+link('查看 →','alert',attr('id',a.id))+'</div><p class="caption">'+a.time+'</p></div>').join('')||'<div class="notice">队列中没有该设备的当前告警。</div>','','device-events');return header('设备详情',esc(M.typeNames[e.type]||'设备')+' · '+esc(e.id),live?true:e.demo?false:'unconnected',true)+'<button class="device-photo" data-action="photo" data-type="'+e.type+'" data-id="'+esc(e.id)+'"><img src="'+photo(e.type)+'" alt="'+M.typeNames[e.type]+'模型预览"></button><div class="image-caption">'+link('放大查看 ↗','photo',attr('type',e.type)+attr('id',e.id))+'</div><div class="flex-between"><h2 class="device-id">'+esc(e.id)+'</h2>'+status(e.status)+'</div><p class="caption">'+M.typeNames[e.type]+' · '+esc(e.location)+'</p>'+tabs('deviceTab',S.deviceTab,[['status','运行状态'],['task','任务信息'],['events','事件']])+body+'<div class="actions device-actions">'+button('定位设备','focus',attr('id',e.id),true,'focus')+button('历史追溯','device-trace',attr('id',e.id),false,'trace')+'</div>';}
function materialDetail(){const d=D.material;return header('货架物料详情','',false,true)+'<div class="selection-card"><h2>'+d.name+'</h2><p class="small">'+d.sku+' · '+d.model+'</p><div class="flex-between"><strong>'+d.quantity+' <small>件</small></strong><span class="small">'+d.boxes+' 箱 × '+d.perBox+' 件</span></div></div>'+section('库存分配','<div class="chart-split">'+ring([{value:d.available,color:'#356bfa'},{value:d.allocated,color:'#c4d5ff'}],d.available+'','可用 / 件')+legend([{label:'可用',value:d.available+' 件',color:'#356bfa'},{label:'已分配',value:d.allocated+' 件',color:'#c4d5ff'}])+'</div>')+section('物料信息',kv('SKU',d.sku)+kv('规格',d.model)+kv('批次',d.batch)+kv('托盘',d.pallet)+kv('货位',d.bin)+kv('入库时间','2026-10-20 10:12')+kv('包装','24 箱 / 1 托'))+section('关联订单','<div class="list-row"><div class="row-title"><span>'+d.inbound+'</span>'+link('查看 →','order',attr('id',d.inbound))+'</div><p class="row-sub">入库 480 件 · 已完成</p></div><div class="list-row"><div class="row-title"><span>'+d.outbound+'</span>'+link('查看 →','order',attr('id',d.outbound))+'</div><p class="row-sub">已分配 120 件 · 待拣货</p></div>')+'<div class="actions">'+button('物料追溯','material-trace','',true,'trace')+'</div>';}
function rackDetail(detail){if(Inventory&&Inventory.isFloorSelection(detail))return Inventory.renderFloorZone(detail);if(liveWarehouse&&ghsScene&&Inventory&&['rack','material'].includes(detail.kind))return Inventory.renderSelection(detail.inventory,detail);if(Inventory&&detail.inventory&&['mapped','unknown'].includes(detail.inventory.mappingStatus))return '<button class="back" data-action="back">返回</button>'+Inventory.renderSelection(detail.inventory);return header(detail.kind==='material'?'场景物料详情':'场景货架详情','',true,true)+'<div class="cad-preview"><img src="assets/warehouse-racks.png" alt="货架区域模型参考"></div><h2 style="font-size:20px">'+esc(detail.title||detail.id||'货架实例')+'</h2><p class="caption">'+esc(detail.location||'当前场景')+'</p><div class="divider"></div>'+kv('CAD 标识',detail.cadId||detail.id)+(detail.level?kv('货架层',detail.level):'')+(detail.column?kv('货架列',detail.column):'')+kv('场景类型',detail.kind==='material'?'托盘 / 物料实例':'货架实例')+'<p class="mapping-state">库位编码未匹配</p>';}
function orderDetail(detail){const dir=detail.id.startsWith('IN')?'inbound':'outbound',o=M.makeOrders(dir).find(r=>r.id===detail.id);if(!o)return header('订单详情','',false,true)+empty('未找到订单','请返回订单列表。');return header(dir==='inbound'?'入库订单详情':'出库订单详情','2026-10-20',false,true)+'<div class="flex-between"><h2>'+o.id+'</h2>'+status(o.status)+'</div><p class="caption">'+o.step+' · 计划 '+o.dueAt+' 前完成</p>'+section('作业进度','<div class="big-stat"><strong class="num">'+o.completed+'</strong><span>/ '+o.quantity+' 件'+(dir==='inbound'?'入库':'出库')+'</span></div>'+stack([{label:'完成',value:o.completed,color:'#356bfa'},{label:'剩余',value:o.quantity-o.completed,color:'#e5ebf6'}],o.quantity)+'<p class="caption">完成率 '+pct(o.completed,o.quantity)+'% · 剩余 '+(o.quantity-o.completed)+' 件</p>')+section('物料','<div class="flex-between"><h3>'+o.name+'</h3>'+(o.sku==='SKU2038'?link('物料详情 →','material'):'')+'</div>'+kv('SKU',o.sku)+kv('计划数量',o.quantity+' 件')+kv('源位置',o.from)+kv('目标位置',o.to))+section('执行信息',kv('关联任务',o.task)+kv('执行设备',o.device)+kv('任务步骤',o.step)+'<div class="steps"><div class="step">订单创建<small>已下发</small></div><div class="step current">'+o.step+'<small>当前</small></div><div class="step">作业完成<small>'+(o.status==='completed'?'已完成':'待完成')+'</small></div></div>')+'<div class="actions">'+button('定位执行设备','device',attr('id',o.device),true,'focus')+'</div>';}
function alertDetail(detail){const a=M.alerts.find(a=>a.id===detail.id);if(!a)return alerts();const e=findDevice(a.device);return header('告警详情',a.time,false,true)+'<button class="device-photo" data-action="device" data-id="'+a.device+'"><img src="'+photo(e?e.type:'truck')+'" alt="告警设备模型"></button><div class="image-caption"><span>'+a.device+'</span></div><div class="flex-between"><h2 style="font-size:20px">'+a.title+'</h2>'+status(a.severity)+'</div><p class="caption">'+a.device+' · 尚未恢复</p>'+(a.device==='AGV-12'?'<div class="device-metrics">'+ring([{value:18,color:colors.warning},{value:82,color:'#e5ebf6'}],'18%','当前电量')+'<div><p class="small muted">预警阈值</p><div class="metric-value">20<small>%</small></div><p class="small amber">低于阈值 2%</p></div></div>':'<div class="divider"></div>')+section('处理状态',kv('发生时间','2026-10-20 '+a.time)+kv('确认状态',a.acknowledged?'已确认':'待确认')+kv('恢复状态','未恢复'))+(a.device==='AGV-12'?section('建议关联设施','<div class="media-row"><img class="thumb" src="assets/charger.png" alt="充电设施模型"><div><h3>CH-12 · 充电区 C</h3><p class="caption">空闲</p>'+link('查看设施 →','device',attr('id','CH-12'))+'</div></div>'):'')+'<div class="actions">'+button(a.acknowledged?'已确认':'确认告警','ack',attr('id',a.id)+(a.acknowledged?' disabled':''),true)+button('定位设备','device',attr('id',a.device),false,'focus')+'</div>';}
const renderers={overview,inventory,orders,devices,alerts,trace,scene:settings};
function content(){if(S.detail&&S.detail.kind==='inventory-location'&&Inventory)return Inventory.renderLocation(S.detail.id,S.detail.code);if(S.detail){switch(S.detail.kind){case'device':return deviceDetail(S.detail);case'material-demo':return materialDetail();case'order':return orderDetail(S.detail);case'alert':return alertDetail(S.detail);default:return rackDetail(S.detail);}}return renderers[S.page]();}
const fields=(row,keys)=>row?keys.map(key=>row[key]??null):null;
const stateCounts=counts=>Object.keys(M.stateNames).map(key=>counts[key]||0);
// This key describes the visible business view, not the entire native scene.
// Comparing it before content() avoids HTML/SVG generation for irrelevant updates.
function contentDependency(){
  let data=null;const detail=S.detail,f=S.filters[S.page];
  if(liveWarehouse&&!detail&&S.page==='overview')data=[currentCheck,checkSerial,checkRevision];
  else if(liveWarehouse&&!detail&&S.page==='orders')data=business?.revision();
  else if(liveWarehouse&&!detail&&S.page==='trace')data=[traceSource,traceSource==='api'?business?.revision():replay.key()];
  else if(liveWarehouse&&!detail&&S.page==='alerts')data=[currentCheck,checkSerial,checkRevision];
  else if(detail){
    if(detail.kind==='device'){
      const e=findDevice(detail.id),base=['id','type','status','location','live','demo','available'];
      if(S.deviceTab==='status')base.push('progress','metric','value','title','taskId');
      else if(S.deviceTab==='task')base.push('taskId');
      data=[!!snapshot,S.deviceTab,fields(e,base),!liveWarehouse&&S.deviceTab==='events'?M.alerts.filter(a=>a.device===detail.id):null];
    }else if(detail.kind==='alert'){
      const alert=M.alerts.find(a=>a.id===detail.id),e=alert&&findDevice(alert.device);
      data=[alert,e&&e.type];
    }else if(detail.kind!=='material-demo'&&detail.kind!=='order')data=fields(detail,['kind','id','title','location','cadId','instanceIndex','level','column','actor','inventory']);
  }else if(S.page==='overview')data=B;
  else if(S.page==='devices'&&f.view!=='scene')data=[B.forklifts,f.query];
  else if(S.page==='devices'){
    const rows=equipment(),filtered=M.filterEquipment(rows,f.query,f.status,f.type),p=M.paginate(filtered,f.page,liveWarehouse?liveDevicePageSize:5);
    data=[!!snapshot,prepared.equipment.length,prepared.facilities.length,stateCounts(f.facility?prepared.facilityStates:prepared.equipmentStates),f,p.page,p.total,p.rows.map(e=>fields(e,['id','type','location','status','value','taskId','demo','available']))];
  }else if(S.page==='inventory')data=[f,S.filters.inventoryDemo];
  else if(S.page==='alerts')data=[f,M.alerts.map(a=>[a,(findDevice(a.device)||{}).type])];
  else if(S.page==='trace')data=replay.key();
  else if(S.page==='scene')data=[!!snapshot,S.settings];
  else data=f;
  return JSON.stringify([viewKey(),data,usesInventoryData()?Inventory.revision():0]);
}
// DOM identity belongs to the visible view, while S may already target the next one.
// Refreshes only update the snapshot during a transition; they cannot replace or restart it.
const motionPreference=window.matchMedia?window.matchMedia('(prefers-reduced-motion: reduce)'):null;
const viewFocus={};
let displayedKey='',renderedHtml='',renderedDependency='',transitionPhase='idle',transitionTimer=0,transitionSerial=0,deferredRender=false,restoreNext=false,reportTimer=0;
const recentPhases=[];
function recordTransitionPhase(){
  if(!diagnosticsEnabled||!panelVisible)return;
  const opacity=window.getComputedStyle?Number(window.getComputedStyle(page).opacity):null;
  recentPhases.push({phase:transitionPhase,atMs:window.performance?window.performance.now():Date.now(),opacity,displayedView:displayedKey,targetView:viewKey(),serial:transitionSerial});
  if(recentPhases.length>8)recentPhases.shift();
}
function viewKey(){return S.page+(S.detail?':'+S.detail.kind+':'+S.detail.id:'');}
function captureFocus(){
  const active=Dropdown.getAnchor()||document.activeElement;
  if(!active||!page.contains(active)||!active.dataset)return null;
  const quote=value=>String(value).replace(/\\/g,'\\\\').replace(/"/g,'\\"');
  if(active.dataset.businessField)return{selector:'[data-business-field="'+quote(active.dataset.businessField)+'"]',start:active.selectionStart,end:active.selectionEnd};
  if(active.dataset.replayField!=null)return{selector:'[data-replay-field="'+quote(active.dataset.replayField)+'"]'};
  if(active.dataset.replayAction!=null)return{selector:'[data-replay-action="'+quote(active.dataset.replayAction)+'"]'+(active.dataset.id?'[data-id="'+quote(active.dataset.id)+'"]':'')};
  const keys=['search','filter','action','id','key','value','scope','page'].filter(key=>active.dataset[key]!=null);
  if(!keys.length)return null;
  return{selector:keys.map(key=>'[data-'+key+'="'+quote(active.dataset[key])+'"]').join(''),start:active.selectionStart,end:active.selectionEnd};
}
function restoreFocus(bookmark){
  if(!bookmark)return false;const target=page.querySelector(bookmark.selector);if(!target)return false;
  target.focus({preventScroll:true});
  if(typeof bookmark.start==='number'&&target.setSelectionRange){try{target.setSelectionRange(bookmark.start,bookmark.end);}catch(e){}}
  return true;
}
function saveScroll(){
  if(!displayedKey||transitionPhase==='out')return;
  S.scroll[displayedKey]=main.scrollTop;
  const bookmark=captureFocus();if(bookmark)viewFocus[displayedKey]=bookmark;
}
const detailSections={device:'devices',rack:'inventory',material:'inventory','inventory-location':'inventory'};
function activeSection(){return detailSections[S.detail?.kind]||S.page;}
let cameraViewMode='3d';
const perspectiveOverviewLabel='返回园区并恢复屋顶';
function syncViewModeControl(){
  for(const input of nav.querySelectorAll('[name="view-mode"]')){
    input.checked=input.value.toLowerCase()===cameraViewMode;
  }
  const overview=nav.querySelector('[data-action="overview"]');
  if(overview){
    const label=cameraViewMode==='2d'?'查看全仓平面':perspectiveOverviewLabel;
    overview.setAttribute('title',label);
    overview.setAttribute('aria-label',label);
  }
}
function requestViewMode(mode){
  if(mode!=='2d'&&mode!=='3d')return;
  if(typeof window.ue?.twin?.command!=='function'){
    cameraViewMode=mode;
    syncViewModeControl();
    return;
  }
  // A camera change can require confirmation during replay. Show the actual
  // projection until UE sends the updated scene controls.
  syncViewModeControl();
  if(replay.isActive()&&mode===cameraViewMode)return;
  const sequence=replay.isActive()?settingsSequence:++settingsSequence;
  command({action:'viewMode',value:mode,sequence},true);
}
function renderNavigation(){
  // Keep the navigation nodes so a keyboard user does not lose their focused destination.
  // The underlying page stays in history while a scene pick opens a different section.
  const section=activeSection();
  nav.dataset.view=section;
  if(!nav.innerHTML){
    const cameraButtons=[
      ['zoomIn','放大场景','M12 5v14 M5 12h14'],
      ['zoomOut','缩小场景','M5 12h14'],
      ['overview',perspectiveOverviewLabel,'M3 7V5a2 2 0 0 1 2-2h2 M17 3h2a2 2 0 0 1 2 2v2 M21 17v2a2 2 0 0 1-2 2h-2 M7 21H5a2 2 0 0 1-2-2v-2']
    ].map(([action,title,path])=>'<button class="'+(action==='overview'?'nav-utility':'nav-zoom')+'" aria-label="'+title+'" title="'+title+'" data-action="'+action+'"><svg class="icon" aria-hidden="true" viewBox="0 0 24 24"><path d="'+path+'"/></svg></button>').join('');
    const viewMode='<div class="nav-view-mode" role="radiogroup" aria-label="场景视图模式">'+
      '<input type="radio" id="view-mode-2d" name="view-mode" value="2D" data-action="view-mode"><label for="view-mode-2d">2D</label>'+
      '<input type="radio" id="view-mode-3d" name="view-mode" value="3D" data-action="view-mode" checked><label for="view-mode-3d">3D</label>'+
      '<span class="nav-view-thumb" aria-hidden="true"></span></div>';
    nav.innerHTML=Object.keys(names).map(k=>'<button aria-label="'+names[k]+'" title="'+names[k]+'" data-action="nav" data-page="'+k+'">'+icon(k)+'<span>'+names[k]+'</span></button>').join('')+'<div class="nav-camera" role="group" aria-label="场景视角">'+viewMode+cameraButtons+'</div>';
    syncViewModeControl();
  }
  nav.querySelectorAll('[data-page]').forEach(button=>{const active=button.dataset.page===section;button.classList.toggle('active',active);if(active)button.setAttribute('aria-current','page');else button.removeAttribute('aria-current');});
  if(window.TwinMotion)window.TwinMotion.navigation(nav);
}
function scheduleReport(){
  clearTimeout(reportTimer);if(!diagnosticsEnabled||!panelVisible||window.TwinStartup&&!window.TwinStartup.presented)return;
  const token=renderToken;reportTimer=setTimeout(()=>{if(token===renderToken&&transitionPhase==='idle')report();},40);
}
// Keep inputs, model previews and animated layer switches mounted during updates.
function updatePanelNode(current,next){
  if(current.isEqualNode(next))return;
  if(current.nodeName!==next.nodeName || current.nodeType!==1){
    current.replaceWith(next);
    return;
  }
  for(const name of current.getAttributeNames()){
    if(!next.hasAttribute(name))current.removeAttribute(name);
  }
  for(const name of next.getAttributeNames()){
    const value=next.getAttribute(name);
    if(current.getAttribute(name)!==value)current.setAttribute(name,value);
  }
  if(current.tagName==='INPUT' && current.value!==next.value)current.value=next.value;
  const children=Array.from(next.childNodes);
  for(let i=0;i<children.length;i++){
    if(current.childNodes[i])updatePanelNode(current.childNodes[i],children[i]);
    else current.appendChild(children[i]);
  }
  while(current.childNodes.length>children.length)current.lastChild.remove();
}
function paint(restore,enter=false){
  // Any explicit paint consumes the latest snapshot, including navigation away
  // from an open explanation. A queued close/blur must not repaint it again.
  pendingFocusRefresh=false;
  const bookmark=captureFocus(),key=viewKey(),scroll=restore?(S.scroll[key]||0):main.scrollTop;
  const dependency=contentDependency();let motionPaint=false;
  if(dependency!==renderedDependency){
    ++performanceCounts.htmlBuilds;const html=content();
    if(renderedHtml!==html){
      Dropdown.close(false);
      const root=page.firstElementChild;
      const reusable=displayedKey===key && root &&
        (S.page==='scene' && !S.detail && root.matches('.scene-settings') ||
         liveWarehouse && activeSection()==='devices' && root.matches('.device-directory,.device-detail-live'));
      if(reusable){
        const template=document.createElement('template');
        template.innerHTML=html;
        if(template.content.childNodes.length===1)updatePanelNode(root,template.content.firstChild);
        else page.replaceChildren(template.content);
      }else{
        if(window.TwinMotion)window.TwinMotion.beforePaint(page,key);
        page.innerHTML=html;
        motionPaint=true;
      }
      renderedHtml=html;++performanceCounts.domWrites;
    }
    // Pagination may clamp a stale page number while rendering.
    renderedDependency=contentDependency();
  }else ++performanceCounts.skippedRenders;
  const enteredView=displayedKey!==key||enter;
  ++renderToken;displayedKey=key;
  page.className='view-'+S.page+(S.detail&&S.detail.kind==='device'?' detail-device':'')+(enter?' page-enter-start':'');
  if(motionPaint&&window.TwinMotion)window.TwinMotion.afterPaint(page,key,enteredView);
  main.scrollTop=scroll;
  if(!restoreFocus(restore?viewFocus[key]:bookmark)&&bookmark)main.focus({preventScroll:true});
  renderNavigation();
}
function finishTransition(){
  transitionPhase='idle';page.classList.remove('page-leave','page-enter-start','page-enter');main.removeAttribute('aria-busy');
  if(deferredRender){deferredRender=false;paint(false);}
  if(window.TwinMotion)window.TwinMotion.setTransitioning(false);
  recordTransitionPhase();
  scheduleReport();
}
function completeWithoutMotion(){
  const restore=transitionPhase==='in'?false:restoreNext;
  if(transitionPhase==='idle')recentPhases.length=0;
  clearTimeout(transitionTimer);++transitionSerial;transitionPhase='idle';deferredRender=false;
  paint(restore);if(window.TwinMotion)window.TwinMotion.setTransitioning(false);main.removeAttribute('aria-busy');recordTransitionPhase();scheduleReport();
}
function render(animate=false,restore=false){
  setActionPanelWide(business?.actionPanelWide?.());
  if(!panelVisible){hiddenRestore=hiddenRestore||restore;preloadHiddenPage();return;}
  if(window.TwinStartup&&!window.TwinStartup.ready){hiddenRestore=hiddenRestore||restore;return;}
  // Filtering, paging and drilling into a device are part of the same workspace.
  // The page fade is reserved for entering or leaving the equipment section.
  if(liveWarehouse && transitionPhase==='idle' && nav.dataset.view==='devices' && activeSection()==='devices')animate=false;
  if(animate){Dropdown.close(false);}
  renderNavigation();
  if(!animate){if(transitionPhase!=='idle'){deferredRender=true;return;}paint(restore);scheduleReport();return;}
  restoreNext=restore||transitionPhase==='out'&&restoreNext;
  if(!displayedKey||motionPreference&&motionPreference.matches){completeWithoutMotion();return;}
  // Another request during fade-out changes its destination, not its starting time.
  if(transitionPhase==='out')return;
  clearTimeout(transitionTimer);const serial=++transitionSerial;
  if(transitionPhase==='idle')recentPhases.length=0;
  transitionPhase='out';main.setAttribute('aria-busy','true');
  if(window.TwinMotion)window.TwinMotion.setTransitioning(true);
  page.classList.remove('page-enter-start','page-enter');page.classList.add('page-leave');
  recordTransitionPhase();
  transitionTimer=setTimeout(()=>{
    if(serial!==transitionSerial)return;
    transitionPhase='in';deferredRender=false;paint(restoreNext,true);
    recordTransitionPhase();
    void page.offsetWidth;
    requestAnimationFrame(()=>{
      if(serial!==transitionSerial)return;
      page.classList.remove('page-enter-start');page.classList.add('page-enter');
      transitionTimer=setTimeout(()=>{if(serial===transitionSerial)finishTransition();},140);
    });
  },80);
}
if(motionPreference){const changed=()=>{if(motionPreference.matches&&transitionPhase!=='idle')completeWithoutMotion();};if(motionPreference.addEventListener)motionPreference.addEventListener('change',changed);else if(motionPreference.addListener)motionPreference.addListener(changed);}
function navigate(p){if(currentCheck){++checkSerial;currentCheck='';checkResult=null;previousCheck=null;}if(p==='settings')p='scene';if(!names[p])return;if(S.page===p&&!S.detail){render();return;}saveScroll();M.navigate(S,p);render(true,true);}
function open(detail){if(liveWarehouse&&['material-demo','order','alert'].includes(detail.kind))return;if(replay.isActive()){replay.leave('查看'+({order:'订单详情',alert:'告警详情','material-demo':'物料详情'}[detail.kind]||'对象详情'),()=>open(detail));return;}saveScroll();M.openDetail(S,detail);S.deviceTab='status';render(true,true);}
function back(){if(currentCheck&&!S.detail){leaveWarehouseCheck();return;}if(replay.isActive()){replay.leave('返回上一页',back);return;}saveScroll();M.back(S);render(true,true);}
function toast(message){const el=document.getElementById('toast');clearTimeout(toastTimer);el.textContent=message;el.classList.add('show');toastTimer=setTimeout(()=>el.classList.remove('show'),3000);}
function command(payload,quiet=false){if(window.ue&&window.ue.twin&&typeof window.ue.twin.command==='function'){try{const result=window.ue.twin.command(JSON.stringify(payload));if(result&&result.catch)result.catch(()=>toast('场景连接暂不可用，请稍后重试。'));return true;}catch(e){toast('场景连接暂不可用。');return false;}}if(!quiet)toast('浏览器预览：'+({select:'已选择示例对象',focus:'场景定位需在 Unreal 中运行',preset:'视角切换需在 Unreal 中运行',layers:'图层设置已保存',poiDensity:'标签密度已保存',overview:'全仓视角需在 Unreal 中运行'}[payload.action]||'设置已保存'));return false;}
function setNested(key,value){const parts=key.split('.');if(parts[0]==='deviceTab'){S.deviceTab=value;return;}if(parts[0]==='settings'){S.settings[parts[1]]=value;return;}const f=S.filters[parts[0]];if(!f)return;f[parts[1]]=value==='true'?true:value==='false'?false:value;if('page'in f)f.page=1;}
let capacityTimer=null,capacityPending=false,settingsSequence=0,capacityEditing=false,sceneControlsDirty=false;
function cancelCapacity(){if(capacityTimer!==null)clearTimeout(capacityTimer);capacityTimer=null;capacityPending=false;capacityEditing=false;sceneControlsDirty=false;}
function sendSceneSettings(action){const t=S.settings;command(action==='poiDensity'?{action,value:t.density,sequence:++settingsSequence}:{action,building:t.building,equipment:t.equipment,racks:t.racks,pois:t.pois,sequence:++settingsSequence},true);}
function sendCapacity(){capacityTimer=null;if(!capacityPending)return;capacityPending=false;command({action:'capacity',rack:S.settings.rackCapacity,floor:S.settings.floorCapacity,sequence:++settingsSequence},true);}
function editCapacity(input,final=false){const key=input.dataset.capacity;if(!['rackCapacity','floorCapacity'].includes(key)||input.disabled||!S.settings.racks)return;const n=Number(input.value);if(!Number.isFinite(n))return;S.settings[key]=Math.max(0,Math.min(100,Math.round(n)))/100;const value=Math.round(S.settings[key]*100);input.style.setProperty('--fill',value+'%');const output=document.getElementById(key+'-value');if(output)output.innerHTML=value+'<small>%</small>';capacityPending=true;capacityEditing=!final;if(final){if(capacityTimer!==null)clearTimeout(capacityTimer);sendCapacity();if(sceneControlsDirty){sceneControlsDirty=false;if(S.page==='scene')render();}}else if(capacityTimer===null)capacityTimer=setTimeout(sendCapacity,34);}
window.twinSceneControls=function(value){
 let data=value;
 if(typeof data==='string'){try{data=JSON.parse(data);}catch{return;}}
 if(!data||typeof data!=='object')return;
 if(Number.isFinite(data.sequence)){
  if(data.sequence<settingsSequence)return;
  settingsSequence=data.sequence;
 }
 if(data.viewMode==='2d'||data.viewMode==='3d'){
  cameraViewMode=data.viewMode;
  syncViewModeControl();
 }
 const before=JSON.stringify(S.settings);
 for(const key of ['building','racks','equipment','pois','roofClosed','roofOpening','roofClosing','inventoryMode']){
  if(typeof data[key]==='boolean')S.settings[key]=data[key];
 }
 if(['auto','minimal','all'].includes(data.density))S.settings.density=data.density;
 for(const key of ['rackCapacity','floorCapacity']){
  if(!capacityEditing&&!capacityPending&&Number.isFinite(data[key]))S.settings[key]=Math.max(0,Math.min(1,data[key]));
 }
 if(data.notice)toast(data.notice);
 if(S.page==='scene'&&before!==JSON.stringify(S.settings)){
  sceneControlsDirty=capacityEditing;
  if(!capacityEditing)render();
 }
};
function selectDevice(id){if(!replay.isActive())open({kind:'device',id});command({action:'select',id},true);}
document.addEventListener('click',event=>{const el=event.target.closest('[data-action]');if(!el||el.disabled||transitionPhase!=='idle'&&page.contains(el))return;const a=el.dataset.action;if(liveWarehouse&&['ack','alert','material','demo-bin','order'].includes(a))return;
if(a==='view-mode'){requestViewMode(el.value.toLowerCase());return;}
switch(a){case'alert-service':queryWarehouse('healthLive');break;case'warehouse-business':business?.action(el.dataset);break;case'warehouse-check-retry':retryWarehouseCheck(el.dataset.id);break;case'warehouse-check-back':leaveWarehouseCheck();break;case'warehouse-check':queryWarehouse(el.dataset.id);break;case'trace-source':if(ghsScene&&!replay.isActive()){traceSource=el.dataset.value==='api'?'api':'local';render();}break;case'inventory-clear-query':{const input=page.querySelector('[data-search=inventory]');if(input){input.value='';applySearchInput(input);}break;}case'inventory-location':open({kind:'inventory-location',id:el.dataset.id,code:el.dataset.code});break;case'inventory-summary-refresh':if(liveConnected){Inventory.refreshSummary();window.GHSLiveInventory.refreshSceneSync();}break;case'inventory-live-refresh':if(liveConnected){Inventory.refreshList(el.dataset.scope);window.GHSLiveInventory.refreshSceneSync();}break;case'inventory-floor-retry':Inventory.retryFloorZone(S.detail);break;case'inventory-live-retry-detail':Inventory.loadLocation(el.dataset.id,true);render();break;case'inventory-state':S.filters.inventory.state=el.dataset.value;S.filters.inventory.page=1;render();break;case'inventory-retry':Inventory.loadIndex(true);render();break;case'inventory-retry-location':Inventory.loadLocation(el.dataset.id,true);render();break;case'nav':if(replay.isActive()){pendingNativeNavigation={page:el.dataset.page,direction:el.dataset.direction};command({action:'navigate',page:el.dataset.page},true);break;}if(el.dataset.direction)S.filters.orders.direction=el.dataset.direction;navigate(el.dataset.page);command({action:'navigate',page:el.dataset.page},true);break;case'back':back();break;case'overview':command({action:'overview'});break;case'zoomIn':case'zoomOut':command({action:a});break;case'device':selectDevice(el.dataset.id);break;case'focus':command({action:'focus',id:el.dataset.id});break;case'material':open({kind:'material-demo',id:'SKU2038'});break;case'order':open({kind:'order',id:el.dataset.id});break;case'alert':open({kind:'alert',id:el.dataset.id});break;case'demo-bin':S.filters.inventoryDemo.bin=Number(el.dataset.id);render();break;case'page':{
 const scope=el.dataset.scope;
 S.filters[scope].page=Number(el.dataset.value);
 if(liveWarehouse && scope==='devices')render();
 else{saveScroll();S.scroll[viewKey()]=0;render(!(liveWarehouse&&scope==='inventory'),true);}
 break;
}case'tab':
 if(liveWarehouse && (el.dataset.key==='devices.facility' && el.dataset.value===String(S.filters.devices.facility) || el.dataset.key==='deviceTab' && el.dataset.value===S.deviceTab))break;
 setNested(el.dataset.key,el.dataset.value);if(el.dataset.key==='settings.density')sendSceneSettings('poiDensity');if(el.dataset.key==='devices.view'){S.filters.devices.query='';S.filters.devices.status='all';S.filters.devices.type='all';}if(el.dataset.key==='devices.facility'){S.filters.devices.status='all';S.filters.devices.type='all';}render(true);break;case'filter-exception':S.filters.orders.status='exception';S.filters.orders.page=1;render();break;case'reset':{const scope=el.dataset.scope,defaults=scope==='inventoryDemo'?{query:'',bin:12,state:'all'}:M.createState().filters[scope];const view=S.filters[scope].view;Object.assign(S.filters[scope],defaults);if(scope==='devices')S.filters[scope].view=view||'ledger';render();break;}case'ack':{const alert=M.alerts.find(a=>a.id===el.dataset.id);if(alert)alert.acknowledged=true;render();toast('告警已确认，恢复状态仍为“未恢复”。');break;}case'material-trace':case'device-trace':if(!ghsScene){navigate('trace');break;}replay.leave('打开订单追溯查询',()=>{traceSource='local';replay.resetQuery();navigate('trace');});break;case'preset':if(replay.isActive()){command({action:'preset',value:el.dataset.value});break;}S.settings.preset=el.dataset.value;command({action:'preset',value:el.dataset.value});render();break;case'toggle':if(['building','racks','equipment','pois'].includes(el.dataset.key)){S.settings[el.dataset.key]=!S.settings[el.dataset.key];sendSceneSettings('layers');render();}break;case'open-warehouse':command({action:'openWarehouse'});break;case'settings-reset':cancelCapacity();{const roof={roofClosed:S.settings.roofClosed,roofOpening:S.settings.roofOpening,roofClosing:S.settings.roofClosing,inventoryMode:S.settings.inventoryMode},preset=S.settings.preset;Object.assign(S.settings,M.createState().settings,roof,{preset});}command({action:'settingsReset',sequence:++settingsSequence},true);render();toast('已恢复默认显示，当前视角和屋顶状态保持不变。');break;case'photo':openPhoto(el.dataset.type,el.dataset.id);break;case'close-photo':closePhoto();break;}});
let composingSearch=null;
function applySearchInput(input){
  const scope=input.dataset.search;if(!scope)return;
  if(S.filters[scope].query===input.value)return;
  S.filters[scope].query=input.value;
  S.filters[scope].page=1;
  const pos=input.selectionStart,scroll=main.scrollTop;render();
  const restored=document.querySelector('[data-search="'+scope+'"]');
  if(restored){restored.focus();try{restored.setSelectionRange(pos,pos);}catch(e){}}
  main.scrollTop=scroll;
}
// Keep the same editable element throughout IME composition. Rebuilding the
// page for each provisional syllable cancels the operating system candidate UI.
document.addEventListener('compositionstart',event=>{if(event.target.dataset.search)composingSearch=event.target;});
document.addEventListener('compositionend',event=>{if(event.target===composingSearch){composingSearch=null;applySearchInput(event.target);}});
document.addEventListener('input',event=>{if(event.target.dataset.businessField){business?.input(event.target.dataset.businessField,event.target.value);return;}if(event.target.dataset.capacity){editCapacity(event.target);return;}if(event.isComposing||event.target===composingSearch)return;applySearchInput(event.target);});
document.addEventListener('change',event=>{if(event.target.dataset.businessField){business?.input(event.target.dataset.businessField,event.target.value);return;}if(event.target.dataset.capacity){editCapacity(event.target,true);return;}if(!event.target.dataset.filter)return;setNested(event.target.dataset.filter,event.target.value);render();});
function openPhoto(type,id){
 if(liveWarehouse && /(?:^|[?&])devicePreviewHost=viewport(?:&|$)/.test(window.location?.search||'') && command({action:'devicePreviewOpen',id,type},true))return;
 const modal=document.getElementById('modal'),label=M.typeNames[type]||'设备';
 previousFocus=document.activeElement;
 if(liveWarehouse){
  modal.classList.add('live-model');
  modal.innerHTML='<section class="device-preview-dialog"><header><h2>'+esc(id+' · '+label)+'</h2><button data-action="close-photo" aria-label="关闭预览">'+icon('close')+'</button></header><img src="'+scenePhoto(type)+'" alt="'+esc(id+' · '+label)+'"></section>';
 }else modal.innerHTML='<div class="model-preview-head"><h2>设备模型</h2><button class="close" data-action="close-photo" aria-label="关闭预览">'+icon('close')+'</button></div><figure><img src="'+(liveWarehouse?scenePhoto(type):photo(type))+'" alt="'+esc(id+' · '+label)+'"><figcaption>'+esc(id+' · '+label)+'</figcaption></figure><dl>'+kv('场景编号',id)+kv('模型类型',label)+'</dl>';
 modal.hidden=false;modal.querySelector('button').focus();
}
function closePhoto(){document.getElementById('modal').hidden=true;if(previousFocus&&previousFocus.isConnected)previousFocus.focus();}
document.addEventListener('keydown',e=>{if(e.defaultPrevented)return;const modal=document.getElementById('modal');if(e.key==='Escape'){if(!modal.hidden){closePhoto();e.stopPropagation();}else if(S.detail){if(window.ue&&window.ue.twin)command({action:'clear'},true);else back();e.stopPropagation();}}if(e.key==='Tab'&&!modal.hidden){e.preventDefault();modal.querySelector('button').focus();}});
function sceneDevice(row){
 return row.live&&!row.demo?row:{...row,status:'unknown',available:false,live:false,demo:false,progress:null,value:'',taskId:'',metric:''};
}
function normalizePendingSnapshot(){
  if(!snapshotDirty)return;
  prepared=M.prepareSnapshot(liveWarehouse?{
   equipment:(snapshot.equipment||[]).map(sceneDevice),
   facilities:(snapshot.facilities||[]).map(sceneDevice)
  }:snapshot);snapshotDirty=false;++performanceCounts.normalizedSnapshots;
}
function updateSceneDetailRecords(selection){
  if(!selection||!selection.id||selection.kind==='device')return;
  const matches=detail=>detail&&detail.kind===selection.kind&&detail.id===selection.id&&(detail.instanceIndex??null)===(selection.instanceIndex??null);
  // Native messages carry a full record. Replacing it removes optional fields
  // absent from the new snapshot, including details temporarily in the Back stack.
  if(matches(S.detail))S.detail=Object.assign({},selection);
  S.stack.forEach(frame=>{if(matches(frame.detail))frame.detail=Object.assign({},selection);});
}
function connectLiveInventory(){
 if(!liveWarehouse||liveConnected||!Inventory||!window.GHSLiveInventory)return;
 liveConnected=true;
 Inventory.setLiveClient(window.GHSLiveInventory);
 window.GHSLiveInventory.subscribeSceneSync(updateSceneInventoryText);
 window.GHSLiveInventory.startSceneSync();
}
function preloadHiddenPage(){
 if(liveConnected)Inventory.preloadView(S.page,S.detail,S.filters.inventory);
}
function receiveSnapshot(value){
  let next=value;if(typeof next==='string'){try{next=JSON.parse(next);}catch(e){return;}}
  if(!next||typeof next!=='object')return;
  ++performanceCounts.receivedSnapshots;snapshot=next;snapshotDirty=true;
  if(panelVisible){connectLiveInventory();normalizePendingSnapshot();}else ++performanceCounts.hiddenSnapshots;
  const selection=replay.isActive()?null:next.selection;
  updateSceneDetailRecords(selection);
  const key=selection&&selection.id?selection.kind+':'+selection.id+':'+(selection.instanceIndex??''):'';
  if(key&&key!==selectionKey){
    selectionKey=key;
    if(!(S.detail&&S.detail.kind==='device'&&selection.kind==='device'&&S.detail.id===selection.id)){
      open(selection.kind==='device'?{kind:'device',id:selection.id}:Object.assign({},selection));
      // Connecting publishes inventory state immediately. The hidden drawer must already target this pick.
      if(!panelVisible)connectLiveInventory();
      return;
    }
  }else if(!key)selectionKey='';
  if(!panelVisible){connectLiveInventory();preloadHiddenPage();return;}
  if(transitionPhase!=='idle'){deferredRender=true;return;}
  if(refreshHeldByControl()){pendingFocusRefresh=true;return;}
  if(contentDependency()===renderedDependency){++performanceCounts.skippedRenders;return;}
  render();
}
window.twinReceive=receiveSnapshot;
function refreshCurrentInventory(){
 if(!liveConnected||document.hidden)return;
 if(S.detail){
  if(Inventory.isFloorSelection(S.detail))Inventory.revalidateVisible('floor');
  else if(S.detail.kind==='inventory-location'||S.detail.inventory?.mappingStatus==='mapped')
   Inventory.revalidateVisible('detail');
 }else if(S.page==='overview')Inventory.revalidateVisible('overview');
 else if(S.page==='inventory')Inventory.revalidateVisible('list');
}
if(liveWarehouse){
 setInterval(refreshCurrentInventory,60000);
 window.addEventListener('pagehide',()=>window.GHSLiveInventory?.stopSceneSync());
 window.addEventListener('pageshow',()=>{if(liveConnected)window.GHSLiveInventory.startSceneSync();});
}

// Reading an explanation owns its DOM just like editing a control. Keep the
// latest normalized snapshot until the explanation closes or control loses focus.
function refreshHeldByControl(){const active=document.activeElement;return Dropdown.isOpen()||active&&(active.tagName==='INPUT'&&active.type!=='radio'||active.tagName==='SELECT'||active.dataset&&active.dataset.filter);}
function refreshAfterControlBlur(){if(!pendingFocusRefresh)return;setTimeout(()=>{
  if(!pendingFocusRefresh||refreshHeldByControl())return;
  pendingFocusRefresh=false;if(panelVisible)render();
},0);}
document.addEventListener('focusout',refreshAfterControlBlur);
document.addEventListener('twin-dropdown-close',refreshAfterControlBlur);
window.twinSetVisibility=function(value,initialSnapshotFollows=false){
  const visible=!!value;if(visible===panelVisible){if(!initialSnapshotFollows)connectLiveInventory();return;}
  if(window.TwinMotion)window.TwinMotion.setVisibility(visible);
  if(!visible){
    saveScroll();Dropdown.close(false);hiddenRestore=transitionPhase==='out'?restoreNext:false;panelVisible=false;
    clearTimeout(transitionTimer);clearTimeout(reportTimer);++transitionSerial;
    transitionPhase='idle';deferredRender=false;main.removeAttribute('aria-busy');
    if(window.TwinMotion)window.TwinMotion.setTransitioning(false);
    page.classList.remove('page-leave','page-enter-start','page-enter');
    if(!initialSnapshotFollows){connectLiveInventory();preloadHiddenPage();}
    return;
  }
  panelVisible=true;connectLiveInventory();normalizePendingSnapshot();pendingFocusRefresh=false;
  const restore=hiddenRestore||displayedKey!==viewKey();hiddenRestore=false;
  render(false,restore);updateSceneInventoryText();recordTransitionPhase();
};
window.twinSetDiagnostics=function(value){
  const enabled=!!value;if(enabled===diagnosticsEnabled)return;
  diagnosticsEnabled=enabled;clearTimeout(reportTimer);
  if(enabled){recordTransitionPhase();scheduleReport();}else recentPhases.length=0;
};
window.twinGetPerformance=function(){return Object.assign({},performanceCounts,{visible:panelVisible,diagnostics:diagnosticsEnabled});};

function report(){
  if(!diagnosticsEnabled||!panelVisible)return;
  const actions=document.querySelector('.device-actions'),bounds=actions?actions.getBoundingClientRect():null;
  const tolerance=1,visual=window.visualViewport;
  const actionBounds=bounds?{left:bounds.left,top:bounds.top,right:bounds.right,bottom:bounds.bottom,width:bounds.width,height:bounds.height}:null;
  // The root scroll width includes at least the CEF viewport, even when its
  // authored design width is smaller and transformed to fill that viewport.
  const designViewport=window.TwinViewport?window.TwinViewport.getState():{width:innerWidth,height:innerHeight,zoom:1};
  const viewport={design:designViewport,width:innerWidth,height:innerHeight,clientWidth:document.documentElement.clientWidth,clientHeight:document.documentElement.clientHeight,devicePixelRatio:window.devicePixelRatio||1,visual:visual?{width:visual.width,height:visual.height,scale:visual.scale,offsetLeft:visual.offsetLeft,offsetTop:visual.offsetTop}:null};
  // Chromium rounds innerWidth/Height to integers while DOMRects retain fractional
  // CSS pixels at Windows 150% scaling. Only the visibility predicate tolerates 1px;
  // raw rectangles, strict visibility and each scroll extent remain in the report.
  command({action:'report',page:S.page==='scene'?'settings':S.page,detail:S.detail?{kind:S.detail.kind,id:S.detail.id}:null,equipmentCount:prepared.equipment.length,facilityCount:prepared.facilities.length,width:innerWidth,height:innerHeight,viewport,transition:{phase:transitionPhase,durationMs:motionPreference&&motionPreference.matches?0:220,displayedView:displayedKey,recentPhases:recentPhases.slice()},detailActionBounds:actionBounds,visibilityToleranceCssPx:tolerance,detailActionsStrictlyVisible:bounds?bounds.left>=0&&bounds.top>=0&&bounds.right<=innerWidth&&bounds.bottom<=innerHeight:null,detailActionsVisible:bounds?bounds.left>=-tolerance&&bounds.top>=-tolerance&&bounds.right<=innerWidth+tolerance&&bounds.bottom<=innerHeight+tolerance:null,overflow:document.documentElement.scrollWidth>Math.max(designViewport.width,document.documentElement.clientWidth)+tolerance||main.scrollWidth>main.clientWidth||nav.scrollWidth>nav.clientWidth,scrollExtents:{document:document.documentElement.scrollWidth,main:main.scrollWidth,mainClient:main.clientWidth,navigation:nav.scrollWidth,navigationClient:nav.clientWidth},imageFailures:Array.from(document.images).filter(i=>i.complete&&!i.naturalWidth).map(i=>i.getAttribute('src')),charts:document.querySelectorAll('[data-motion-chart]').length,motion:window.TwinMotion?window.TwinMotion.diagnostics():null,sceneControls:S.settings,business:{sourceMode:liveConnected&&usesInventoryData()?'inventory-api':liveWarehouse?'warehouse-api':B.source.mode,live:!!(liveConnected&&usesInventoryData()),warehouseCode:liveWarehouse?window.GHSLiveInventory.warehouseCode:B.warehouse.code,deviceView:S.filters.devices.view,visibleText:String(window.TwinMotion?window.TwinMotion.text(page):(page.innerText||page.textContent||'')).slice(0,6000),inventorySampleRows:document.querySelectorAll('[data-inventory-sample]').length,ledgerSampleRows:document.querySelectorAll('[data-ledger-sample]').length,unverifiedSections:document.querySelectorAll('[data-unverified]').length},performance:window.twinGetPerformance()},true);
}
window.twinNavigate=function(p){if(pendingNativeNavigation&&pendingNativeNavigation.page===p){if(pendingNativeNavigation.direction)S.filters.orders.direction=pendingNativeNavigation.direction;pendingNativeNavigation=null;}navigate(p);};window.twinBack=back;window.twinState=S;
// Clearing a scene pick closes the entire detail stack; ordinary Back still
// walks that stack. This is a native notification and must not echo a clear command.
window.twinClearSelection=function(){if(!S.detail&&!S.stack.length)return;saveScroll();M.navigate(S,S.page);render(true,true);};
// Explicit scene picks differ from periodic telemetry refreshes: re-picking an
// object must reopen it even when its identity did not change since the last snapshot.
window.twinSelect=function(value){selectionKey='';window.twinReceive(value);};
window.twinFilterType=function(type){S.filters.devices.view='scene';S.filters.devices.facility=type==='charger';S.filters.devices.type=type==='charger'?'all':type;S.filters.devices.query='';S.filters.devices.status='all';S.filters.devices.page=1;navigate('devices');};
window.twinSearch=function(text){
  const query=String(text||'').trim(),key=query.toLowerCase();
  if(!liveWarehouse&&['sku2038','电机安装支架','bh-m8','b20261018',D.material.pallet.toLowerCase()].includes(key)){
    Object.assign(S.filters.inventoryDemo,{query:'',bin:12,state:'all'});
    navigate('inventory');open({kind:'material-demo',id:'SKU2038'});return;
  }
  if(!liveWarehouse&&(key==='a-03'||key==='a-03-12')){
    Object.assign(S.filters.inventoryDemo,{query:'',bin:12,state:'all'});navigate('inventory');return;
  }
  if(!liveWarehouse&&B.forklifts.samples.some(r=>String(r.id)===query||r.code.toLowerCase()===key)){S.filters.devices.view='ledger';S.filters.devices.query=query;navigate('devices');return;}
  if(Inventory&&((liveWarehouse&&/^ghs-/i.test(query))||Inventory.hasLocation(query)||/^GHS-(?:R\d|SR-|TMP-|G-|DG-|T-|MOVE|WALL|HL|DOCK|TEMP)/i.test(query)||/^\d{7,}$/.test(query))){Object.assign(S.filters.inventory,{query,state:'all',page:1});navigate('inventory');return;}
  if(!liveWarehouse&&B.inventory.samples.some(r=>String(r.id)===query)){S.filters.inventory.query=query;navigate('inventory');return;}
  S.filters.devices.view='scene';S.filters.devices.query=query;S.filters.devices.type='all';S.filters.devices.status='all';S.filters.devices.facility=/^CH-/i.test(query);S.filters.devices.page=1;navigate('devices');
};
if(window.TwinStartup){window.TwinStartup.whenReady(()=>{if(!liveWarehouse&&window.TwinMotion)window.TwinMotion.prepareView(page,'devices',forkliftLedger());render(false,true);});document.addEventListener('twin-ui-presented',scheduleReport);}else render();
command({action:'ready'},true);command({action:'replayReady'},true);let attempts=0;const readyTimer=setInterval(()=>{if(snapshot||++attempts>20){clearInterval(readyTimer);return;}command({action:'ready'},true);},500);
})();


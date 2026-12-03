(function(root){
'use strict';

function render(options,{esc,num,beijing,overviewGlyph,locationGlyph,invAction,kv}){
 const {state,code,locationId,sequence,palletCount,location,error}=options;
 const loading=state==='loading';
 const statuses={loading:['loading','正在读取'],ready:['verified','读取成功'],error:['alert','读取失败']};
 const [statusIcon,statusLabel]=statuses[state];
 const badge='<span class="floor-read-state" role="status">'+overviewGlyph(statusIcon)+statusLabel+'</span>';
 const title='<header class="floor-heading"><h1>地堆区库存</h1>'+badge+invAction('返回','back')+'</header>';
 const position='<section class="floor-card floor-position"><div class="floor-code"><span class="floor-icon">'+locationGlyph('layers')+'</span>'+
  '<div><h2>'+esc(code)+'</h2><p>选中托位</p></div></div>'+
  '<div class="floor-positions">'+kv('本托序号',sequence)+kv('区内托位数',palletCount)+'</div>'+
  '<div class="floor-scope">'+kv('库存范围','全区合计')+kv('单托明细','未提供')+'</div></section>';
 const wrap=body=>'<div class="inv-board loc-record loc-floor floor-inventory" data-read-state="'+state+'">'+title+position+body+'</div>';
 if(state==='error'){
  return wrap('<section class="floor-card floor-error"><span class="floor-icon">'+overviewGlyph('cloudOff')+'</span>'+
   '<h2>全区库存读取失败</h2><p title="'+esc(error||'')+'">暂时无法取得该地堆区的库存汇总和明细。</p>'+
   '<button type="button" class="floor-retry" data-action="inventory-floor-retry">'+overviewGlyph('retry')+'重新读取</button></section>');
 }
 const bone=type=>'<i class="floor-placeholder floor-placeholder-'+type+'" aria-hidden="true"></i>';
 const totals=location?.totals||{};
 const metric=(label,quantity,type)=>'<div><span>'+label+'</span>'+(loading?bone(type):'<strong>'+num(quantity)+'</strong>')+'</div>';
 const updated=location?.updatedAtMax;
 const time=updated?beijing(updated).replace(/^(\d{4})\.(\d{2})\.(\d{2})/,'$1-$2-$3').replace(' 北京时间',''):'—';
 const meta=(label,value,type)=>loading?'<div class="inventory-field"><span>'+label+'</span>'+bone(type)+'</div>':kv(label,value);
 const stock='<section class="floor-card floor-stock"><h2>全区库存</h2><div class="floor-quantities">'+
  metric('库存总量（件）',totals.quantity,'quantity')+metric('可用数量（件）',totals.availableQuantity,'available')+'</div><div class="floor-stock-meta">'+
  meta('库位 ID',location?.id||locationId,'location')+meta('更新时间',time,'time')+'</div></section>';
 const box='<span class="floor-item-icon">'+locationGlyph('box')+'</span>';
 const items=location?.items||[];
 const countLabel=loading?bone('count'):esc(num(location.skuCount)+' 个 SKU · '+num(location.recordCount)+' 条记录');
 function itemRow(item){
  return '<details class="floor-item"><summary>'+box+'<span class="floor-item-id"><strong>'+esc(item.sku||'—')+'</strong><small>记录 '+esc(item.id)+'</small></span>'+
   '<b>'+num(item.quantity)+' 件</b></summary><div class="floor-item-extra">'+
   kv('可用 / 件',num(item.availableQuantity))+kv('已分配 / 件',num(item.allocationQuantity))+kv('冻结 / 件',num(item.freezeQuantity))+
   kv('待移入 / 件',num(item.waitMoveInQuantity))+kv('待移出 / 件',num(item.waitMoveOutQuantity))+kv('更新时间',item.updatedAt)+'</div></details>';
 }
 let records;
 if(loading){
  records='<div class="floor-item-wait" aria-hidden="true">'+box+'<div>'+bone('sku')+bone('record')+'</div>'+bone('item-quantity')+'</div>';
 }else{
  records=items.length?items.map(itemRow).join(''):'<p class="floor-empty">'+(location.state==='empty'?'本次查询全区无库存记录。':'本次查询无 SKU 明细。')+'</p>';
 }
 const contents='<section class="floor-card floor-items"><header><h2>库存明细</h2><span>'+countLabel+'</span></header>'+records+'</section>';
 return wrap(stock+contents);
}
root.TwinFloorInventory={render};
})(typeof window!=='undefined'?window:globalThis);

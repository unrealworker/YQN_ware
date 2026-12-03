(function(root){
'use strict';

function render(result,helpers){
 const {esc,kv,beijing,invCard,pendingTag,watermarkRow,overviewGlyph,summarySource,wrap,placeholder}=helpers;
 const parts=result?.parts||{},live=parts.healthLive,ready=parts.healthReady;
 const states={ready:'读取成功',loading:'正在读取',error:'读取失败'};
 const status=part=>part?.data?'ready':part?.error?'error':'loading';
 function badge(state){
  const icon=overviewGlyph({ready:'verified',loading:'loading',error:'alert'}[state]);
  return '<span class="wh-health-badge" data-read-state="'+state+'" role="status">'+icon+states[state]+'</span>';
 }
 function fields(op){
  if(op==='healthLive'){
   const app=live?.data?.status,source=live?.data?.source_mode||ready?.data?.source_mode;
   return kv('应用状态',app==='ok'?'正常':app)+kv('来源模式',source?String(source).toUpperCase():null);
  }
  const online=ready?.data?.query_source_ready,config=ready?.data?.apollo_config_loaded;
  const onlineRow=online===false?'<div class="inventory-field"><span>在线按单查询</span>'+pendingTag('未就绪')+'</div>':kv('在线按单查询',online===true?'就绪':null);
  return onlineRow+kv('配置加载',config===true?'已加载':config===false?'未加载':null);
 }
 function block(op,title,labels){
  const part=parts[op],state=status(part);
  let content;
  if(state==='error'){
   content='<p class="wh-health-error" title="'+esc(part.error)+'">本次未能获取'+title+'。</p>'+
    '<button type="button" class="wh-health-retry" data-action="warehouse-check-retry" data-id="'+op+'" aria-label="重新读取'+title+'">'+overviewGlyph('retry')+'重新读取</button>';
  }else if(state==='loading'){
   content='<div class="wh-health-fields" aria-busy="true">'+labels.map((label,index)=>'<div class="inventory-field"><span>'+label+'</span>'+placeholder(index?105:91)+'</div>').join('')+'</div>';
  }else content='<div class="wh-health-fields">'+fields(op)+'</div>';
  return invCard(title,content,badge(state),'wh-health-card');
 }
 const readTimes=[live,ready].filter(part=>part?.data&&Number.isFinite(Date.parse(part.readAt))).map(part=>part.readAt);
 const newest=readTimes.sort((a,b)=>Date.parse(b)-Date.parse(a))[0];
 const footer=newest?'<p class="wh-health-time">接口读取　'+esc(beijing(newest).replace(/(:\d{2}):\d{2}(?= 北京时间$)/,'$1'))+'</p>':
  [live,ready].some(part=>status(part)==='loading')?'<div class="wh-health-time wh-health-time-loading" aria-hidden="true">'+placeholder(180)+'</div>':'';
 return wrap(block('healthLive','服务状态',['应用状态','来源模式'])+block('healthReady','数据源状态',['在线按单查询','配置加载'])+
  invCard('库存时效',watermarkRow(summarySource?.completeThrough),'','wh-health-freshness')+footer);
}
root.TwinWarehouseHealth={render};
})(typeof window!=='undefined'?window:globalThis);

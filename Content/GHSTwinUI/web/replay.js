(function(){
'use strict';
const C=window.TwinReplayCore;
const esc=v=>String(v==null?'':v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const icons={play:'M8 5l11 7-11 7z',pause:'M8 5v14M16 5v14',clock:'M12 7v5l3 2M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0',truck:'M2 6h12v11H2zM14 10h4l4 4v3h-8M7 18a2 2 0 1 1-4 0 2 2 0 0 1 4 0M21 18a2 2 0 1 1-4 0 2 2 0 0 1 4 0',forklift:'M3 8h8v10H3zM5 8V4h4v4M15 3v16h6M17 3v13h4M7 19a2 2 0 1 1-4 0 2 2 0 0 1 4 0M13 19a2 2 0 1 1-4 0 2 2 0 0 1 4 0',check:'m5 12 4 4L19 6'};
icons.calendar='M3 7h18v14H3zM3 11h18M7 3v6M17 3v6M7 15h2M13 15h2';
icons.search='M15 15l6 6M18 10a8 8 0 1 1-16 0 8 8 0 0 1 16 0';
icons.exit='M10 3H5a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h5 M13 7l5 5-5 5 M8 12h11';
icons.restart='M3 4v6h6 M3.7 9a9 9 0 1 1-.1 6';
icons.locate='M12 2v3 M12 19v3 M2 12h3 M19 12h3 M19 12a7 7 0 1 1-14 0 7 7 0 0 1 14 0 M14.5 12a2.5 2.5 0 1 1-5 0 2.5 2.5 0 0 1 5 0';
icons.checkCircle='M22 12a10 10 0 1 1-20 0 10 10 0 0 1 20 0 M7 12l3.5 3.5L17 9';
const icon=name=>'<svg viewBox="0 0 24 24" aria-hidden="true"><path d="'+(icons[name]||icons.clock)+'"/></svg>';
const button=(label,action,extra='',primary=false)=>'<button type="button" class="replay-btn'+(primary?' primary':'')+'" data-replay-action="'+action+'" '+extra+'>'+label+'</button>';
const stateNames={idle:'等待任务',waiting:'等待装车',wait:'等待让行',moving:'前往取货',pickup:'正在取货',picking:'正在取货',carrying:'载货行驶',loaded:'载货行驶',unload:'正在卸货',unloading:'正在卸货',return:'空载返回',returning:'空载返回',fault:'车辆故障',failure:'车辆故障',recovered:'已恢复',loading:'等待装载',departing:'驶离园区',departed:'已离场',closed:'车门已关闭',complete:'作业完成'};
function deviceState(d){return d.visible===false?'已离场':stateNames[d.state]||d.state||'等待任务';}
function deviceTone(d){return /fault|failure|故障/i.test(d.state||'')?'fault':/wait|等待|让行|待命/i.test(d.state||'')?'waiting':'';}
function kind(type){return /truck/i.test(type)?'truck':'forklift';}
function trailDot(d){return kind(d.type)==='forklift'&&d.visible!==false&&d.trailVisible===true?'<i class="replay-trail-dot" style="--replay-trail-color:#356BFA" aria-label="当前任务剩余路线"></i>':'';}
function rangeField(side,label,q,errors){
 const value=q[side],choices=C.localCandidates(value),offset=q[side+'Offset'],error=errors[side];
 const inputId='replay-'+side,errorId=inputId+'-help';
 const ambiguity=choices.length>1?'<label class="replay-offset-label" for="filter-replay-'+side+'Offset">重复时间的 UTC 偏移</label>'+window.TwinDropdown.render('replay.'+side+'Offset',offset,[['','请选择 PDT / PST'],...choices.map(x=>[x.name,x.label])]):'';
 return '<div class="replay-field"><label for="'+inputId+'">'+label+'</label><div class="replay-date-control'+(error?' invalid':'')+'">'+icon('calendar')+'<span class="replay-date-value" aria-hidden="true">'+esc(value.slice(0,16).replace(/-/g,'.').replace('T','　'))+'</span><input id="'+inputId+'" type="datetime-local" step="1" data-replay-field="'+side+'" value="'+esc(value)+'"'+(error?' aria-invalid="true" aria-describedby="'+errorId+'"':'')+'></div>'+ambiguity+'</div>';
}
function renderPanel(ui,selectors=''){
 const s=ui.state,q=ui.query;
 if(s.active||s.preparing)return renderActive(ui);
 const valid=C.validateRange(q.start,q.end,q.startOffset,q.endOffset);
 const offset=valid.startOffset||q.startOffset||'';
 let html='<div class="replay-panel replay-query"><header class="replay-head"><h1>订单追溯</h1></header>';
 if(selectors)html+='<section class="replay-card replay-source">'+selectors+'</section>';
 if(!ui.queried)html+='<section class="replay-card replay-period"><div class="replay-section-title"><h2>选择回放时段</h2><span>至少 1 小时</span></div>'+
  '<div class="replay-zone">仓库当地时间 · 洛杉矶 '+esc(offset)+'</div><div class="replay-range-fields">'+
  rangeField('start','开始时间',q,ui.errors)+rangeField('end','结束时间',q,ui.errors)+'</div>'+
  Object.entries(ui.errors).map(([side,error])=>'<p class="replay-range-error" id="replay-'+esc(side)+'-help" role="alert">'+esc(side==='end'&&valid.duration>0&&valid.duration<3600?'时间范围至少 1 小时，请调整结束时间。':error)+'</p>').join('')+
  '<div class="replay-quick" aria-label="快捷时长">'+[1,2,4].map(h=>button(h+' 小时','duration','data-hours="'+h+'" aria-pressed="'+(valid.ok&&valid.duration===h*3600)+'"')).join('')+'</div>'+
  button(icon('search')+'索引订单','query',valid.ok?'':'disabled',true)+'</section>';
 if(s.error)html+='<div role="alert" class="replay-error-box">'+esc(s.error)+'</div>';
 if(ui.notice)html+='<p role="status" class="replay-notice">'+esc(ui.notice)+'</p>';
 if(ui.queried){
  const orders=C.orders();
  const first=q.start.slice(0,10),last=q.end.slice(0,10);
  const dates=(first===last?first:first+' – '+last).replace(/-/g,'.');
  const zone=valid.startOffset===valid.endOffset?offset:valid.startOffset+' / '+valid.endOffset;
  html+='<section class="replay-selected-period"><div><small>'+esc(dates+' · '+zone)+'</small><strong>'+esc(q.start.slice(11,16)+' – '+q.end.slice(11,16))+'</strong></div>'+button('修改时段','range',ui.pendingOrder?'disabled':'')+'</section>';
  html+='<section class="replay-card replay-results"><div class="replay-section-title"><h2>测试订单</h2><span>'+orders.length+' 个</span></div><div class="replay-order-list">';
  html+=orders.map(o=>'<div class="replay-order"><strong>'+esc(o.id)+'</strong>'+button(ui.pendingOrder===o.id?'正在准备…':'开始回放'+icon('play'),'start','data-id="'+esc(o.id)+'"'+(ui.pendingOrder?' disabled':''))+'</div>').join('');
  html+='</div></section>';
 }
 return html+'</div>';
}
const eventWaveSeconds=12*60;
function rangeText(startUtc,endUtc,includeDate){
 const a=C.dateText(startUtc),b=C.dateText(endUtc);
 const local=value=>value.slice(0,16).replace(/-/g,'.');
 const az=C.offsetLabel(startUtc).split(' ')[0],bz=C.offsetLabel(endUtc).split(' ')[0];
 const dateChanged=a.slice(0,10)!==b.slice(0,10);
 const first=includeDate||dateChanged?local(a):a.slice(11,16);
 const last=dateChanged?local(b):b.slice(11,16);
 return first+(az!==bz?' '+az:'')+' – '+last+' '+bz;
}
function eventRange(s){
 if(s.eventsWindow)return s.eventsWindow;
 const start=Math.max(0,Math.floor(Math.min(s.time,Math.max(0,s.duration-.001))/eventWaveSeconds)*eventWaveSeconds);
 return {start,end:Math.min(s.duration,start+eventWaveSeconds)};
}
function eventTime(utc,seconds){return new Date(Date.parse(utc)+seconds*1000).toISOString();}
function deviceRow(d,s){
 const truck=kind(d.type)==='truck',following=s.followId===d.id,selected=s.selectedId===d.id;
 const title=d.title||(truck?'装卸卡车':'人工叉车');
 const summary=truck?'已装 '+(d.load||0)+' / '+(d.capacity||0)+' 托':d.loaded?'载有托盘':'空载';
 const follow=button(following?'取消跟随':'跟随','follow','data-id="'+esc(following?'':d.id)+'" aria-label="'+esc((following?'取消跟随':'跟随视角')+' · '+title)+'"'+(d.visible===false&&!following?' disabled':''));
 return '<article class="replay-device'+(following?' following':'')+(selected?' selected':'')+'"><button type="button" class="replay-device-pick" data-replay-action="select" data-id="'+esc(d.id)+'" aria-pressed="'+selected+'" title="'+esc(summary)+'"><span class="replay-device-identity"><strong>'+esc(title)+trailDot(d)+'</strong><small>'+esc(d.id)+'</small></span><span class="replay-device-state '+deviceTone(d)+'">'+esc(deviceState(d))+'</span></button>'+follow+'</article>';
}
function deviceGroups(s){
 return [['forklift','人工叉车'],['truck','装卸卡车']].map(([type,title])=>{
  const items=s.devices.filter(d=>kind(d.type)===type);
  if(!items.length)return '';
  return '<section class="replay-device-group"><h2>'+title+'（'+items.length+'）</h2>'+items.map(d=>deviceRow(d,s)).join('')+'</section>';
 }).join('');
}
function eventIsCurrent(s,event){
 return !s.playing&&Math.abs(s.time-event.time)<.002&&(!event.deviceId||event.deviceId===s.selectedId);
}
function renderEvents(s){
 const w=eventRange(s);
 const rows=s.events.filter(e=>e.time>=w.start&&(e.time<w.end||w.end===s.duration&&e.time===w.end)).map(e=>{
  const vehicle=s.devices.find(d=>d.id===e.deviceId);
  const name=vehicle?.title||e.deviceId||'';
  const text=String(e.title||e.text||'');
  const prefix=name+' · ';
  const title=name&&text.startsWith(prefix)?text.slice(prefix.length):text;
  const time=C.dateText(s.startUtc,e.time,false);
  return '<button type="button" class="replay-event '+esc(e.type)+'" data-replay-action="event" data-id="'+esc(e.id)+'" aria-pressed="'+eventIsCurrent(s,e)+'" aria-label="'+esc('定位并暂停 '+time+' '+title)+'"><time>'+time+'</time><span class="replay-event-text"><strong>'+esc(title)+'</strong><small>'+esc(name)+'</small></span><span class="replay-event-target">'+icon('locate')+'</span></button>';
 }).join('');
 const last=s.events[s.events.length-1];
 const more=last&&s.events.length>=100&&w.total>s.events.length&&last.time<w.end;
 const subtitle=rangeText(eventTime(s.startUtc,w.start),eventTime(s.startUtc,w.end),false);
 return '<p class="replay-wave-label">'+esc(subtitle)+(more?' · '+Number(w.total).toLocaleString()+' 个事件':'')+'</p><div class="replay-wave-rows">'+(rows||'<p class="replay-no-events">该时段暂无关键事件。</p>')+(more?button('查看后续','events-next'):'')+'</div><div class="replay-wave-nav">'+button('上一波','wave','data-direction="-1"'+(w.start<=0?' disabled':''))+button('下一波','wave','data-direction="1"'+(w.end>=s.duration?' disabled':''))+'</div>';
}
function renderActive(ui){
 const s=ui.state,events=ui.tab==='events',order=esc(s.orderId||ui.pendingOrder||'测试订单');
 const status=s.preparing?'正在准备回放场景':s.completed?'已完成':s.playing?'正在回放':'已暂停';
 const endButton=button('结束追溯','end');
 const header='<header class="replay-live-head"><h1>订单追溯</h1>'+(s.completed?'':button(icon('exit')+'结束追溯','end'))+'</header>';
 const period=s.startUtc&&s.endUtc?esc(rangeText(s.startUtc,s.endUtc,true)):'';
 const session='<section class="replay-live-session" aria-label="'+status+'"><div><strong>'+order+'</strong><span>测试回放</span></div><time>'+period+'</time></section>';
 let body='';
 if(s.preparing){
  body='<section class="replay-preparing" role="status"><span class="replay-spinner"></span><h2>正在加载设备</h2></section>';
 }else if(s.completed){
  const endLabel=C.dateText(s.endUtc,0,false).slice(0,5)+' '+C.offsetLabel(s.endUtc).split(' ')[0];
  body='<section class="replay-finished"><h2>回放已完成</h2><div class="replay-end-time">'+icon('checkCircle')+'<strong>已到达时段终点</strong><time>'+esc(endLabel)+'</time></div><div class="replay-end-actions">'+button(icon('restart')+'从头回放','restart','',true)+endButton+'</div></section>';
 }else{
  const tabs='<div class="replay-live-tabs" role="tablist" aria-label="回放信息"><button type="button" role="tab" aria-selected="'+(!events)+'" data-replay-action="tab" data-tab="devices">设备（'+s.devices.length+'）</button><button type="button" role="tab" aria-selected="'+events+'" data-replay-action="tab" data-tab="events">关键事件</button></div>';
  body='<section class="replay-live-info">'+tabs+(events?renderEvents(s):deviceGroups(s))+'</section>';
 }
 const error=s.error?'<div class="replay-error-box" role="alert">'+esc(s.error)+'</div>':'';
 return '<div class="replay-panel replay-live'+(s.completed?' is-complete':'')+'">'+header+(s.completed?'<div class="replay-session-card">'+session+'</div>':session)+error+body+'</div>';
}
function createExitDialog(element,choose){
 let signature='',previousFocus=null,submitted=false;
 function submit(choice){
  if(!signature||submitted)return;
  submitted=true;
  if(choose(choice)===false)submitted=false;
 }
 document.addEventListener('click',event=>{
  if(!signature)return;
  const button=event.target.closest('[data-exit-choice]');
  if(!button||!button.dataset.exitChoice)return;
  event.preventDefault();event.stopImmediatePropagation();submit(button.dataset.exitChoice);
 });
 document.addEventListener('keydown',event=>{
  if(!signature)return;
  if(event.key==='Escape')submit('cancel-exit');
  else if(event.key==='Tab'){
   element.classList.add('replay-exit-keyboard');
   const buttons=Array.from(element.querySelectorAll('button'));
   const index=buttons.indexOf(document.activeElement);
   buttons[(index+(event.shiftKey?-1:1)+buttons.length)%buttons.length].focus();
  }else{return;}
  event.preventDefault();event.stopImmediatePropagation();
 });
 return function receiveExit(s){
  if(!s.exitPending){
   if(!signature)return;
   signature='';submitted=false;element.hidden=true;element.innerHTML='';
   if(previousFocus&&previousFocus.isConnected)previousFocus.focus();
   previousFocus=null;return;
  }
  const action=s.exitActionLabel||'停止并恢复场景';
  const prefix='停止并前往';
  const destination=action.startsWith(prefix)?action.slice(prefix.length):'';
  const title=destination?(s.exitTitle||'停止追溯并前往'+destination+'？'):'结束本次追溯？';
  const confirm=destination?action:'结束并恢复场景';
  const next=JSON.stringify([title,confirm]);
  if(next===signature)return;
  if(!signature){previousFocus=document.activeElement;element.classList.remove('replay-exit-keyboard');}
  signature=next;submitted=false;element.hidden=false;
  const copy=destination?'停止后将恢复原场景，并前往'+(destination==='总览'?'仓库总览':destination)+'。':'结束后将恢复原场景，并返回追溯入口。';
  element.innerHTML='<section class="replay-exit-card" role="alertdialog" aria-modal="true" aria-labelledby="replay-exit-title" aria-describedby="replay-exit-copy">'+
   '<h2 id="replay-exit-title">'+esc(title)+'</h2>'+
   '<p id="replay-exit-copy">'+esc(copy)+'<br>选择继续，将恢复此前的播放状态。</p>'+
   '<footer class="replay-exit-actions"><button type="button" data-exit-choice="cancel-exit">继续追溯</button><button type="button" data-exit-choice="confirm-exit">'+esc(confirm)+'</button></footer></section>';
  const first=element.querySelector('button');if(first)first.focus();
 };
}
function install(options){
 let state=C.normalizeState({active:false}),query=C.defaultRange(),errors={},queried=false,pendingOrder='',tab='devices',notice='',lastKey='';
 const changed=()=>options.onChange&&options.onChange();
 const send=p=>options.send(p);
 const guard=C.createLeaveGuard(send,()=>state.active||state.preparing);
 const timeline=C.createTimeline(send,()=>state);
 function view(){return{state,query,errors,queried,pendingOrder,tab,notice}}
 function key(){const s=state;return JSON.stringify([s.active,s.preparing,s.playing,s.completed,s.orderId,s.startUtc,s.endUtc,s.followId,s.selectedId,s.devices.map(d=>[d.id,d.type,d.title,d.state,d.loaded,d.visible,d.trip,d.load,d.capacity,d.trailVisible]),s.events.map(e=>[e.id,e.time,e.deviceId,e.type,e.title]),s.eventsWindow,tab==='events'&&[eventRange(s).start,s.playing?'':s.time],s.error,query,errors,queried,pendingOrder,tab,notice]);}
 function cancelExit(){guard.cancel();send({action:'replayExitCancel'});options.onCancelled&&options.onCancelled();}
 const externalExit=/(?:^|[?&])replayExitHost=viewport(?:&|$)/.test(window.location.search);
 const exitElement=document.getElementById('replay-exit-modal');
 const modal=!externalExit&&exitElement?createExitDialog(exitElement,action=>handle(action)):null;
 function receive(value){const next=C.normalizeState(value);if(!next)return;const was=state;state=next;if(next.eventsWindow&&JSON.stringify(next.eventsWindow)!==JSON.stringify(was.eventsWindow))tab='events';guard.receive(next);if(was.exitPending&&!next.exitPending&&next.active&&options.onCancelled)options.onCancelled();if(next.active||next.preparing||next.error)pendingOrder='';if((next.active||next.preparing)&&!was.active&&!was.preparing&&options.onEnter)options.onEnter();if(was.active&&!next.active&&!next.preparing){queried=false;tab='devices';notice='';}if(modal)modal(state);const k=key();if(k!==lastKey){lastKey=k;changed();}}
 function field(name,value,commit=true){if(!Object.prototype.hasOwnProperty.call(query,name))return;query[name]=value;if(name==='start'||name==='end')query[name+'Offset']='';queried=false;pendingOrder='';errors=commit?C.validateRange(query.start,query.end,query.startOffset,query.endOffset).errors:{};notice='';if(commit)changed();}
 function handle(action,data={}){switch(action){
 case'query':{const result=C.validateRange(query.start,query.end,query.startOffset,query.endOffset);errors=result.errors;queried=result.ok;notice='';changed();break;}
 case'duration':{const r=C.resolve(query.start,query.startOffset);if(r.error){errors={start:r.error};changed();break;}const end=r.choice.ms+Number(data.hours)*3600000;query.end=C.localText(end);query.endOffset=C.localCandidates(query.end).find(c=>c.ms===end).name;errors={};queried=false;changed();break;}
 case'start':{if(pendingOrder||!C.orders().some(o=>o.id===data.id))break;const r=C.validateRange(query.start,query.end,query.startOffset,query.endOffset);errors=r.errors;if(!r.ok){queried=false;changed();break;}pendingOrder=data.id;notice='';const accepted=send({action:'replayStart',orderId:data.id,startUtc:r.startUtc,endUtc:r.endUtc});if(accepted===false){pendingOrder='';notice='网页预览不支持播放。';}changed();break;}
 case'tab':{
  tab=data.tab==='events'?'events':'devices';
  if(tab==='events'&&state.active&&!state.eventsWindow){const w=eventRange(state);send({action:'replayEvents',start:w.start,end:w.end});}
  changed();break;
 }
 case'wave':{
  const w=eventRange(state),back=Number(data.direction)<0;
  if(back?w.start<=0:w.end>=state.duration)break;
  const start=back?Math.max(0,w.start-eventWaveSeconds):w.end;
  const end=back?w.start:Math.min(state.duration,start+eventWaveSeconds);
  send({action:'replayEvents',start,end});break;
 }
 case'event':{const e=state.events.find(x=>x.id===data.id);if(e)timeline.event(e);break;}
 case'events-next':{const w=state.eventsWindow,last=state.events[state.events.length-1];if(w&&last&&last.time<w.end)send({action:'replayEvents',start:last.time+.001,end:w.end});break;}
 case'events-reset':send({action:'replayEvents',reset:true});break;
 case'select':send({action:'replaySelect',id:data.id});break;
 case'follow':send({action:'replayFollow',id:data.id||''});break;
 case'end':send({action:'replayEndRequest'});break;
 case'restart':tab='devices';if(state.eventsWindow)send({action:'replayEvents',reset:true});send({action:'replaySeek',time:0});send({action:'replayPlay'});break;
 case'range':guard.request('重新选择追溯时段',()=>{queried=false;notice='';errors={};changed();});break;
 case'confirm-exit':send({action:'replayExitConfirm'});break;
 case'cancel-exit':cancelExit();break;
 }}
 document.addEventListener('click',e=>{const el=e.target.closest&&e.target.closest('[data-replay-action]');if(!el||!el.dataset.replayAction||el.disabled)return;handle(el.dataset.replayAction,el.dataset);e.preventDefault();e.stopImmediatePropagation();});
 document.addEventListener('input',e=>{if(e.target.dataset&&e.target.dataset.replayField)field(e.target.dataset.replayField,e.target.value,false);});
 document.addEventListener('change',e=>{if(e.target.dataset&&e.target.dataset.replayField)field(e.target.dataset.replayField,e.target.value,true);if(e.target.dataset&&String(e.target.dataset.filter||'').startsWith('replay.')){field(e.target.dataset.filter.slice(7),e.target.value,true);e.stopImmediatePropagation();}});
 window.twinReplayReceive=receive;window.twinReplayContinue=token=>guard.continue(token);
 const api={view,key,receive,field,handle,isActive:()=>state.active||state.preparing,leave:(title,run)=>guard.request(title,run),cancelExit,render:selectors=>renderPanel(view(),selectors),resetQuery(){queried=false;notice='';errors={};pendingOrder='';},guard};window.twinReplayUI=api;return api;
}
window.TwinReplay={install,renderPanel,createExitDialog,esc,icon};
})();

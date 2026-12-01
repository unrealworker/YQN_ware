(function(){
'use strict';
const C=window.TwinReplayCore;
const esc=v=>String(v==null?'':v).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const icons={play:'M8 5l11 7-11 7z',pause:'M8 5v14M16 5v14',clock:'M12 7v5l3 2M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0',truck:'M2 6h12v11H2zM14 10h4l4 4v3h-8M7 18a2 2 0 1 1-4 0 2 2 0 0 1 4 0M21 18a2 2 0 1 1-4 0 2 2 0 0 1 4 0',forklift:'M3 8h8v10H3zM5 8V4h4v4M15 3v16h6M17 3v13h4M7 19a2 2 0 1 1-4 0 2 2 0 0 1 4 0M13 19a2 2 0 1 1-4 0 2 2 0 0 1 4 0',check:'m5 12 4 4L19 6'};
const icon=name=>'<svg viewBox="0 0 24 24" aria-hidden="true"><path d="'+(icons[name]||icons.clock)+'"/></svg>';
const button=(label,action,extra='',primary=false)=>'<button type="button" class="replay-btn'+(primary?' primary':'')+'" data-replay-action="'+action+'" '+extra+'>'+label+'</button>';
const flag='<span class="replay-test">测试回放</span>';
const stateNames={idle:'等待任务',waiting:'等待装车',wait:'等待让行',moving:'前往取货',pickup:'正在取货',picking:'正在取货',carrying:'载货行驶',loaded:'载货行驶',unload:'正在卸货',unloading:'正在卸货',return:'空载返回',returning:'空载返回',fault:'车辆故障',failure:'车辆故障',recovered:'已恢复',loading:'等待装载',departing:'驶离园区',departed:'已离场',closed:'车门已关闭',complete:'作业完成'};
function deviceState(d){return d.visible===false?'已离场':stateNames[d.state]||d.state||'等待任务';}
function deviceTone(d){return /fault|failure|故障/i.test(d.state||'')?'fault':/wait|等待|让行|待命/i.test(d.state||'')?'waiting':'';}
function kind(type){return /truck/i.test(type)?'truck':'forklift';}
function trailDot(d){return kind(d.type)==='forklift'&&d.visible!==false&&d.trailVisible===true?'<i class="replay-trail-dot" style="--replay-trail-color:#356BFA" aria-label="当前任务剩余路线"></i>':'';}
function rangeField(side,label,q,errors){
 const value=q[side],choices=C.localCandidates(value),offset=q[side+'Offset'],error=errors[side];
 const inputId='replay-'+side,errorId=inputId+'-help';
 const ambiguity=choices.length>1?'<label class="replay-offset-label" for="filter-replay-'+side+'Offset">重复时间的 UTC 偏移</label>'+window.TwinDropdown.render('replay.'+side+'Offset',offset,[['','请选择 PDT / PST'],...choices.map(x=>[x.name,x.label])]):'';
 return '<div class="replay-field"><label for="'+inputId+'">'+label+'</label><input id="'+inputId+'" type="datetime-local" step="1" data-replay-field="'+side+'" value="'+esc(value)+'"'+(error?' aria-invalid="true" aria-describedby="'+errorId+'"':'')+'>'+ambiguity+(error?'<small id="'+errorId+'" class="replay-error">'+esc(error)+'</small>':'')+'</div>';
}
function renderPanel(ui){
 const s=ui.state,q=ui.query;
 if(s.active||s.preparing)return renderActive(ui);
 const valid=C.validateRange(q.start,q.end,q.startOffset,q.endOffset);
 let html='<div class="replay-panel"><header class="replay-head"><h1>订单追溯</h1>'+flag+'</header>';
 html+='<section class="replay-card"><div class="replay-section-title"><h2>选择时间段</h2><span>至少 1 小时</span></div><div class="replay-zone">'+icon('clock')+'<span>America/Los_Angeles</span></div>'+rangeField('start','开始时间',q,ui.errors)+rangeField('end','结束时间',q,ui.errors);
 html+='<div class="replay-quick" aria-label="快捷时长">'+[1,2,4].map(h=>button(h+' 小时','duration','data-hours="'+h+'" aria-pressed="'+(valid.ok&&valid.duration===h*3600)+'"')).join('')+'</div>'+button('索引订单','query','',true)+'</section>';
 if(s.error)html+='<div role="alert" class="replay-error-box">'+esc(s.error)+'</div>';
 if(ui.notice)html+='<p role="status" class="replay-notice">'+esc(ui.notice)+'</p>';
 if(ui.queried){
  const orders=C.orders();
  html+='<section class="replay-card"><div class="replay-section-title"><h2>测试订单</h2><span>'+orders.length+' 个</span></div><div class="replay-order-list">';
  html+=orders.map(o=>'<div class="replay-order"><strong>'+esc(o.id)+'</strong>'+button(ui.pendingOrder===o.id?'正在准备…':'开始回放','start','data-id="'+esc(o.id)+'"'+(ui.pendingOrder?' disabled':''))+'</div>').join('');
  html+='</div></section>';
 }
 return html+'</div>';
}
function eventWindow(s){const w=s.eventsWindow;if(!w)return '';return '<section class="replay-window"><div class="replay-section-title"><strong>'+Number(w.total||0).toLocaleString()+' 个事件</strong>'+button('返回当前时段','events-reset')+'</div><p>'+C.dateText(s.startUtc,w.start)+'<br>至 '+C.dateText(s.startUtc,w.end)+'</p><small>当前显示 '+s.events.length+' 项</small></section>';}
function eventWindowMore(s){const w=s.eventsWindow,last=s.events[s.events.length-1];return w&&last&&s.events.length>=100&&w.total>s.events.length&&last.time<w.end?button('查看后续','events-next'):'';}
function deviceRow(d,s){
 const type=kind(d.type),selected=s.selectedId===d.id,following=s.followId===d.id;
 const label=d.title||(type==='truck'?'装卸卡车':'人工叉车');
 const cargo=type==='truck'?'已装 '+(d.load||0)+' / '+(d.capacity||0)+' 托':d.loaded?'载有托盘':'空载';
 const follow=button(following?'取消跟随':'跟随视角','follow','data-id="'+esc(following?'':d.id)+'"'+(d.visible===false&&!following?' disabled':''));
 return '<article class="replay-device'+(selected?' selected':'')+'"><button class="replay-device-pick" data-replay-action="select" data-id="'+esc(d.id)+'" aria-label="选择 '+esc(d.id)+'"><span class="replay-device-icon">'+icon(type)+trailDot(d)+'</span><span><strong>'+esc(label)+'</strong><small>'+esc(d.id)+'</small></span><span class="replay-device-state '+deviceTone(d)+'">'+esc(deviceState(d))+'</span></button><div class="replay-device-bottom"><span>'+esc(cargo)+(d.trip?' · 第 '+esc(d.trip)+' 趟':'')+'</span>'+follow+'</div></article>';
}
function eventList(s){
 const events=s.events.map(e=>{
  const vehicle=s.devices.find(d=>d.id===e.deviceId);
  return '<button class="replay-event '+esc(e.type)+'" data-replay-action="event" data-id="'+esc(e.id)+'"><span class="event-dot '+esc(e.type)+'"></span><span><time>'+C.dateText(s.startUtc,e.time)+'</time><strong>'+esc(e.title)+'</strong><small>'+esc(vehicle?.title||e.deviceId)+'</small></span><span class="replay-event-jump">定位 ›</span></button>';
 }).join('');
 return eventWindow(s)+'<div class="replay-event-list">'+(events||'<p class="replay-no-events">该时段暂无关键事件。</p>')+'</div>'+eventWindowMore(s);
}
function renderActive(ui){
 const s=ui.state,events=ui.tab==='events';
 const status=s.preparing?'正在准备回放场景':s.completed?'回放完成':s.playing?'正在回放':'已暂停';
 const offset=C.offsetLabel(s.startUtc),endOffset=C.offsetLabel(s.endUtc);
 const dates='<div class="replay-date-range"><span>'+C.dateText(s.startUtc)+'</span><span>至 '+C.dateText(s.endUtc)+'</span><small>'+esc(offset)+(offset!==endOffset?' → '+esc(endOffset):'')+'</small></div>';
 const header='<header class="replay-head"><h1>订单追溯</h1>'+flag+'</header>';
 const session='<section class="replay-session"><div class="replay-section-title"><strong>'+esc(s.orderId||ui.pendingOrder||'测试订单')+'</strong><span>'+status+'</span></div>'+dates+'</section>';
 const preparing=s.preparing?'<div class="replay-preparing" role="status"><span class="replay-spinner"></span><h2>正在加载设备</h2></div>':'';
 const error=s.error?'<div class="replay-error-box" role="alert">'+esc(s.error)+'</div>':'';
 const complete=s.completed?'<section class="replay-complete">'+icon('check')+'<div><strong>已到达时段终点</strong><p>'+C.dateText(s.endUtc)+'</p></div>'+button('从头回放','restart')+'</section>':'';
 const tabs='<div class="replay-tabs" role="tablist" aria-label="回放信息"><button role="tab" aria-selected="'+(!events)+'" data-replay-action="tab" data-tab="devices">设备 <span>'+s.devices.length+'</span></button><button role="tab" aria-selected="'+events+'" data-replay-action="tab" data-tab="events">关键事件</button></div>';
 const list=events?eventList(s):'<div class="replay-device-list">'+s.devices.map(d=>deviceRow(d,s)).join('')+'</div>';
 const actions='<footer class="replay-footer">'+button('重新选择时段','range')+button('结束追溯','end')+'</footer>';
 return '<div class="replay-panel">'+header+session+preparing+error+complete+'<section class="replay-info">'+tabs+list+'</section>'+actions+'</div>';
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
  const title=s.exitTitle||'停止追溯？';
  const pausedMs=Date.parse(s.startUtc)+s.time*1000;
  const zone=Number.isFinite(pausedMs)?C.offsetLabel(new Date(Math.floor(pausedMs/1000)*1000).toISOString()).split(' ')[0]:'';
  const clock=C.dateText(s.startUtc,s.time,false);
  const next=JSON.stringify([title,action,s.orderId,clock,zone]);
  if(next===signature)return;
  if(!signature){previousFocus=document.activeElement;element.classList.remove('replay-exit-keyboard');}
  signature=next;submitted=false;element.hidden=false;
  const copy='停止后将恢复进入追溯前的场景'+(destination?'，并前往'+destination:'')+'。';
  const recordIcon='<svg aria-hidden="true" viewBox="0 0 24 24"><path d="M12 3a9 9 0 1 1-8.3 5.5M3 4v5h5M12 7v5l3 2"/></svg>';
  element.innerHTML='<section class="replay-exit-card" role="alertdialog" aria-modal="true" aria-labelledby="replay-exit-title" aria-describedby="replay-exit-copy">'+
   '<header class="replay-exit-head"><h2 id="replay-exit-title">'+esc(title)+'</h2><span class="replay-exit-status">'+icon('pause')+'已暂停</span></header>'+
   '<div class="replay-exit-record"><span class="replay-exit-record-icon">'+recordIcon+'</span><strong>'+esc(s.orderId||'—')+'</strong><time>'+esc(clock)+(zone?'&nbsp; '+esc(zone):'')+'</time></div>'+
   '<p id="replay-exit-copy">'+esc(copy)+'<br>继续追溯将恢复原来的播放状态。</p>'+
   '<footer class="replay-exit-actions"><button type="button" data-exit-choice="cancel-exit">继续追溯</button><button type="button" data-exit-choice="confirm-exit">'+esc(action)+'</button></footer></section>';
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
 function key(){const s=state;return JSON.stringify([s.active,s.preparing,s.playing,s.completed,s.orderId,s.startUtc,s.endUtc,s.followId,s.selectedId,s.devices.map(d=>[d.id,d.type,d.title,d.state,d.loaded,d.visible,d.trip,d.load,d.capacity,d.trailVisible]),s.events.map(e=>[e.id,e.time,e.deviceId,e.type,e.title]),s.eventsWindow,s.error,query,errors,queried,pendingOrder,tab,notice]);}
 function cancelExit(){guard.cancel();send({action:'replayExitCancel'});options.onCancelled&&options.onCancelled();}
 const externalExit=/(?:^|[?&])replayExitHost=viewport(?:&|$)/.test(window.location.search);
 const exitElement=document.getElementById('replay-exit-modal');
 const modal=!externalExit&&exitElement?createExitDialog(exitElement,action=>handle(action)):null;
 function receive(value){const next=C.normalizeState(value);if(!next)return;const was=state;state=next;if(next.eventsWindow&&JSON.stringify(next.eventsWindow)!==JSON.stringify(was.eventsWindow))tab='events';guard.receive(next);if(was.exitPending&&!next.exitPending&&next.active&&options.onCancelled)options.onCancelled();if(next.active||next.preparing||next.error)pendingOrder='';if((next.active||next.preparing)&&!was.active&&!was.preparing&&options.onEnter)options.onEnter();if(was.active&&!next.active&&!next.preparing)queried=true;if(modal)modal(state);const k=key();if(k!==lastKey){lastKey=k;changed();}}
 function field(name,value,commit=true){if(!Object.prototype.hasOwnProperty.call(query,name))return;query[name]=value;if(name==='start'||name==='end')query[name+'Offset']='';queried=false;pendingOrder='';errors={};notice='';if(commit)changed();}
 function handle(action,data={}){switch(action){
 case'query':{const result=C.validateRange(query.start,query.end,query.startOffset,query.endOffset);errors=result.errors;queried=result.ok;notice='';changed();break;}
 case'duration':{const r=C.resolve(query.start,query.startOffset);if(r.error){errors={start:r.error};changed();break;}const end=r.choice.ms+Number(data.hours)*3600000;query.end=C.localText(end);query.endOffset=C.localCandidates(query.end).find(c=>c.ms===end).name;errors={};queried=false;changed();break;}
 case'start':{if(pendingOrder||!C.orders().some(o=>o.id===data.id))break;const r=C.validateRange(query.start,query.end,query.startOffset,query.endOffset);errors=r.errors;if(!r.ok){queried=false;changed();break;}pendingOrder=data.id;notice='';const accepted=send({action:'replayStart',orderId:data.id,startUtc:r.startUtc,endUtc:r.endUtc});if(accepted===false){pendingOrder='';notice='网页预览不支持播放。';}changed();break;}
 case'tab':tab=data.tab==='events'?'events':'devices';changed();break;
 case'event':{const e=state.events.find(x=>x.id===data.id);if(e)timeline.event(e);break;}
 case'events-next':{const w=state.eventsWindow,last=state.events[state.events.length-1];if(w&&last&&last.time<w.end)send({action:'replayEvents',start:last.time+.001,end:w.end});break;}
 case'events-reset':send({action:'replayEvents',reset:true});break;
 case'select':send({action:'replaySelect',id:data.id});break;
 case'follow':send({action:'replayFollow',id:data.id||''});break;
 case'end':send({action:'replayEndRequest'});break;
 case'restart':send({action:'replaySeek',time:0});send({action:'replayPlay'});break;
 case'range':guard.request('重新选择追溯时段',()=>{queried=false;notice='';errors={};changed();});break;
 case'confirm-exit':send({action:'replayExitConfirm'});break;
 case'cancel-exit':cancelExit();break;
 }}
 document.addEventListener('click',e=>{const el=e.target.closest&&e.target.closest('[data-replay-action]');if(!el||!el.dataset.replayAction||el.disabled)return;handle(el.dataset.replayAction,el.dataset);e.preventDefault();e.stopImmediatePropagation();});
 document.addEventListener('input',e=>{if(e.target.dataset&&e.target.dataset.replayField)field(e.target.dataset.replayField,e.target.value,false);});
 document.addEventListener('change',e=>{if(e.target.dataset&&e.target.dataset.replayField)field(e.target.dataset.replayField,e.target.value,true);if(e.target.dataset&&String(e.target.dataset.filter||'').startsWith('replay.')){field(e.target.dataset.filter.slice(7),e.target.value,true);e.stopImmediatePropagation();}});
 window.twinReplayReceive=receive;window.twinReplayContinue=token=>guard.continue(token);
 const api={view,key,receive,field,handle,isActive:()=>state.active||state.preparing,leave:(title,run)=>guard.request(title,run),cancelExit,render:()=>renderPanel(view()),resetQuery(){queried=false;notice='';errors={};pendingOrder='';},guard};window.twinReplayUI=api;return api;
}
window.TwinReplay={install,renderPanel,createExitDialog,esc,icon};
})();

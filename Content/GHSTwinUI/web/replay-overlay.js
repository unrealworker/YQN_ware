(function(){
'use strict';
const C=window.TwinReplayCore;
const element=id=>document.getElementById(id);
const slider=element('replay-seek'),card=element('replay-transport');
let state=C.normalizeState({}),markers=[],markerKey='',markerWidth=0;
let nativeWidth=null,visibleWidth=0,layoutMoving=false,zoom=1,start=0;
let tickKey='',clockKey='',zoneKey='',zone='';
const optionKeys={};
function send(payload){
 const bridge=window.ue&&window.ue.twin;
 if(!bridge||typeof bridge.command!=='function')return false;
 try{const p=bridge.command(JSON.stringify(payload));if(p&&p.catch)p.catch(()=>{});return true;}catch(e){return false;}
}
const timeline=C.createTimeline(send,()=>state);
function span(){return state.duration/zoom;}
function limitStart(value){return Math.max(0,Math.min(state.duration-span(),value));}
function dropdown(id,key,value,options,label){
 const signature=JSON.stringify([value,options]);
 if(optionKeys[id]===signature||window.TwinDropdown.isOpen())return;
 optionKeys[id]=signature;element(id).innerHTML=window.TwinDropdown.render(key,value,options);
 element(id).querySelector('button').setAttribute('aria-label',label);
}
function controls(){
 dropdown('replay-rate','replayRate',String(state.rate),[1,2,4,8,16,32,64].map(x=>[String(x),x+'×']),'播放倍率');
 const cameras=[['','自由视角'],...state.devices.filter(d=>d.visible!==false||state.followId===d.id).map(d=>[d.id,d.name||d.id])];
 dropdown('replay-follow','replayFollow',state.followId,cameras,'选择跟随设备');
 element('replay-camera-title').textContent=state.followId?'跟随视角':'全仓视角';
 element('replay-camera').title=state.followId?'返回全仓视角':'定位全仓视角';
}
function minutes(seconds){
 const s=Math.max(0,Math.floor(seconds));return String(Math.floor(s/60)).padStart(2,'0')+':'+String(s%60).padStart(2,'0');
}
function current(time=timeline.time()){
 const key=state.startUtc+'|'+Math.floor(time)+'|'+state.duration;
 if(key!==clockKey){
  clockKey=key;
  const full=C.dateText(state.startUtc,time),date=full.slice(0,10);
  const ms=Date.parse(state.startUtc)+time*1000,utcHour=Math.floor(ms/3600000);
  if(zoneKey!==utcHour){
   zoneKey=utcHour;
   zone=Number.isFinite(ms)?C.offsetLabel(new Date(ms).toISOString()).split(' ')[0]:'';
  }
  element('replay-current').textContent=full.includes(' ')?full.slice(11):'—';
  element('replay-date').textContent=zone?date.replace(/-/g,'.')+'   /   洛杉矶 '+zone:'—';
  element('replay-elapsed').textContent=minutes(time)+' / '+minutes(state.duration);
  slider.setAttribute('aria-valuetext',full);
 }
 const percent=span()?Math.max(0,Math.min(100,(time-start)/span()*100)):0;
 slider.style.setProperty('--replay-progress',percent+'%');
 if(!timeline.isDragging())slider.value=String(time);
}
function scale(){
 slider.min=String(start);slider.max=String(start+span()||1);
 const key=[state.startUtc,start,span()].join('|');
 if(key===tickKey)return;
 tickKey=key;
 const ids=['replay-start-label','replay-tick-1','replay-tick-2','replay-tick-3','replay-end-label'];
 ids.forEach((id,i)=>{
  const offset=start+span()*i/4,stamp=C.dateText(state.startUtc,offset,false);
  element(id).textContent=span()>=240?stamp.slice(0,5):stamp;
  element(id).title=C.dateText(state.startUtc,offset);
 });
 element('replay-zoom-value').textContent=zoom===1?'全程':zoom+'×';
 card.setAttribute('data-zoomed',String(zoom!==1));
}
function renderMarkers(){
 const width=layoutMoving&&markerWidth?markerWidth:(element('replay-markers').clientWidth||1000);
 const source=state.markers.length?state.markers.flatMap(marker=>{
  if(!(marker.count>1) || !Number.isFinite(marker.rangeStart) || !Number.isFinite(marker.rangeEnd))return [marker];
  const details=state.events.filter(e=>e.time>=marker.rangeStart&&e.time<marker.rangeEnd);
  return details.length===marker.count?details:[marker];
 }):state.events;
 const events=source.filter(e=>Number.isFinite(e.time)&&e.time>=start&&e.time<=start+span());
 const key=JSON.stringify([state.startUtc,start,span(),events,width]);
 if(key===markerKey)return;
 markerKey=key;markerWidth=width;
 const relative=events.map(e=>({...e,time:e.time-start,rangeStart:(e.rangeStart??e.time)-start,rangeEnd:(e.rangeEnd??e.time)-start}));
 markers=C.aggregateMarkers(relative,span(),width,Math.max(1,Math.floor(width/12))).map(e=>({...e,time:e.time+start,rangeStart:e.rangeStart+start,rangeEnd:e.rangeEnd+start}));
 const root=element('replay-markers');root.replaceChildren();
 markers.forEach((event,i)=>{
  const b=document.createElement('button');b.type='button';b.className='replay-marker '+(event.type||'');b.dataset.marker=String(i);
  b.style.left=(span()?(event.time-start)/span()*100:0)+'%';
  b.title=C.dateText(state.startUtc,event.time,false)+' · '+event.title+(event.count>1?'（'+event.count+' 个事件）':'');
  b.setAttribute('aria-label',b.title);b.disabled=state.preparing||state.exitPending;root.appendChild(b);
 });
}
function adjustZoom(next,anchor=timeline.time(),fraction=.5){
 if(!state.active||state.preparing||state.exitPending||timeline.isDragging())return;
 zoom=Math.max(1,Math.min(64,next));start=limitStart(anchor-span()*fraction);
 scale();current();renderMarkers();
}
function layout(width,moving){
 if(!Number.isFinite(width)||width<=0)return;
 if(width!==visibleWidth&&window.TwinDropdown.isOpen())window.TwinDropdown.close(false);
 visibleWidth=width;layoutMoving=!!moving;card.style.width=Math.max(0,width-20)+'px';
 document.documentElement.setAttribute('data-replay-wide',String(width>=1080));
 document.documentElement.setAttribute('data-replay-condensed',String(width<=970));
 document.documentElement.setAttribute('data-replay-compact',String(width<=765));
 if(state.active||state.preparing)renderMarkers();
}
function viewportLayout(){
 if(nativeWidth===null)layout(window.TwinViewport?window.TwinViewport.getState().width:window.innerWidth,false);
 else if(state.active||state.preparing)renderMarkers();
}
window.twinReplayLayout=function(width,moving){
 if(!Number.isFinite(width)||width<=0)return;
 nativeWidth=width;layout(width,moving);
};
function receive(value){
 const next=C.normalizeState(value);if(!next)return;
 const reset=!state.active&&!state.preparing||next.startUtc!==state.startUtc||next.duration!==state.duration||next.orderId!==state.orderId;
 const timeChanged=next.time!==state.time;
 state=next;card.hidden=!state.active&&!state.preparing;
 if(card.hidden){timeline.cancel();window.TwinDropdown.close(false);return;}
 if(reset){zoom=1;start=0;}
 const t=timeline.time();
 if(zoom>1&&timeChanged&&!timeline.isDragging()&&(t<start||t>start+span()))start=limitStart(Math.floor(t/span())*span());
 element('replay-status').textContent=state.preparing?'准备中':state.completed?'已完成':state.playing?'播放中':'已暂停';
 element('replay-play-title').textContent=state.completed?'重播':state.playing?'暂停':state.time>0?'继续播放':'播放';
 element('replay-play-icon').textContent=state.completed?'↻':state.playing?'Ⅱ':'▶';
 controls();scale();current();renderMarkers();
 const blocked=state.preparing||state.exitPending;
 if(blocked){timeline.cancel();window.TwinDropdown.close(false);}
 document.querySelectorAll('#replay-transport button,#replay-transport input').forEach(el=>{el.disabled=!!blocked;});
}
document.addEventListener('click',event=>{
 if(!state.active||state.preparing||state.exitPending)return;
 const marker=event.target.closest('[data-marker]');
 if(marker){const item=markers[Number(marker.dataset.marker)];if(item)timeline.event(item);return;}
 const b=event.target.closest('[data-control]');if(!b||b.disabled)return;
 switch(b.dataset.control){
 case 'play':
  if(state.completed){send({action:'replaySeek',time:0});send({action:'replayPlay'});}
  else send({action:state.playing?'replayPause':'replayPlay'});break;
 case 'back':timeline.step(-30);break;
 case 'forward':timeline.step(30);break;
 case 'overview':send({action:'replayOverview'});break;
 case 'zoom-in':adjustZoom(zoom*2);break;
 case 'zoom-out':adjustZoom(zoom/2);break;
 case 'zoom-reset':adjustZoom(1);break;
 }
});
function finish(){
 if(!timeline.isDragging())return;
 const target=timeline.time();timeline.finish();current(target);
}
slider.addEventListener('pointerdown',()=>timeline.begin());
slider.addEventListener('input',()=>{timeline.preview(Number(slider.value));current();});
slider.addEventListener('change',finish);slider.addEventListener('blur',finish);
document.addEventListener('pointerup',finish);document.addEventListener('pointercancel',finish);window.addEventListener('blur',finish);
slider.addEventListener('wheel',e=>{
 if(!state.active||!e.deltaY||state.preparing||state.exitPending)return;
 e.preventDefault();const rect=slider.getBoundingClientRect(),fraction=Math.max(0,Math.min(1,(e.clientX-rect.left)/rect.width));
 adjustZoom(e.deltaY<0?zoom*2:zoom/2,start+span()*fraction,fraction);
},{passive:false});
document.addEventListener('change',event=>{
 const filter=event.target.dataset?.filter;
 if(filter==='replayRate')send({action:'replayRate',rate:Number(event.target.value)});
 if(filter==='replayFollow')send({action:'replayFollow',id:event.target.value});
});
document.addEventListener('twin-dropdown-close',()=>setTimeout(controls,0));
document.addEventListener('twin-viewport-change',viewportLayout);
window.TwinDropdown.setBoundsProvider(()=>({width:visibleWidth}));
viewportLayout();
window.twinReplayReceive=receive;
window.twinReplayOverlay={getState:()=>state,markerCount:()=>markers.length};
send({action:'replayReady'});
})();
